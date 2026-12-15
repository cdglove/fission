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
#include <boost/test/unit_test.hpp>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "FakeDatabaseOperator.hpp"
#include "TestDatabase.hpp"
#include "TestPrinters.hpp"
#include "fission/ui/RecordViewCache.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/SynchronisedDatabase.hpp"

namespace {

struct FakeCacheProvider : RecordViewCacheProvider {
  std::deque<std::function<void()>> posted;
  int rows_updated = 0;

  // Runs posted work, including anything posted while running.
  std::size_t run_posted() {
    std::size_t count = 0;
    while(!posted.empty()) {
      auto f = std::move(posted.front());
      posted.pop_front();
      f();
      ++count;
    }
    return count;
  }
};

} // namespace

// RecordViewCacheProvider integration for the test executable.
void RecordViewCacheProvider::Post(std::function<void()> f) {
  static_cast<FakeCacheProvider*>(this)->posted.push_back(std::move(f));
}

void RecordViewCacheProvider::RowsUpdated() {
  ++static_cast<FakeCacheProvider*>(this)->rows_updated;
}

namespace {

// Small: fits entirely in the cache. Large: bigger than kRecordCacheSize.
constexpr int kSmallDirs = 5;
constexpr int kSmallFiles = 9;
constexpr int kLargeDirs = 30;
constexpr int kLargeFiles = 49;

struct CacheFixture {
  FakeCacheProvider provider;
  fsdb::SynchronisedDatabase db;
  fsdb::SynchronisedView view;
  RecordViewCache cache{&provider, &op};
  // Destroyed before the cache so abandoned requests are cancelled while the
  // cache's executor is still alive.
  FakeDatabaseOperator op;

  // The view is destroyed under the writer lock before the database.
  // A throw while shutting down ends the program.
  // NOLINTNEXTLINE(bugprone-exception-escape)
  ~CacheFixture() {
    destroy_test_view(db, view);
  }

  void load(int dirs, int files, bool cache_columns, bool ascending = true) {
    load_test_database(db, view, make_test_database(dirs, files, cache_columns));
    cache.SetDataView(&db, &view, ascending);
  }

  long size() const {
    auto reader = db.reader();
    return static_cast<long>(view.get(reader).size());
  }

  std::vector<fsdb::Record> records() const {
    return view_records(db, view);
  }

  std::string name_of(fsdb::Record rec) const {
    auto reader = db.reader();
    return std::string(rec.name(*reader));
  }

  std::string path_of(fsdb::Record rec) const {
    auto reader = db.reader();
    return rec.path(*reader).string();
  }

  // Paths of rows [from, to) in ascending order.
  std::vector<std::string> paths(long from, long to) const {
    auto recs = records();
    std::vector<std::string> result;
    for(long r = from; r < to; ++r) {
      result.push_back(path_of(recs[r]));
    }
    return result;
  }

  static std::vector<std::string> strings(std::vector<fsdb::Path> const& paths) {
    std::vector<std::string> result;
    result.reserve(paths.size());
    for(auto&& p : paths) {
      result.push_back(p.string());
    }
    return result;
  }

  // Completes the oldest stat request, giving row i a size of base + i,
  // and runs the continuation.
  void complete_stat(std::uint64_t base = 5000000) {
    BOOST_REQUIRE(!op.stat_paths.empty());
    auto request = std::move(op.stat_paths.front());
    op.stat_paths.pop_front();
    std::vector<fsdb::RecordProperties> results;
    results.reserve(request.paths.size());
    for(std::size_t i = 0; i < request.paths.size(); ++i) {
      results.push_back(
          fsdb::RecordProperties("").size(base + i).created(1).modified(2).accessed(
              3));
    }
    request.complete(std::move(results));
    provider.run_posted();
  }
};

} // namespace

BOOST_AUTO_TEST_SUITE(record_view_cache)

BOOST_FIXTURE_TEST_CASE(get_row_without_data, CacheFixture) {
  auto const& row = cache.GetRow(5);
  BOOST_TEST(row.row == 5);
  BOOST_TEST(row.name.empty());
  BOOST_TEST(row.parent_path.empty());
  BOOST_TEST(!row.size);
  BOOST_TEST(!row.modified);
}

BOOST_FIXTURE_TEST_CASE(get_row_out_of_range, CacheFixture) {
  load(kSmallDirs, kSmallFiles, true);
  for(long row : {-1l, size(), size() + 10}) {
    auto const& data = cache.GetRow(row);
    BOOST_TEST(data.row == row);
    BOOST_TEST(data.name.empty());
    BOOST_TEST(!data.size);
  }
}

BOOST_FIXTURE_TEST_CASE(get_row_reads_database, CacheFixture) {
  load(kSmallDirs, kSmallFiles, true);
  auto recs = records();
  for(long r = 0; r < size(); ++r) {
    auto const& data = cache.GetRow(r);
    BOOST_TEST(data.row == r);
    BOOST_TEST(data.full_path().generic_string() == path_of(recs[r]));
    BOOST_TEST(data.name.string() == name_of(recs[r]));
    BOOST_TEST(data.size.has_value());
    BOOST_TEST(data.modified.has_value());
  }
  BOOST_TEST(op.total_requests() == 0u);
}

BOOST_FIXTURE_TEST_CASE(descending_reverses_rows, CacheFixture) {
  load(kSmallDirs, kSmallFiles, true, false);
  auto recs = records();
  long const n = size();

  // Uncached.
  BOOST_TEST(cache.GetRow(0).full_path().generic_string() == path_of(recs[n - 1]));
  BOOST_TEST(cache.GetRow(n - 1).full_path().generic_string() == path_of(recs[0]));

  // Cached.
  cache.OnCacheHint(0, 9);
  for(long r = 0; r < n; ++r) {
    BOOST_TEST(
        cache.GetRow(r).full_path().generic_string() == path_of(recs[n - 1 - r]));
  }
}

BOOST_FIXTURE_TEST_CASE(cached_columns_do_not_stat, CacheFixture) {
  load(kSmallDirs, kSmallFiles, true);
  cache.OnCacheHint(0, 9);
  BOOST_TEST(op.stat_paths.empty());
  BOOST_TEST(provider.posted.empty());
  BOOST_TEST(provider.rows_updated == 0);
  BOOST_TEST(cache.GetRow(3).size.has_value());
}

BOOST_FIXTURE_TEST_CASE(small_view_caches_everything, CacheFixture) {
  load(kSmallDirs, kSmallFiles, false);
  cache.OnCacheHint(2, 4);
  BOOST_REQUIRE(op.stat_paths.size() == 1u);
  BOOST_TEST(strings(op.stat_paths[0].paths) == paths(0, size()));
}

BOOST_FIXTURE_TEST_CASE(stat_requests_missing_columns, CacheFixture) {
  load(kSmallDirs, kSmallFiles, false);
  cache.OnCacheHint(0, 9);
  BOOST_REQUIRE(op.stat_paths.size() == 1u);
  auto const& options = op.stat_paths[0].options;
  BOOST_TEST(options.size());
  BOOST_TEST(options.modified_date());
  BOOST_TEST(options.created_date());
  BOOST_TEST(options.accessed_date());
}

BOOST_FIXTURE_TEST_CASE(stat_results_fill_rows, CacheFixture) {
  load(kSmallDirs, kSmallFiles, false);
  cache.OnCacheHint(0, 9);
  BOOST_TEST(!cache.GetRow(3).size);

  complete_stat(100);
  BOOST_TEST(provider.rows_updated == 1);
  for(long r = 0; r < size(); ++r) {
    auto const& data = cache.GetRow(r);
    BOOST_TEST(data.size == std::uint64_t(100 + r));
    BOOST_TEST(data.created == std::time_t(1));
    BOOST_TEST(data.modified == std::time_t(2));
    BOOST_TEST(data.accessed == std::time_t(3));
  }
}

BOOST_FIXTURE_TEST_CASE(window_is_centred_on_hint, CacheFixture) {
  load(kLargeDirs, kLargeFiles, false);
  BOOST_REQUIRE(size() >= 1210);
  // wx gives an inclusive range, so this is 20 rows: [700, 720).
  cache.OnCacheHint(700, 719);
  BOOST_REQUIRE(op.stat_paths.size() == 1u);
  BOOST_TEST(strings(op.stat_paths[0].paths) == paths(210, 1210));
}

BOOST_FIXTURE_TEST_CASE(window_clamps_at_start, CacheFixture) {
  load(kLargeDirs, kLargeFiles, false);
  cache.OnCacheHint(10, 29);
  BOOST_REQUIRE(op.stat_paths.size() == 1u);
  BOOST_TEST(strings(op.stat_paths[0].paths) == paths(0, 1000));
}

BOOST_FIXTURE_TEST_CASE(window_clamps_at_end, CacheFixture) {
  load(kLargeDirs, kLargeFiles, false);
  long n = size();
  cache.OnCacheHint(n - 11, n - 1);
  BOOST_REQUIRE(op.stat_paths.size() == 1u);
  BOOST_TEST(strings(op.stat_paths[0].paths) == paths(n - 1000, n));
}

BOOST_FIXTURE_TEST_CASE(sliding_window_keeps_overlap, CacheFixture) {
  load(kLargeDirs, kLargeFiles, false);
  cache.OnCacheHint(700, 719); // [210, 1210)
  complete_stat(0);

  cache.OnCacheHint(800, 819); // [310, 1310)
  BOOST_REQUIRE(op.stat_paths.size() == 1u);
  // Only the newly exposed rows are requested.
  BOOST_TEST(strings(op.stat_paths[0].paths) == paths(1210, 1310));

  // Rows that stayed in the window keep their results.
  BOOST_TEST(cache.GetRow(310).size == std::uint64_t(310 - 210));
  BOOST_TEST(cache.GetRow(1209).size == std::uint64_t(1209 - 210));
  BOOST_TEST(!cache.GetRow(1250).size);

  complete_stat(7000);
  BOOST_TEST(cache.GetRow(1250).size == std::uint64_t(7000 + 1250 - 1210));
  BOOST_TEST(cache.GetRow(310).size == std::uint64_t(310 - 210));

  // And every cached row still matches its record.
  auto recs = records();
  for(long r = 310; r < 1310; ++r) {
    BOOST_TEST(cache.GetRow(r).full_path().generic_string() == path_of(recs[r]));
  }
}

BOOST_FIXTURE_TEST_CASE(stale_results_after_clear_are_dropped, CacheFixture) {
  load(kSmallDirs, kSmallFiles, false);
  cache.OnCacheHint(0, 9);
  cache.Clear();
  complete_stat();
  BOOST_TEST(provider.rows_updated == 0);
  BOOST_TEST(!cache.GetRow(3).size);
}

BOOST_FIXTURE_TEST_CASE(stale_results_after_new_view_are_dropped, CacheFixture) {
  load(kSmallDirs, kSmallFiles, false);
  cache.OnCacheHint(0, 9);
  cache.SetDataView(&db, &view, false);
  complete_stat();
  BOOST_TEST(provider.rows_updated == 0);
  BOOST_TEST(!cache.GetRow(3).size);
}

BOOST_FIXTURE_TEST_CASE(hint_while_pending_is_deferred, CacheFixture) {
  load(kLargeDirs, kLargeFiles, false);
  long const n = size();
  cache.OnCacheHint(700, 719);      // [210, 1210)
  cache.OnCacheHint(n - 21, n - 2); // [n - 1000, n)
  // Nothing new is requested until the first request finishes.
  BOOST_TEST(op.stat_paths.size() == 1u);

  // Completing it reprocesses the latest hint, which only requests rows
  // that weren't already cached.
  complete_stat(0);
  BOOST_REQUIRE(op.stat_paths.size() == 1u);
  BOOST_TEST(strings(op.stat_paths[0].paths) == paths(1210, n));
  BOOST_TEST(cache.GetRow(n - 1000).size == std::uint64_t(n - 1000 - 210));
}

namespace {
// Replaces the fixture's view with a view of the same records minus the
// directory named "root", which comes first, as when a record above the
// visible rows is removed. Every other record is below a directory whose name
// contains "d0".
void drop_leading_record(CacheFixture& f) {
  auto writer = f.db.writer();
  fsdb::View const old = f.view.exchange(writer->make_view(
      fsdb::RecordAttribute::Path,
      fsdb::ViewFilter::terms({"d0"}).match_paths(true)));
}
} // namespace

BOOST_FIXTURE_TEST_CASE(new_view_keeps_fetched_values, CacheFixture) {
  load(kLargeDirs, kLargeFiles, false);
  cache.OnCacheHint(700, 719); // [210, 1210)
  complete_stat(0);

  std::unordered_map<std::string, std::uint64_t> fetched;
  for(long r = 210; r < 1210; ++r) {
    auto const& row = cache.GetRow(r);
    fetched[row.full_path().string()] = *row.size;
  }

  drop_leading_record(*this);
  cache.SetDataView(&db, &view, true);

  // The rows have moved, but each shows what was fetched for its path, without
  // waiting for a new stat call.
  auto recs = records();
  // One record before the window went, so the last row fetched is now one
  // past it.
  for(long r = 210; r < 1210 - 1; ++r) {
    auto const& row = cache.GetRow(r);
    BOOST_TEST_INFO("row " << r);
    BOOST_TEST(row.full_path().generic_string() == path_of(recs[r]));
    BOOST_REQUIRE(row.size);
    BOOST_TEST(*row.size == fetched[row.full_path().string()]);
  }

  // Fresh values are requested for the same window and replace them.
  BOOST_REQUIRE(op.stat_paths.size() == 1u);
  BOOST_TEST(strings(op.stat_paths[0].paths) == paths(210, 1210));
  complete_stat(7000000);
  BOOST_TEST(cache.GetRow(210).size == std::uint64_t(7000000));
}

BOOST_FIXTURE_TEST_CASE(new_view_while_stat_pending_waits_for_it, CacheFixture) {
  load(kSmallDirs, kSmallFiles, false);
  cache.OnCacheHint(0, 9);
  drop_leading_record(*this);
  cache.SetDataView(&db, &view, true);
  // The running request isn't replaced.
  BOOST_TEST(op.stat_paths.size() == 1u);

  // Its results belong to the old view and are dropped, then the new view's
  // rows are requested.
  complete_stat();
  BOOST_TEST(provider.rows_updated == 0);
  BOOST_REQUIRE(op.stat_paths.size() == 1u);
  BOOST_TEST(strings(op.stat_paths[0].paths) == paths(0, size()));
  complete_stat(100);
  BOOST_TEST(cache.GetRow(0).size == std::uint64_t(100));
}

BOOST_FIXTURE_TEST_CASE(shutdown_with_pending_request, CacheFixture) {
  load(kSmallDirs, kSmallFiles, false);
  cache.OnCacheHint(0, 9);
  cache.Shutdown();
  complete_stat();
  BOOST_TEST(provider.posted.empty());
  BOOST_TEST(provider.rows_updated == 0);
}

BOOST_AUTO_TEST_SUITE_END()
