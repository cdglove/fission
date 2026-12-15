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
#ifndef FSDB_BULKRECORDADDER_HPP
#define FSDB_BULKRECORDADDER_HPP
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include <cstddef>
#include <cstdint>
#include <vector>

#include "fsdb/Record.hpp"

namespace fsdb {

class Database;
class RecordCollector;

// Adds records without putting each one in order, and orders them all
// together when resolved, which is much faster for many records.
class BulkRecordAdder {
 public:
  explicit BulkRecordAdder(Database& db);
  BulkRecordAdder(BulkRecordAdder&& other) noexcept;
  BulkRecordAdder& operator=(BulkRecordAdder&&) = delete;
  // Resolves, unless resolving has been skipped.
  ~BulkRecordAdder();

  // Puts the records added since the last resolve in order.
  void resolve();
  // Stops the destructor resolving.
  void skip_resolve(bool skip);

  // These return null if the table is full.
  File add_file_unordered(Directory parent, RecordProperties const& props);
  Directory add_directory_unordered(Directory parent, RecordProperties const& props);

  Database const& target() const {
    return db_;
  }

  Database& target() {
    return db_;
  }

  // Where the adder had got to, for discarding what's added after.
  struct Mark {
    std::size_t reused = 0;
    std::uint32_t files = 0;
    std::uint32_t directories = 0;
  };

 private:
  friend class RecordCollector;
  Mark mark() const;
  // Removes the records added since the mark.
  void discard_after(Mark const& mark);
  void track(Record rec, std::uint32_t slot, std::uint32_t start);

  Database& db_;
  // Records go in free slots first, and are then added to the ends of the
  // tables. Only those in free slots need listing; the rest are the slots
  // from where the tables ended when the adder started or last resolved.
  std::vector<Record> reused_;
  std::uint32_t files_start_ = 0;
  std::uint32_t directories_start_ = 0;
  bool skip_resolve_ = false;
};

} // namespace fsdb

#endif // FSDB_BULKRECORDADDER_HPP
