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
#ifndef FSDB_ACCESS_HPP
#define FSDB_ACCESS_HPP
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include <cstdint>

#include "fsdb/Database.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/detail/Table.hpp"

namespace fsdb {
class Ordinals;
} // namespace fsdb

namespace fsdb::detail {

// fsdb's way past the handles' privacy, to the slots behind them and the
// tables they index. The database and the handles declare it a friend, and
// it's only defined here, inside the library.
struct Access {
  static constexpr std::uint32_t kRootSlot = Database::kRootSlot;
  static constexpr std::uint32_t kFirstFileSlot = Database::kFirstFileSlot;
  static constexpr std::uint32_t kFirstDirectorySlot = Database::kFirstDirectorySlot;

  static std::uint32_t slot(File file) {
    return file.slot_;
  }
  static std::uint32_t slot(Directory directory) {
    return directory.slot_;
  }
  static std::uint32_t slot(Record rec) {
    return rec.slot();
  }
  static std::uint32_t raw(Record rec) {
    return rec.raw_;
  }

  static File file(std::uint32_t slot) {
    return File(slot);
  }
  static Directory directory(std::uint32_t slot) {
    return Directory(slot);
  }
  static Record record_from_raw(std::uint32_t raw) {
    Record rec;
    rec.raw_ = raw;
    return rec;
  }

  static Table const& files(Database const& db) {
    return db.files_;
  }
  static Table const& directories(Database const& db) {
    return db.directories_;
  }
  static Table& files(Database& db) {
    return db.files_;
  }
  static Table& directories(Database& db) {
    return db.directories_;
  }
  static Table const& table(Database const& db, Record rec) {
    return db.table(rec);
  }
  static Ordinals& ordinals(Database& db) {
    return *db.ordinals_;
  }
  static Ordinals const& ordinals(Database const& db) {
    return *db.ordinals_;
  }

  // The observer must be removed before it or the database is destroyed.
  static void add_observer(Database& db, RecordObserver& observer);
  static void remove_observer(Database& db, RecordObserver& observer);
  static void notify_values_changed(Database& db, RecordChange change) {
    db.notify_values_changed(change);
  }
  static void notify_bulk_added(Database& db, AddedRecords const& added, Executor& executor) {
    db.notify_bulk_added(added, executor);
  }

  static Row const& row(Database const& db, File file) {
    return db.files_.row(file.slot_);
  }
  static Row const& row(Database const& db, Directory directory) {
    return db.directories_.row(directory.slot_);
  }
  static Row const& row(Database const& db, Record rec) {
    return db.row(rec);
  }

  static NamePool const& names(Database const& db) {
    return *db.names_;
  }

  // Whether every name's count is the number of live records with it, and
  // every name with records can be found. Linear in the records and names,
  // so it's for tests and integrity checks.
  static bool names_counted(Database const& db);
};

} // namespace fsdb::detail

#endif // FSDB_ACCESS_HPP
