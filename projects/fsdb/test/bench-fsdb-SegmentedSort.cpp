// Copyright (c) 2026 Christopher Glover.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

// Measures whether copying a SegmentedSequence<Record> to a std::vector before
// sorting is faster than sorting the SegmentedSequence in place.
//
// Names are <variant>/<order>/<records>. Variants:
//   CopyToVector, CopyFromVector  the copies alone
//   A_*  copy to vector, sort, assign back
//   B_*  sort the SegmentedSequence's iterators
//   D_*  fsdb::detail::sorted_records (keyed sort, all records of the
//        database) then assign
//   Near*  input sorted, then ~1% of file sizes changed in the database
// with suffixes Std (std::sort), Inline (daily::parallel_sort, inline
// executor) and Pool (daily::parallel_sort, thread pool).
//
// Example: --benchmark_filter='Size/1000000'
#include <benchmark/benchmark.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <ctime>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <boost/thread/executors/basic_thread_pool.hpp>

#include "OrdinalOrder.hpp"
#include "RecordCompare.hpp"
#include "daily/algorithm/ParallelSort.hpp"
#include "daily/container/SegmentedSequence.hpp"
#include "fsdb/BulkRecordAdder.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/detail/Executor.hpp"

namespace {

using Sequence = daily::SegmentedSequence<fsdb::Record>;

constexpr std::array<std::int64_t, 3> kCounts = {100'000, 1'000'000, 10'000'000};

struct Data {
  fsdb::Database db;
  std::vector<fsdb::Record> shuffled;
  Sequence sequence; // shuffled
  // Set up on first use by nearly_sorted.
  Sequence nearly_sorted;
  std::vector<fsdb::Record> changed; // ordered by Record
  bool nearly_ready = false;

  explicit Data(fsdb::DatabaseCreationInfo const& info)
      : db(info) {
  }
};

// Random sizes (rounded to 1 KiB) and names drawn from count / 4 distinct
// values, so that many records compare equal and tie-breaking matters.
std::unique_ptr<Data> build(std::int64_t count) {
  fsdb::DatabaseCreationInfo info;
  info.include_file_size(true)
      .include_file_modified(true)
      .include_directory_size(true)
      .include_directory_modified(true);
  auto data = std::make_unique<Data>(info);
  auto& db = data->db;

  std::mt19937_64 rng(42);
  std::lognormal_distribution<double> size(10.0, 3.0);
  std::uniform_int_distribution<std::int64_t> name_id(0, count / 4);
  std::uniform_int_distribution<std::time_t> modified(0, 2'000'000'000);

  std::vector<fsdb::Directory> directories{db.root()};
  {
    auto adder = db.begin_bulk_add();
    adder.skip_resolve(true);
    for(std::int64_t i = 0; i < count; ++i) {
      std::string const name = "n" + std::to_string(name_id(rng));
      std::uniform_int_distribution<std::size_t> pick_parent(
          0,
          directories.size() - 1);
      auto const parent = directories[pick_parent(rng)];
      auto const props = fsdb::RecordProperties(name)
                             .size(static_cast<std::uint64_t>(size(rng)) / 1024 * 1024)
                             .modified(modified(rng));
      if(i % 10 == 0) {
        directories.push_back(adder.add_directory_unordered(parent, props));
      }
      else {
        adder.add_file_unordered(parent, props);
      }
    }
  }
  for(auto&& file : db.files()) {
    data->shuffled.emplace_back(file);
  }
  for(auto&& directory : db.directories()) {
    data->shuffled.emplace_back(directory);
  }
  std::shuffle(data->shuffled.begin(), data->shuffled.end(), rng);
  data->sequence.assign(data->shuffled.begin(), data->shuffled.end());
  return data;
}

Data& data_for(std::int64_t count) {
  static std::map<std::int64_t, std::unique_ptr<Data>> cache;
  auto& entry = cache[count];
  if(!entry) {
    entry = build(count);
  }
  return *entry;
}

// Sorts by size, then changes the size of about 1% of the files so they are out
// of place. The sorted sequence from before the change is the input.
// Only meaningful for the size order.
Data& nearly_sorted(std::int64_t count) {
  auto& data = data_for(count);
  if(data.nearly_ready) {
    return data;
  }
  std::vector<fsdb::Record> records = data.shuffled;
  std::ranges::sort(records, fsdb::OrderFor<fsdb::RecordCompareSize>{data.db});
  data.nearly_sorted.assign(records.begin(), records.end());
  std::mt19937_64 rng(7);
  std::uniform_int_distribution<std::uint64_t> new_size(0, 100'000'000);
  for(auto rec : records) {
    if(rec.is_file() && rng() % 100 == 0) {
      data.db.set_size(rec.as_file(), new_size(rng));
      data.changed.push_back(rec);
    }
  }
  std::ranges::sort(data.changed);
  data.nearly_ready = true;
  return data;
}

unsigned thread_count() {
  return std::max(1u, std::thread::hardware_concurrency());
}

boost::executors::basic_thread_pool& pool() {
  static boost::executors::basic_thread_pool workers(thread_count());
  return workers;
}

struct StdSort {
  template <typename It, typename Compare>
  void operator()(It first, It last, Compare compare) const {
    std::sort(first, last, compare);
  }
};
struct InlineSort {
  template <typename It, typename Compare>
  void operator()(It first, It last, Compare compare) const {
    fsdb::detail::InlineExecutor executor;
    daily::parallel_sort(executor, first, last, compare);
  }
};
struct PoolSort {
  template <typename It, typename Compare>
  void operator()(It first, It last, Compare compare) const {
    daily::parallel_sort(pool(), first, last, compare);
  }
};

void finish(benchmark::State& state, bool sorted) {
  if(!sorted) {
    state.SkipWithError("result is not sorted");
  }
  state.SetItemsProcessed(state.iterations() * state.range(0));
}

void copy_to_vector(benchmark::State& state) {
  auto& data = data_for(state.range(0));
  std::vector<fsdb::Record> v;
  for(auto _ : state) {
    v.assign(data.sequence.begin(), data.sequence.end());
    benchmark::DoNotOptimize(v.data());
  }
  finish(state, v.size() == data.sequence.size());
}

void copy_from_vector(benchmark::State& state) {
  auto& data = data_for(state.range(0));
  Sequence s = data.sequence;
  for(auto _ : state) {
    s.assign(data.shuffled.begin(), data.shuffled.end());
    benchmark::DoNotOptimize(&s);
  }
  finish(state, s.size() == data.shuffled.size());
}

template <typename Comparison, typename Algorithm, bool Near>
void copy_sort(benchmark::State& state) {
  auto const& data = Near ? nearly_sorted(state.range(0))
                          : data_for(state.range(0));
  fsdb::OrderFor<Comparison> compare{data.db};
  Sequence s;
  for(auto const _ : state) {
    state.PauseTiming();
    s = Near ? data.nearly_sorted : data.sequence;
    state.ResumeTiming();
    std::vector<fsdb::Record> v(s.begin(), s.end());
    Algorithm()(v.begin(), v.end(), compare);
    s.assign(v.begin(), v.end());
    benchmark::DoNotOptimize(&s);
  }
  finish(state, std::is_sorted(s.begin(), s.end(), compare));
}

template <typename Comparison, typename Algorithm, bool Near>
void in_place_sort(benchmark::State& state) {
  auto const& data = Near ? nearly_sorted(state.range(0))
                          : data_for(state.range(0));
  fsdb::OrderFor<Comparison> compare{data.db};
  Sequence s;
  for(auto const _ : state) {
    state.PauseTiming();
    s = Near ? data.nearly_sorted : data.sequence;
    state.ResumeTiming();
    Algorithm()(s.begin(), s.end(), compare);
    benchmark::DoNotOptimize(&s);
  }
  finish(state, std::is_sorted(s.begin(), s.end(), compare));
}

// Keyed sort of every record in the database, then assign.
template <typename Comparison, bool UsePool>
void keyed_sort(benchmark::State& state) {
  auto const& data = data_for(state.range(0));
  fsdb::OrderFor<Comparison> compare{data.db};
  Sequence s = data.sequence;
  fsdb::detail::InlineExecutor inline_executor;
  fsdb::detail::ExecutorAdapter pool_executor(pool());
  fsdb::detail::Executor& executor = UsePool
                                         ? static_cast<fsdb::detail::Executor&>(
                                               pool_executor)
                                         : inline_executor;
  for(auto _ : state) {
    auto records = fsdb::detail::sorted_records<Comparison>(data.db, nullptr, executor);
    s.assign(records.begin(), records.end());
    benchmark::DoNotOptimize(&s);
  }
  finish(
      state,
      s.size() == data.shuffled.size() &&
          std::is_sorted(s.begin(), s.end(), compare));
}

// Moves only the records whose size changed: removes them (found by binary
// search in the sorted list of changed records), sorts them, and merges.
// Work is done in a vector, so this includes the copy.
template <typename Comparison>
void near_merge(benchmark::State& state) {
  auto& data = nearly_sorted(state.range(0));
  fsdb::OrderFor<Comparison> compare{data.db};
  Sequence s;
  for(auto const _ : state) {
    state.PauseTiming();
    s = data.nearly_sorted;
    state.ResumeTiming();
    std::vector<fsdb::Record> kept;
    kept.reserve(s.size());
    std::vector<fsdb::Record> moved;
    moved.reserve(data.changed.size());
    for(fsdb::Record const rec : s) {
      if(std::ranges::binary_search(data.changed, rec)) {
        moved.push_back(rec);
      }
      else {
        kept.push_back(rec);
      }
    }
    std::sort(moved.begin(), moved.end(), compare);
    std::vector<fsdb::Record> merged(kept.size() + moved.size());
    std::merge(kept.begin(), kept.end(), moved.begin(), moved.end(), merged.begin(), compare);
    s.assign(merged.begin(), merged.end());
    benchmark::DoNotOptimize(&s);
  }
  finish(state, std::is_sorted(s.begin(), s.end(), compare));
}

template <typename F>
void reg(std::string const& name, std::int64_t count, F fn) {
  benchmark::RegisterBenchmark(name, fn)
      ->Arg(count)
      ->Unit(benchmark::kMillisecond)
      ->UseRealTime()
      ->MinTime(0.3)
      ->Repetitions(5)
      ->ReportAggregatesOnly(true);
}

template <typename Comparison>
void register_order(char const* order, std::int64_t count, bool near) {
  auto const n = [&](char const* variant) {
    return std::string(variant) + "/" + order + "/" + std::to_string(count);
  };
  reg(n("A_Std"), count, copy_sort<Comparison, StdSort, false>);
  reg(n("B_Std"), count, in_place_sort<Comparison, StdSort, false>);
  reg(n("A_Inline"), count, copy_sort<Comparison, InlineSort, false>);
  reg(n("B_Inline"), count, in_place_sort<Comparison, InlineSort, false>);
  reg(n("A_Pool"), count, copy_sort<Comparison, PoolSort, false>);
  reg(n("B_Pool"), count, in_place_sort<Comparison, PoolSort, false>);
  reg(n("D_KeyedInline"), count, keyed_sort<Comparison, false>);
  reg(n("D_KeyedPool"), count, keyed_sort<Comparison, true>);
  if(near) {
    reg(n("NearA_Std"), count, copy_sort<Comparison, StdSort, true>);
    reg(n("NearB_Std"), count, in_place_sort<Comparison, StdSort, true>);
    reg(n("NearA_Pool"), count, copy_sort<Comparison, PoolSort, true>);
    reg(n("NearB_Pool"), count, in_place_sort<Comparison, PoolSort, true>);
    reg(n("NearMerge"), count, near_merge<Comparison>);
  }
}

} // namespace

int main(int argc, char** argv) {
  for(auto count : kCounts) {
    reg("CopyToVector/" + std::to_string(count), count, copy_to_vector);
    reg("CopyFromVector/" + std::to_string(count), count, copy_from_vector);
    register_order<fsdb::RecordCompareSize>("Size", count, true);
    register_order<fsdb::RecordCompareName>("Name", count, false);
  }
  benchmark::Initialize(&argc, argv);
  benchmark::RunSpecifiedBenchmarks();
  benchmark::Shutdown();
}
