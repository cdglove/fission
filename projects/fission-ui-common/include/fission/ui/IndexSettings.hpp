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
#ifndef FISSION_UI_INDEXSETTINGS_HPP
#define FISSION_UI_INDEXSETTINGS_HPP
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "fsdb/Columns.hpp"
#include "fsdb/RecordAttribute.hpp"

namespace fsdb {
class Database;
class DatabaseCreationInfo;
} // namespace fsdb

namespace fission::ui {

// What the database stores about each record beyond its name and parent, and
// which attributes it keeps a sorted order of ("fast sort"). Names are always
// stored. Dates are stored for files and directories alike.
//
// Each stored attribute costs 8 bytes per record it applies to, and each fast
// sort 4 bytes per record. A fast sort needs its attribute stored, and
// directory sizes are totals of file sizes, so need them too. normalised()
// turns on whatever the settings need.
struct IndexSettings {
  static constexpr std::size_t kBytesPerValue = 8;
  static constexpr std::size_t kBytesPerOrdinalEntry = 4;

  bool file_size = true;
  bool directory_size = false;
  bool modified_date = false;
  bool created_date = false;
  bool accessed_date = false;

  bool fast_name_sort = false;
  bool fast_size_sort = false;
  bool fast_modified_sort = false;
  bool fast_created_sort = false;
  bool fast_accessed_sort = false;

  // Turns on what the settings that are on need.
  IndexSettings normalised() const;
  fsdb::DatabaseCreationInfo creation_info() const;
  // The columns each table stores, which only differ in sizes.
  fsdb::Columns file_columns() const;
  fsdb::Columns directory_columns() const;
  // Removes the columns the database has that these settings don't store,
  // with their ordinals. Views sorted by their attributes are emptied.
  void remove_unwanted_columns(fsdb::Database& db) const;

  // Whether the attribute is stored, for files at least. Name and Path always
  // are.
  bool stores(fsdb::RecordAttribute attribute) const;
  // Whether the attribute has a fast sort. Path always does.
  bool fast_sorts(fsdb::RecordAttribute attribute) const;
  void set_fast_sort(fsdb::RecordAttribute attribute, bool on);

  // Whether the database stores exactly the columns these settings do. If
  // it does, it can be brought in line by adding and removing fast sorts.
  // Otherwise it has to be read again.
  bool columns_match(fsdb::Database const& db) const;
  // Whether the database stores every column these settings do, so that it
  // can be brought in line by removing the others, without reading the
  // filesystem again.
  bool columns_within(fsdb::Database const& db) const;
  // Whether the database has exactly these settings' fast sorts.
  bool fast_sorts_match(fsdb::Database const& db) const;

  // The memory the optional columns and fast sorts take for a database of
  // this many records.
  std::uint64_t memory_bytes(std::uint64_t files, std::uint64_t directories) const;

  friend bool operator==(IndexSettings const&, IndexSettings const&) = default;
};

// The attributes that can have a fast sort, in the order they're shown.
inline constexpr std::array kFastSortAttributes = {
    fsdb::RecordAttribute::Name,
    fsdb::RecordAttribute::Size,
    fsdb::RecordAttribute::ModifiedDate,
    fsdb::RecordAttribute::CreatedDate,
    fsdb::RecordAttribute::AccessedDate,
};

} // namespace fission::ui

#endif // FISSION_UI_INDEXSETTINGS_HPP
