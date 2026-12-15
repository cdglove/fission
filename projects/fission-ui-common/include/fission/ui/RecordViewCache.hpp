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
#ifndef FISSION_UI_RECORDVIEWCACHE_HPP
#define FISSION_UI_RECORDVIEWCACHE_HPP
#pragma once

#include <boost/circular_buffer.hpp>
#include <boost/filesystem/path.hpp>
#include <boost/thread/future.hpp>
#include <cstddef>
#include <ctime>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "daily/CompactOptional.hpp"
#include "fission/ui/DatabaseOperator.hpp"
#include "fission/ui/PostExecutor.hpp"
#include "fsdb/Path.hpp"
#include "fsdb/PathStat.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/View.hpp"

namespace fsdb {
class DatabaseReader;
class SynchronisedDatabase;
class SynchronisedView;
} // namespace fsdb

// Integration point between RecordViewCache and the UI that displays it.
// These functions are intentionally not defined here; the application that
// uses RecordViewCache defines them, typically by casting this to its list
// control. They are not virtual.
class RecordViewCacheProvider {
 public:
  // Run f later on the thread that owns the cache.
  void Post(std::function<void()> f);
  // Rows in the cache were updated asynchronously and should be redrawn.
  void RowsUpdated();

 protected:
  RecordViewCacheProvider() = default;
  ~RecordViewCacheProvider() = default;
};

// What a list shows of a view's records, for the rows near those on
// screen: their names, paths and attributes. Attributes the database doesn't
// store are read from the filesystem in the background, and the rows they
// fill in are redrawn when they arrive.
class RecordViewCache {
 public:
  static constexpr long kRecordCacheSize = 1000;

  struct RowData {
    long row = -1;
    fsdb::Record record;
    // The directory the record is in, in the platform's format.
    boost::filesystem::path parent_path;
    boost::filesystem::path name;
    daily::compact_optional_max<std::uint64_t> size;
    daily::compact_optional_min<std::time_t> created;
    daily::compact_optional_min<std::time_t> accessed;
    daily::compact_optional_min<std::time_t> modified;

    boost::filesystem::path full_path() const {
      return parent_path / name;
    }
  };

  explicit RecordViewCache(
      RecordViewCacheProvider* provider = nullptr,
      DatabaseOperator* db_operator = nullptr);
  ~RecordViewCache();

  RecordViewCache(RecordViewCache const&) = delete;
  RecordViewCache& operator=(RecordViewCache const&) = delete;

  void SetDatabaseOperator(DatabaseOperator* db_operator);

  // Shows a new view, read in the given direction. The rows on screen are
  // read from it straight away, keeping the attributes fetched for the same
  // paths in the old one until fresh ones arrive.
  void SetDataView(
      fsdb::SynchronisedDatabase const* db,
      fsdb::SynchronisedView const* view,
      bool ascending = true);
  // The list is about to show the rows from cache_from to cache_to,
  // inclusive. Caches kRecordCacheSize rows around them, and fetches the
  // attributes the database doesn't store.
  void OnCacheHint(long cache_from, long cache_to);

  // The row from the cache, or read from the view if it isn't cached.
  RowData const& GetRow(long row) const;
  // The record at row if the row is cached, without reading the view, which
  // may have been replaced.
  std::optional<fsdb::Record> CachedRecord(long row) const;

  // Forgets every row, and the results of any fetch still running.
  void Clear();
  // Stops calling the provider, for when it's being destroyed.
  void Shutdown();

 private:
  // Values that come from stat calls when the database doesn't have them.
  struct StatValues {
    daily::compact_optional_max<std::uint64_t> size;
    daily::compact_optional_min<std::time_t> created;
    daily::compact_optional_min<std::time_t> accessed;
    daily::compact_optional_min<std::time_t> modified;
  };

  // These read the database under the caller's reader, rather than taking
  // their own: taking the lock again while it's held deadlocks once a writer
  // is waiting, as the writer waits for the first and the second for it.
  void ProcessCacheHint(fsdb::DatabaseReader const& reader, long cache_from, long cache_to);
  void RequestStats(
      std::vector<fsdb::Path> const& paths,
      std::vector<long> rows,
      fsdb::PathStatOptions const& options);
  void RefreshStats();
  RowData CreateRowFromDb(
      fsdb::DatabaseReader const& reader,
      fsdb::Record const& record,
      long row,
      std::string const& parent_path) const;

  RecordViewCacheProvider* provider_ = nullptr;
  DatabaseOperator* db_operator_ = nullptr;
  PostExecutor<RecordViewCacheProvider> executor_;

  fsdb::SynchronisedDatabase const* db_ = nullptr;
  fsdb::SynchronisedView const* view_ = nullptr;
  bool ascending_ = true;

  // The rows from cache_from_ up to cache_to_.
  boost::circular_buffer<RowData> batch_cache_{kRecordCacheSize};
  long cache_from_ = 0;
  long cache_to_ = 0;

  // The last row asked for that wasn't cached, read from the view. The list
  // asks for each row once per column, so this saves reading it each time.
  mutable RowData fallback_cache_;
  mutable long last_row_ = -1;

  // While a new view's rows are built, the values fetched for the previous
  // view's rows, by path. Showing these until fresh ones arrive stops the
  // columns from blanking each time the view is replaced.
  std::unordered_map<std::string, StatValues> carried_;

  // Only one fetch of attributes runs at a time.
  boost::future<void> pending_stat_op_;
  // Stats were wanted while a request was in flight; ask once it finishes.
  bool refresh_after_pending_ = false;
  // The rows the list last asked for. If they've moved while a fetch ran,
  // they're cached once it finishes.
  long latest_hint_from_ = -1;
  long latest_hint_to_ = -1;
  // The latest fetch. Results of earlier ones are dropped.
  uint64_t current_request_id_ = 0;
  // Counts the views shown, so rows from an earlier one are known to be
  // stale: they're only used while cache_version_ is the same.
  uint64_t view_version_ = 0;
  uint64_t cache_version_ = 0;
};

#endif // FISSION_UI_RECORDVIEWCACHE_HPP
