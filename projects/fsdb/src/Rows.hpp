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
#ifndef FSDB_ROWS_HPP
#define FSDB_ROWS_HPP
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include <cstdint>

#include "Access.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/detail/Table.hpp"

namespace fsdb::detail {

// The rows of both tables, for going between records and their rows while the
// tables don't change. A record's raw id is the offset of its row from the
// start of the file rows, for either kind (see TableMemory).
class Rows {
 public:
  explicit Rows(Database const& db)
      : base_(Access::files(db).rows())
      , directories_(base_ + TableMemory::kSlots)
      , parents_(Access::files(db).parents()) {
  }

  Row const* row(Record rec) const {
    return base_ + Access::raw(rec);
  }

  Directory parent(Record rec) const {
    return parents_[Access::raw(rec)];
  }

  bool is_file(Row const* row) const {
    return row < directories_;
  }

  Record record(Row const* row) const {
    return Access::record_from_raw(static_cast<std::uint32_t>(row - base_));
  }

 private:
  Row const* base_;
  Row const* directories_;
  // Indexed by raw id in the same way as the rows.
  Directory const* parents_;
};

} // namespace fsdb::detail

#endif // FSDB_ROWS_HPP
