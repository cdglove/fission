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
#ifndef FSDB_RECORDOBSERVER_HPP
#define FSDB_RECORDOBSERVER_HPP
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include <cstddef>
#include <cstdint>

#include "Access.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/RecordAttribute.hpp"
#include "fsdb/detail/Executor.hpp"

namespace fsdb::detail {

// Records added in bulk: those put in slots that were free, and every record
// from the given slots to the ends of the tables.
class AddedRecords {
 public:
  AddedRecords(Span<Record const> reused, std::uint32_t files_from, std::uint32_t directories_from)
      : reused_(reused)
      , files_from_(files_from)
      , directories_from_(directories_from) {
  }

  // The records put in slots that were free.
  Span<Record const> reused() const {
    return reused_;
  }

  std::size_t size(Database const& db) const {
    return reused_.size() + (Access::files(db).end_slot() - files_from_) +
           (Access::directories(db).end_slot() - directories_from_);
  }

  bool empty(Database const& db) const {
    return size(db) == 0;
  }

  // Calls fn with each record, as a File or Directory where it can.
  template <typename Fn>
  void for_each(Database const& db, Fn&& fn) const {
    for(Record rec : reused_) {
      fn(rec);
    }
    Table const& files = Access::files(db);
    for(std::uint32_t slot = files_from_; slot != files.end_slot(); ++slot) {
      fn(Access::file(slot));
    }
    Table const& directories = Access::directories(db);
    for(std::uint32_t slot = directories_from_; slot != directories.end_slot();
        ++slot) {
      fn(Access::directory(slot));
    }
  }

 private:
  Span<Record const> reused_;
  std::uint32_t files_from_;
  std::uint32_t directories_from_;
};

// What a change to a single record changed.
enum class RecordChange {
  // Renamed. This also changes the path of the record and of everything
  // below it.
  Name,
  // Moved to a different parent. This also changes the path of everything
  // below it.
  Parent,
  Size,
  Created,
  Modified,
  Accessed,
};

// Told about every change to a database's records, so that it can keep
// something derived from them, such as an ordinal, up to date. The database
// tells its ordinals first, then the observers in the order they were added.
//
// Changes to a single record come as a pair: on_changing while the record
// still has its old value, then on_changed once it has the new one. Pairs
// don't nest, so an observer can keep what it found in on_changing until the
// matching on_changed.
class RecordObserver {
 public:
  // After rec was added.
  virtual void on_added(Record rec) = 0;
  // After a BulkRecordAdder added records without telling observers of each.
  virtual void on_bulk_added(AddedRecords const& added, Executor& executor) = 0;
  // Before rec is removed, while it can still be read.
  virtual void on_removing(Record rec) = 0;
  virtual void on_changing(Record rec, RecordChange change) = 0;
  virtual void on_changed(Record rec, RecordChange change) = 0;
  // After any number of records' values were changed at once, without
  // on_changing and on_changed for each. Records added in bulk and not yet
  // resolved are left to on_bulk_added, which follows.
  virtual void on_values_changed(RecordChange change) = 0;
  // After Database::compact changed the ids of records.
  virtual void on_remapped(Remap const& remap) = 0;
  // After the database's records were replaced all at once, by assigning,
  // loading or moving from it. Nothing kept from before refers to them.
  virtual void on_reset() = 0;
  // Before the database stops maintaining an ordinal and lets its records go.
  virtual void on_ordinal_untracking(RecordAttribute which) = 0;
  // Before the database removes a column the attribute is read from, or
  // that changes its order. Its ordinal, if any, is untracked first.
  virtual void on_column_removing(RecordAttribute which) = 0;

 protected:
  RecordObserver() = default;
  RecordObserver(RecordObserver const&) = default;
  RecordObserver& operator=(RecordObserver const&) = default;
  ~RecordObserver() = default;
};

} // namespace fsdb::detail

#endif // FSDB_RECORDOBSERVER_HPP
