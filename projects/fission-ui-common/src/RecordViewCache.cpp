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
#include "fission/ui/RecordViewCache.hpp"

#include <algorithm>
#include <boost/assert.hpp>
#include <exception>
#include <limits>
#include <ranges>
#include <utility>

#include "absl/log/log.h"
#include "fsdb/Database.hpp"
#include "fsdb/SynchronisedDatabase.hpp"

namespace {

// The columns stored for files and directories alike.
fsdb::Columns stored_for_all(fsdb::Database const& db) {
  return db.file_columns() & db.directory_columns();
}

// Asks for the columns the database doesn't have for files or directories,
// and returns whether there are any.
bool missing_columns(fsdb::Database const& db, fsdb::PathStatOptions& options) {
  bool missing = false;
  if(!stored_for_all(db).has_size()) {
    options.size(true);
    missing = true;
  }
  if(!stored_for_all(db).has_modified()) {
    options.modified_date(true);
    missing = true;
  }
  if(!stored_for_all(db).has_accessed()) {
    options.accessed_date(true);
    missing = true;
  }
  if(!stored_for_all(db).has_created()) {
    options.created_date(true);
    missing = true;
  }
  return missing;
}

} // namespace

RecordViewCache::RecordViewCache(
    RecordViewCacheProvider* provider,
    DatabaseOperator* db_operator)
    : provider_(provider)
    , db_operator_(db_operator)
    , executor_(provider) {
}

RecordViewCache::~RecordViewCache() {
  Shutdown();
}

void RecordViewCache::Shutdown() {
  ++current_request_id_;
  refresh_after_pending_ = false;
  provider_ = nullptr;
  executor_.set_owner(nullptr);
}

void RecordViewCache::SetDatabaseOperator(DatabaseOperator* db_operator) {
  db_operator_ = db_operator;
}

void RecordViewCache::Clear() {
  ++current_request_id_;
  ++view_version_;
  batch_cache_.clear();
  cache_from_ = 0;
  cache_to_ = 0;
  latest_hint_from_ = -1;
  latest_hint_to_ = -1;
  fallback_cache_ = {};
  last_row_ = -1;
  refresh_after_pending_ = false;
}

void RecordViewCache::SetDataView(
    fsdb::SynchronisedDatabase const* db,
    fsdb::SynchronisedView const* view,
    bool ascending) {
  // The new view usually shows mostly the same records, so keep what was
  // fetched for the current rows and rebuild the same window from the new
  // view right away, rather than leaving it empty until the next stat call.
  std::unordered_map<std::string, StatValues> carried;
  bool const had_rows = cache_version_ == view_version_ && !batch_cache_.empty();
  long from = cache_from_;
  long to = cache_to_;
  if(had_rows) {
    carried.reserve(batch_cache_.size());
    for(auto const& row : batch_cache_) {
      carried.emplace(
          row.full_path().string(),
          StatValues{
              .size = row.size,
              .created = row.created,
              .accessed = row.accessed,
              .modified = row.modified});
    }
  }

  db_ = db;
  view_ = view;
  ascending_ = ascending;
  Clear();

  if(!had_rows || !db_ || !view_) {
    return;
  }

  auto const reader = db_->reader();
  long const size = static_cast<long>(view_->get(reader).size());
  // Keep the window's size if the view shrank past its end.
  long const window = to - from;
  to = std::min(to, size);
  from = std::max(0l, std::min(from, to - window));

  latest_hint_from_ = from;
  latest_hint_to_ = to;
  carried_ = std::move(carried);
  ProcessCacheHint(reader, from, to);
  carried_.clear();
}

RecordViewCache::RowData RecordViewCache::CreateRowFromDb(
    fsdb::DatabaseReader const& reader,
    fsdb::Record const& record,
    long row,
    std::string const& parent_path) const {
  RowData data = {};
  data.row = row;
  data.record = record;
  data.parent_path = parent_path;

  auto&& db = *reader;
  data.name = record.name(db);

  if(fsdb::File const f = record.as_file()) {
    if(db.file_columns().has_size()) {
      data.size = f.size(db);
    }
    if(db.file_columns().has_modified()) {
      data.modified = f.modified(db);
    }
    if(db.file_columns().has_created()) {
      data.created = f.created(db);
    }
    if(db.file_columns().has_accessed()) {
      data.accessed = f.accessed(db);
    }
  }
  else if(fsdb::Directory const d = record.as_directory()) {
    if(db.directory_columns().has_size()) {
      data.size = d.size(db);
    }
    if(db.directory_columns().has_modified()) {
      data.modified = d.modified(db);
    }
    if(db.directory_columns().has_created()) {
      data.created = d.created(db);
    }
    if(db.directory_columns().has_accessed()) {
      data.accessed = d.accessed(db);
    }
  }

  return data;
}

RecordViewCache::RowData const& RecordViewCache::GetRow(long row) const {
  if(row == last_row_ && fallback_cache_.row == row) {
    return fallback_cache_;
  }

  if(cache_version_ == view_version_ && row >= cache_from_ && row < cache_to_ &&
     static_cast<std::size_t>(row - cache_from_) < batch_cache_.size()) {
    last_row_ = row;
    fallback_cache_ = batch_cache_[row - cache_from_];
    return fallback_cache_;
  }

  fallback_cache_ = {};
  fallback_cache_.row = row;
  last_row_ = row;

  if(!db_ || !view_) {
    return fallback_cache_;
  }

  auto const reader = db_->reader();
  auto&& view = view_->get(reader);
  auto&& db = *reader;

  if(row < 0 || static_cast<std::size_t>(row) >= view.size()) {
    return fallback_cache_;
  }

  fsdb::Record rec;
  if(ascending_) {
    rec = *(view.begin() + row);
  }
  else {
    auto reversed = view | std::views::reverse;
    rec = *(reversed.begin() + row);
  }

  fallback_cache_ =
      CreateRowFromDb(reader, rec, row, rec.path(db).parent_path().native_string());
  return fallback_cache_;
}

std::optional<fsdb::Record> RecordViewCache::CachedRecord(long row) const {
  if(cache_version_ == view_version_ && row >= cache_from_ && row < cache_to_ &&
     static_cast<std::size_t>(row - cache_from_) < batch_cache_.size()) {
    return batch_cache_[row - cache_from_].record;
  }
  return std::nullopt;
}

void RecordViewCache::OnCacheHint(long cache_from, long cache_to) {
  if(!db_ || !view_) {
    return;
  }

  auto const reader = db_->reader();
  auto&& view = view_->get(reader);

  // Cache to is inclusive from wxWidgets, so make it exclusive.
  cache_to += 1;

  auto const request_size = cache_to - cache_from;
  auto const overhang = (kRecordCacheSize - request_size) / 2;

  cache_from = std::max(0l, cache_from - overhang);
  cache_to = std::min(static_cast<long>(view.size()), cache_to + overhang);

  if(cache_to - cache_from < kRecordCacheSize) {
    if(cache_from == 0) {
      cache_to = std::min(static_cast<long>(view.size()), kRecordCacheSize);
    }
    else {
      cache_from = std::max(0l, cache_to - kRecordCacheSize);
    }
  }

  if(view.size() > std::numeric_limits<long>::max()) {
    cache_to = std::numeric_limits<long>::max();
  }

  latest_hint_from_ = cache_from;
  latest_hint_to_ = cache_to;

  if(pending_stat_op_.valid()) {
    if(!pending_stat_op_.is_ready()) {
      return;
    }
    pending_stat_op_.get();
  }

  ProcessCacheHint(reader, cache_from, cache_to);
}

void RecordViewCache::ProcessCacheHint(
    fsdb::DatabaseReader const& reader,
    long cache_from,
    long cache_to) {
  if(cache_to <= cache_from || !db_ || !view_) {
    batch_cache_.clear();
    cache_from_ = 0;
    cache_to_ = 0;
    return;
  }

  auto&& db = *reader;
  auto&& view = view_->get(reader);

  fsdb::PathStatOptions stat_options;
  bool const needs_stat = missing_columns(db, stat_options);

  std::vector<fsdb::Path> paths;
  std::vector<long> rows;

  auto const build_entries = [&](long from, long to) -> std::vector<RowData> {
    if(to <= from) {
      return {};
    }
    auto const count = static_cast<std::size_t>(to - from);
    std::vector<RowData> entries;
    entries.reserve(count);
    if(needs_stat) {
      paths.reserve(paths.size() + count);
      rows.reserve(rows.size() + count);
    }

    auto const add_entry = [&](long r, fsdb::Record rec) {
      fsdb::Path p = rec.path(db);
      RowData entry = CreateRowFromDb(reader, rec, r, p.parent_path().native_string());
      if(!carried_.empty()) {
        if(auto const it = carried_.find(entry.full_path().string());
           it != carried_.end()) {
          auto const& carried = it->second;
          if(!entry.size) {
            entry.size = carried.size;
          }
          if(!entry.created) {
            entry.created = carried.created;
          }
          if(!entry.accessed) {
            entry.accessed = carried.accessed;
          }
          if(!entry.modified) {
            entry.modified = carried.modified;
          }
        }
      }

      if(needs_stat) {
        paths.push_back(std::move(p));
        rows.push_back(r);
      }

      entries.push_back(std::move(entry));
    };

    if(ascending_) {
      for(long r = from; r < to; ++r) {
        add_entry(r, *(view.begin() + r));
      }
    }
    else {
      auto reversed = view | std::views::reverse;
      for(long r = from; r < to; ++r) {
        add_entry(r, *(reversed.begin() + r));
      }
    }
    return entries;
  };

  bool const has_overlap = (cache_version_ == view_version_) &&
                           !batch_cache_.empty() && cache_from_ >= 0 &&
                           cache_to_ > cache_from_ && cache_from < cache_to_ &&
                           cache_to > cache_from_;

  if(!has_overlap) {
    batch_cache_.clear();
    cache_from_ = cache_from;
    cache_to_ = cache_to;
    cache_version_ = view_version_;
    auto entries = build_entries(cache_from, cache_to);
    for(auto& entry : entries) {
      batch_cache_.push_back(std::move(entry));
    }
  }
  else {
    if(cache_from > cache_from_) {
      batch_cache_.erase_begin(static_cast<std::size_t>(cache_from - cache_from_));
      cache_from_ = cache_from;
    }

    if(cache_to < cache_to_) {
      batch_cache_.erase_end(static_cast<std::size_t>(cache_to_ - cache_to));
      cache_to_ = cache_to;
    }

    if(cache_from < cache_from_) {
      auto entries = build_entries(cache_from, cache_from_);
      for(auto& entry : std::views::reverse(entries)) {
        batch_cache_.push_front(std::move(entry));
      }
      cache_from_ = cache_from;
    }

    if(cache_to > cache_to_) {
      auto entries = build_entries(cache_to_, cache_to);
      for(auto& entry : entries) {
        batch_cache_.push_back(std::move(entry));
      }
      cache_to_ = cache_to;
    }
  }

  if(needs_stat && !paths.empty()) {
    RequestStats(paths, std::move(rows), stat_options);
  }
}

void RecordViewCache::RequestStats(
    std::vector<fsdb::Path> const& paths,
    std::vector<long> rows,
    fsdb::PathStatOptions const& stat_options) {
  BOOST_ASSERT(db_operator_);
  // Replacing a request that's still running would wait for it, so ask
  // again once it finishes instead.
  if(pending_stat_op_.valid()) {
    if(!pending_stat_op_.is_ready()) {
      refresh_after_pending_ = true;
      return;
    }
    pending_stat_op_.get();
  }

  auto const request_id = ++current_request_id_;
  pending_stat_op_ =
      db_operator_->async_get_stat_for_paths(paths, stat_options)
          .then(
              executor_,
              [this, request_id, rows = std::move(rows)](
                  Future<std::vector<fsdb::RecordProperties>> f) {
                if(request_id != current_request_id_) {
                  // A newer view may want stats, which waited for this.
                  if(refresh_after_pending_) {
                    executor_.submit([this] {
                      if(pending_stat_op_.valid() && pending_stat_op_.is_ready()) {
                        pending_stat_op_.get();
                      }
                      refresh_after_pending_ = false;
                      RefreshStats();
                    });
                  }
                  return;
                }
                try {
                  std::vector<fsdb::RecordProperties> const& results = f.get();
                  auto const reader = db_->reader();
                  auto&& db = *reader;

                  bool updated_any = false;
                  for(std::size_t i = 0; i < std::min(results.size(), rows.size());
                      ++i) {
                    long const row = rows[i];
                    auto&& props = results[i];

                    if(cache_version_ == view_version_ && row >= cache_from_ &&
                       row < cache_to_ &&
                       static_cast<std::size_t>(row - cache_from_) <
                           batch_cache_.size()) {
                      auto&& cache = batch_cache_[row - cache_from_];

                      if(!stored_for_all(db).has_size()) {
                        cache.size = props.size();
                      }
                      if(!stored_for_all(db).has_modified()) {
                        cache.modified = props.modified();
                      }
                      if(!stored_for_all(db).has_accessed()) {
                        cache.accessed = props.accessed();
                      }
                      if(!stored_for_all(db).has_created()) {
                        cache.created = props.created();
                      }
                      updated_any = true;
                    }
                  }

                  if(updated_any) {
                    // GetRow returns a copy of the last row, which may
                    // be one we just updated.
                    last_row_ = -1;
                    if(provider_) {
                      provider_->RowsUpdated();
                    }
                  }
                }
                catch(std::exception const& e) {
                  LOG(WARNING) << "Couldn't read file properties: " << e.what();
                }
                catch(...) {
                  LOG(WARNING) << "Couldn't read file properties";
                }

                if(latest_hint_from_ >= 0 && latest_hint_to_ > latest_hint_from_ &&
                   (latest_hint_from_ < cache_from_ || latest_hint_to_ > cache_to_ ||
                    cache_version_ != view_version_)) {
                  executor_.submit([this, request_id] {
                    if(request_id == current_request_id_) {
                      if(pending_stat_op_.valid() && pending_stat_op_.is_ready()) {
                        pending_stat_op_.get();
                      }
                      if(db_ && view_) {
                        auto const reader = db_->reader();
                        ProcessCacheHint(reader, latest_hint_from_, latest_hint_to_);
                      }
                    }
                  });
                }
              });
}

void RecordViewCache::RefreshStats() {
  if(!db_ || !view_ || cache_version_ != view_version_ || batch_cache_.empty()) {
    return;
  }

  fsdb::PathStatOptions stat_options;
  {
    auto reader = db_->reader();
    if(!missing_columns(*reader, stat_options)) {
      return;
    }
  }

  std::vector<fsdb::Path> paths;
  std::vector<long> rows;
  paths.reserve(batch_cache_.size());
  rows.reserve(batch_cache_.size());
  for(auto const& row : batch_cache_) {
    paths.emplace_back(row.full_path().generic_string());
    rows.push_back(row.row);
  }
  RequestStats(paths, std::move(rows), stat_options);
}
