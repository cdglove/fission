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
#ifndef FSDB_HANDLEMAP_HPP
#define FSDB_HANDLEMAP_HPP
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include <boost/assert.hpp>
#include <cstddef>
#include <type_traits>
#include <vector>

#include "fsdb/Database.hpp"
#include "fsdb/Record.hpp"

namespace fsdb {

// A value for each file or each directory in a database, kept in a flat
// array indexed by id. It covers the records the database had when it was
// made: records added later, and ids from other databases, aren't in it.
template <typename Handle, typename T>
class HandleMap {
  static_assert(
      std::is_same_v<Handle, File> || std::is_same_v<Handle, Directory>,
      "Records are in two tables, so a map is for files or for directories");
  // std::vector<bool> doesn't give references to its elements.
  static_assert(!std::is_same_v<T, bool>, "Use char rather than bool");

 public:
  explicit HandleMap(Database const& db, T const& value = T())
      : values_(table(db).end_slot(), value) {
  }

  T& operator[](Handle h) {
    BOOST_ASSERT(h.slot_ < values_.size());
    return values_[h.slot_];
  }

  T const& operator[](Handle h) const {
    BOOST_ASSERT(h.slot_ < values_.size());
    return values_[h.slot_];
  }

  // Whether the id is one the map has a value for.
  bool covers(Handle h) const {
    return h.slot_ < values_.size();
  }

 private:
  static detail::Table const& table(Database const& db) {
    if constexpr(std::is_same_v<Handle, File>) {
      return db.files_;
    }
    else {
      return db.directories_;
    }
  }

  std::vector<T> values_;
};

template <typename T>
using FileMap = HandleMap<File, T>;

template <typename T>
using DirectoryMap = HandleMap<Directory, T>;

} // namespace fsdb

#endif // FSDB_HANDLEMAP_HPP
