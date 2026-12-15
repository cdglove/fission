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
#include <benchmark/benchmark.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <boost/sort/sort.hpp>
#include <boost/thread/executors/basic_thread_pool.hpp>

#include "RecordCompare.hpp"
#include "daily/algorithm/ParallelSort.hpp"
#include "fsdb/BulkRecordAdder.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/RecordAttribute.hpp"
#include "fsdb/SortRecords.hpp"

namespace {

// Record overloads unary operator&, which breaks generic code that takes
// the address of *it, including Boost.Sort. Every algorithm sorts this
// wrapper so they are all compared on the same type.
struct Item {
  fsdb::Record ref;
};
static_assert(sizeof(Item) == sizeof(fsdb::Record));

template <typename Compare>
struct ItemCompare {
  Compare compare;
  bool operator()(Item const& a, Item const& b) const {
    return compare(a.ref, b.ref);
  }
};

// Random names, sizes, dates and tree shape, in shuffled order. The
// DatabaseGenerator output is generated in order, which flatters sorts that
// do well on presorted input.
struct SortData {
  fsdb::Database db;
  std::vector<Item> items;

  explicit SortData(fsdb::DatabaseCreationInfo const& info)
      : db(info) {
  }
};

std::unique_ptr<SortData> build_sort_data(std::int64_t count) {
  fsdb::DatabaseCreationInfo info;
  info.include_file_size(true)
      .include_file_modified(true)
      .include_directory_size(true)
      .include_directory_modified(true);
  auto data = std::make_unique<SortData>(info);
  auto& db = data->db;

  std::mt19937_64 rng(42);
  static constexpr std::string_view kNameChars =
      "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 ._-";
  std::uniform_int_distribution<std::size_t> name_char(0, kNameChars.size() - 1);
  std::uniform_int_distribution<int> name_length(3, 24);
  std::lognormal_distribution<double> size(10.0, 3.0);
  std::uniform_int_distribution<std::time_t> modified(0, 2'000'000'000);

  std::vector<fsdb::Directory> directories{db.root()};
  std::string name;
  {
    auto adder = db.begin_bulk_add();
    adder.skip_resolve(true);
    for(std::int64_t i = 0; i < count; ++i) {
      name.resize(name_length(rng));
      for(auto& c : name) {
        c = kNameChars[name_char(rng)];
      }

      std::uniform_int_distribution<std::size_t> pick_parent(
          0,
          directories.size() - 1);
      auto const parent = directories[pick_parent(rng)];
      auto const props = fsdb::RecordProperties(name)
                             .size(static_cast<std::uint64_t>(size(rng)))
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
    data->items.push_back({fsdb::Record(file)});
  }
  for(auto&& directory : db.directories()) {
    data->items.push_back({fsdb::Record(directory)});
  }
  std::shuffle(data->items.begin(), data->items.end(), rng);
  return data;
}

SortData const& sort_data(std::int64_t count) {
  static std::map<std::int64_t, std::unique_ptr<SortData>> cache;
  auto& entry = cache[count];
  if(!entry) {
    entry = build_sort_data(count);
  }
  return *entry;
}

unsigned thread_count() {
  return std::max(1u, std::thread::hardware_concurrency());
}

// Matches the pool DatabaseOperator sorts with.
boost::executors::basic_thread_pool& pool() {
  static boost::executors::basic_thread_pool workers(thread_count());
  return workers;
}

struct StdSort {
  template <typename Compare>
  void operator()(std::vector<Item>& items, Compare compare) const {
    std::sort(items.begin(), items.end(), compare);
  }
};

struct DailyParallelSort {
  template <typename Compare>
  void operator()(std::vector<Item>& items, Compare compare) const {
    daily::parallel_sort(pool(), items.begin(), items.end(), compare);
  }
};

struct BoostBlockIndirectSort {
  template <typename Compare>
  void operator()(std::vector<Item>& items, Compare compare) const {
    boost::sort::block_indirect_sort(
        items.begin(),
        items.end(),
        compare,
        thread_count());
  }
};

struct BoostSampleSort {
  template <typename Compare>
  void operator()(std::vector<Item>& items, Compare compare) const {
    boost::sort::sample_sort(items.begin(), items.end(), compare, thread_count());
  }
};

template <typename Algorithm, typename Compare>
void bench_sort(benchmark::State& state) {
  auto const& data = sort_data(state.range(0));
  ItemCompare<Compare> compare{Compare(data.db)};
  std::vector<Item> items;
  for(auto const _ : state) {
    state.PauseTiming();
    items = data.items;
    state.ResumeTiming();
    Algorithm()(items, compare);
    benchmark::DoNotOptimize(items.data());
  }

  if(!std::is_sorted(items.begin(), items.end(), compare)) {
    state.SkipWithError("result is not sorted");
  }
  state.SetItemsProcessed(state.iterations() * state.range(0));
}

// fsdb's own entry point, which sorts RecordRefs by attribute.
template <typename Compare, fsdb::RecordAttribute By>
void bench_sort_records(benchmark::State& state) {
  auto const& data = sort_data(state.range(0));
  std::vector<fsdb::Record> input;
  input.reserve(data.items.size());
  for(auto&& item : data.items) {
    input.push_back(item.ref);
  }

  std::vector<fsdb::Record> records;
  for(auto const _ : state) {
    state.PauseTiming();
    records = input;
    state.ResumeTiming();
    fsdb::sort_records(data.db, records, By, pool());
    benchmark::DoNotOptimize(records.data());
  }

  if(!std::is_sorted(records.begin(), records.end(), Compare(data.db))) {
    state.SkipWithError("result is not sorted");
  }
  state.SetItemsProcessed(state.iterations() * state.range(0));
}

void bench_sort_records_by_path(benchmark::State& state) {
  auto const& data = sort_data(state.range(0));
  std::vector<fsdb::Record> input;
  input.reserve(data.items.size());
  for(auto&& item : data.items) {
    input.push_back(item.ref);
  }

  std::vector<fsdb::Record> records;
  for(auto const _ : state) {
    state.PauseTiming();
    records = input;
    state.ResumeTiming();
    fsdb::sort_records(data.db, records, fsdb::RecordAttribute::Path, pool());
    benchmark::DoNotOptimize(records.data());
  }

  if(!std::ranges::is_sorted(records, fsdb::RecordComparePath(data.db))) {
    state.SkipWithError("result is not sorted");
  }
  state.SetItemsProcessed(state.iterations() * state.range(0));
}

// Sorts only the files, so the directories above them are missing from the
// records being sorted.
void bench_sort_files_by_path(benchmark::State& state) {
  auto const& data = sort_data(state.range(0));
  std::vector<fsdb::Record> input;
  for(auto&& item : data.items) {
    if(item.ref.is_file()) {
      input.push_back(item.ref);
    }
  }

  std::vector<fsdb::Record> records;
  for(auto const _ : state) {
    state.PauseTiming();
    records = input;
    state.ResumeTiming();
    fsdb::sort_records(data.db, records, fsdb::RecordAttribute::Path, pool());
    benchmark::DoNotOptimize(records.data());
  }

  if(!std::ranges::is_sorted(records, fsdb::RecordComparePath(data.db))) {
    state.SkipWithError("result is not sorted");
  }
  state.SetItemsProcessed(
      state.iterations() * static_cast<std::int64_t>(input.size()));
}

#define FSDB_BENCH_PATH(function, name)                                        \
  BENCHMARK(function)                                                          \
      ->Name(name)                                                             \
      ->Arg(100'000)                                                           \
      ->Arg(1'000'000)                                                         \
      ->Arg(3'000'000)                                                         \
      ->Unit(benchmark::kMillisecond)                                          \
      ->UseRealTime()

FSDB_BENCH_PATH(bench_sort_records_by_path, "sort/Path/FsdbSortRecords");
FSDB_BENCH_PATH(bench_sort_files_by_path, "sort/PathFilesOnly/FsdbSortRecords");

#define FSDB_BENCH_SORT(algorithm, compare)                                    \
  BENCHMARK(bench_sort<algorithm, fsdb::compare>)                              \
      ->Name("sort/" #compare "/" #algorithm)                                  \
      ->Arg(100'000)                                                           \
      ->Arg(1'000'000)                                                         \
      ->Arg(3'000'000)                                                         \
      ->Unit(benchmark::kMillisecond)                                          \
      ->UseRealTime()

#define FSDB_BENCH_SORT_ALL(compare, attribute)                                  \
  FSDB_BENCH_SORT(StdSort, compare);                                             \
  FSDB_BENCH_SORT(DailyParallelSort, compare);                                   \
  FSDB_BENCH_SORT(BoostBlockIndirectSort, compare);                              \
  FSDB_BENCH_SORT(BoostSampleSort, compare);                                     \
  BENCHMARK(bench_sort_records<fsdb::compare, fsdb::RecordAttribute::attribute>) \
      ->Name("sort/" #compare "/FsdbSortRecords")                                \
      ->Arg(100'000)                                                             \
      ->Arg(1'000'000)                                                           \
      ->Arg(3'000'000)                                                           \
      ->Unit(benchmark::kMillisecond)                                            \
      ->UseRealTime()

FSDB_BENCH_SORT_ALL(RecordCompareName, Name);
// Sorting by path doesn't use RecordComparePath, so it's benchmarked on its own
// above.
FSDB_BENCH_SORT_ALL(RecordCompareSize, Size);
FSDB_BENCH_SORT_ALL(RecordCompareModifiedDate, ModifiedDate);

} // namespace

BENCHMARK_MAIN();
