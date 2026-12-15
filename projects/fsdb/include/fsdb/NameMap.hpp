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
#ifndef FSDB_NAMEMAP_HPP
#define FSDB_NAMEMAP_HPP
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include <cstddef>
#include <type_traits> // IWYU pragma: keep
#include <vector>

#include "fsdb/Database.hpp"
#include "fsdb/Record.hpp"

namespace fsdb {

// A value for each distinct name in a database, worked out once per name and
// looked up by record. A database keeps each distinct name once, and names
// repeat a lot, so this is much less work than a value per record whenever
// the value depends only on the name, such as whether a name matches a
// search. On one home directory of 7.7M records there were 1.1M names.
//
// It covers the records and names the database had when it was made.
template <typename T>
class NameMap {
  // std::vector<bool> doesn't give references to its elements.
  static_assert(!std::is_same_v<T, bool>, "Use char rather than bool");

 public:
  // Calls value_of with each name, as a StringView, for the name's value.
  template <typename ValueOf>
  NameMap(Database const& db, ValueOf&& value_of)
      : db_(&db)
      , values_(db.names_->id_end()) {
    // Ids are where names are in the pool, so the values are sparse: those
    // between names are never used.
    detail::NamePool const& names = *db.names_;
    values_[detail::NamePool::kEmpty] = value_of(StringView());
    for(detail::NameId id = names.next(detail::NamePool::kEmpty);
        id != names.id_end();
        id = names.next(id)) {
      if(names.count(id) > 0) {
        values_[id] = value_of(names.name(id));
      }
    }
  }

  // The value of the record's name.
  T const& operator[](File file) const {
    return values_[db_->name_id(file)];
  }

  T const& operator[](Directory directory) const {
    return values_[db_->name_id(directory)];
  }

  T const& operator[](Record rec) const {
    return values_[db_->name_id(rec)];
  }

 private:
  Database const* db_;
  std::vector<T> values_;
};

} // namespace fsdb

#endif // FSDB_NAMEMAP_HPP
