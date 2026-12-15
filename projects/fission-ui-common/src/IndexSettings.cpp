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
#include "fission/ui/IndexSettings.hpp"

#include <algorithm>

#include "fsdb/Database.hpp"
#include "fsdb/Ordinal.hpp"

namespace fission::ui {

IndexSettings IndexSettings::normalised() const {
  IndexSettings s = *this;
  s.file_size = s.file_size || s.directory_size || s.fast_size_sort;
  s.modified_date = s.modified_date || s.fast_modified_sort;
  s.created_date = s.created_date || s.fast_created_sort;
  s.accessed_date = s.accessed_date || s.fast_accessed_sort;
  return s;
}

fsdb::DatabaseCreationInfo IndexSettings::creation_info() const {
  IndexSettings const s = normalised();
  // The ordinals first, as tracking one turns its columns on, then exactly
  // the columns wanted. The size ordinal turns on directory sizes but only
  // needs file sizes.
  return fsdb::DatabaseCreationInfo()
      .track_name_ordinal(s.fast_name_sort)
      .track_size_ordinal(s.fast_size_sort)
      .track_modified_ordinal(s.fast_modified_sort)
      .track_created_ordinal(s.fast_created_sort)
      .track_accessed_ordinal(s.fast_accessed_sort)
      .file_columns(s.file_columns())
      .directory_columns(s.directory_columns());
}

fsdb::Columns IndexSettings::file_columns() const {
  IndexSettings const s = normalised();
  return fsdb::Columns()
      .set(fsdb::Columns::Size, s.file_size)
      .set(fsdb::Columns::ModifiedDate, s.modified_date)
      .set(fsdb::Columns::CreatedDate, s.created_date)
      .set(fsdb::Columns::AccessedDate, s.accessed_date);
}

fsdb::Columns IndexSettings::directory_columns() const {
  return file_columns().set(fsdb::Columns::Size, normalised().directory_size);
}

void IndexSettings::remove_unwanted_columns(fsdb::Database& db) const {
  db.remove_file_columns(db.file_columns() - file_columns());
  db.remove_directory_columns(db.directory_columns() - directory_columns());
}

bool IndexSettings::stores(fsdb::RecordAttribute attribute) const {
  switch(attribute) {
    case fsdb::RecordAttribute::Name:
    case fsdb::RecordAttribute::Path:
      return true;
    case fsdb::RecordAttribute::Size:
      return file_size;
    case fsdb::RecordAttribute::ModifiedDate:
      return modified_date;
    case fsdb::RecordAttribute::CreatedDate:
      return created_date;
    case fsdb::RecordAttribute::AccessedDate:
      return accessed_date;
    case fsdb::RecordAttribute::None:
    case fsdb::RecordAttribute::NumRecordAttributes:
      break;
  }
  return false;
}

bool IndexSettings::fast_sorts(fsdb::RecordAttribute attribute) const {
  switch(attribute) {
    case fsdb::RecordAttribute::Path:
      return true;
    case fsdb::RecordAttribute::Name:
      return fast_name_sort;
    case fsdb::RecordAttribute::Size:
      return fast_size_sort;
    case fsdb::RecordAttribute::ModifiedDate:
      return fast_modified_sort;
    case fsdb::RecordAttribute::CreatedDate:
      return fast_created_sort;
    case fsdb::RecordAttribute::AccessedDate:
      return fast_accessed_sort;
    case fsdb::RecordAttribute::None:
    case fsdb::RecordAttribute::NumRecordAttributes:
      break;
  }
  return false;
}

void IndexSettings::set_fast_sort(fsdb::RecordAttribute attribute, bool on) {
  switch(attribute) {
    case fsdb::RecordAttribute::Name:
      fast_name_sort = on;
      return;
    case fsdb::RecordAttribute::Size:
      fast_size_sort = on;
      return;
    case fsdb::RecordAttribute::ModifiedDate:
      fast_modified_sort = on;
      return;
    case fsdb::RecordAttribute::CreatedDate:
      fast_created_sort = on;
      return;
    case fsdb::RecordAttribute::AccessedDate:
      fast_accessed_sort = on;
      return;
    case fsdb::RecordAttribute::Path:
    case fsdb::RecordAttribute::None:
    case fsdb::RecordAttribute::NumRecordAttributes:
      break;
  }
}

bool IndexSettings::columns_match(fsdb::Database const& db) const {
  return db.file_columns() == file_columns() &&
         db.directory_columns() == directory_columns();
}

bool IndexSettings::columns_within(fsdb::Database const& db) const {
  return db.file_columns().contains(file_columns()) &&
         db.directory_columns().contains(directory_columns());
}

bool IndexSettings::fast_sorts_match(fsdb::Database const& db) const {
  return std::ranges::all_of(kFastSortAttributes, [&](fsdb::RecordAttribute a) {
    return db.ordinal(a).active() == fast_sorts(a);
  });
}

std::uint64_t IndexSettings::memory_bytes(
    std::uint64_t files,
    std::uint64_t directories) const {
  IndexSettings const s = normalised();
  std::uint64_t const records = files + directories;
  std::uint64_t bytes = 0;
  if(s.file_size) {
    bytes += kBytesPerValue * files;
  }
  if(s.directory_size) {
    bytes += kBytesPerValue * directories;
  }
  for(bool const date : {s.modified_date, s.created_date, s.accessed_date}) {
    if(date) {
      bytes += kBytesPerValue * records;
    }
  }
  for(fsdb::RecordAttribute const a : kFastSortAttributes) {
    if(s.fast_sorts(a)) {
      bytes += kBytesPerOrdinalEntry * records;
    }
  }
  return bytes;
}

} // namespace fission::ui
