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

// What SynchronisedDatabase's locks cost, for spotting regressions.

#include <benchmark/benchmark.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <thread>

#include "fsdb/Database.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/SynchronisedDatabase.hpp"

namespace {

using Clock = std::chrono::steady_clock;

// Taking and releasing a lock that no other thread wants, or with several
// threads all taking it at once if the benchmark runs on several threads.
template <typename Take>
void lock_and_release(benchmark::State& state, Take&& take) {
  static fsdb::SynchronisedDatabase db;
  for(auto _ : state) {
    auto const lock = take(db);
    benchmark::DoNotOptimize(lock->record_count());
  }
  state.SetItemsProcessed(state.iterations());
}

void lock_reader(benchmark::State& state) {
  lock_and_release(state, [](auto& db) { return db.reader(); });
}
BENCHMARK(lock_reader)->Threads(1)->Threads(4);

void lock_upgrader(benchmark::State& state) {
  lock_and_release(state, [](auto& db) { return db.upgrader(); });
}
BENCHMARK(lock_upgrader);

void lock_writer(benchmark::State& state) {
  lock_and_release(state, [](auto& db) { return db.writer(); });
}
BENCHMARK(lock_writer);

// A thread changes the database while the benchmark's threads read it, as
// the UI does while changes are applied.
// Reports how many reads and changes each second there are, and the longest
// a read waited for its lock, which the ticket gate bounds.
template <bool Sliced>
void reads_during_changes(benchmark::State& state) {
  static std::unique_ptr<fsdb::SynchronisedDatabase> db;
  static fsdb::Directory dir;
  static std::atomic<bool> stop;
  static std::atomic<std::int64_t> writes;
  static std::atomic<std::int64_t> longest_wait_ns;
  static std::thread writer;

  if(state.thread_index() == 0) {
    db = std::make_unique<fsdb::SynchronisedDatabase>();
    {
      auto d = db->writer();
      dir = d->add_directory(d->root(), fsdb::RecordProperties("dir"));
    }
    stop = false;
    writes = 0;
    longest_wait_ns = 0;
    writer = std::thread([] {
      if constexpr(Sliced) {
        // As applying changes does: one lock, let go and taken again once
        // it has been held for 16 ms and a thread is waiting.
        auto d = db->writer();
        auto slice_start = Clock::now();
        while(!stop) {
          d->remove(d->add_file(dir, fsdb::RecordProperties("file")));
          ++writes;
          if(Clock::now() - slice_start > std::chrono::milliseconds(16) &&
             db->has_waiters()) {
            d.unlock();
            d = db->writer();
            slice_start = Clock::now();
          }
        }
      }
      else {
        // A lock for each change.
        while(!stop) {
          auto d = db->writer();
          d->remove(d->add_file(dir, fsdb::RecordProperties("file")));
          ++writes;
        }
      }
    });
  }

  // Every thread starts the loop together, after the setup above.
  std::int64_t longest = 0;
  for(auto _ : state) {
    auto const start = Clock::now();
    auto const reader = db->reader();
    auto const waited = std::chrono::duration_cast<std::chrono::nanoseconds>(
                            Clock::now() - start)
                            .count();
    benchmark::DoNotOptimize(reader->record_count());
    if(waited > longest) {
      longest = waited;
      std::int64_t seen = longest_wait_ns.load();
      while(seen < longest &&
            !longest_wait_ns.compare_exchange_weak(seen, longest)) {
      }
    }
  }
  state.SetItemsProcessed(state.iterations());

  // Every thread finishes the loop together too, so the longest wait is
  // final here.
  if(state.thread_index() == 0) {
    stop = true;
    writer.join();
    state.counters["writes"] = benchmark::Counter(
        static_cast<double>(writes),
        benchmark::Counter::kIsRate);
    state.counters["longest_wait_us"] = static_cast<double>(longest_wait_ns.load()) /
                                        1000.0;
    db.reset();
  }
}
void lock_reads_during_changes(benchmark::State& state) {
  reads_during_changes<false>(state);
}
BENCHMARK(lock_reads_during_changes)->Threads(1)->Threads(3)->UseRealTime();

// The same, with the changes made under one lock that's let go and taken
// again once it has been held for 16 ms and a thread is waiting, so a read
// can wait about that long.
void lock_reads_during_sliced_changes(benchmark::State& state) {
  reads_during_changes<true>(state);
}
BENCHMARK(lock_reads_during_sliced_changes)->Threads(1)->Threads(3)->UseRealTime();

} // namespace

BENCHMARK_MAIN();
