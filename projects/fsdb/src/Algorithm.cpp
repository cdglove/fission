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
#include "fsdb/Algorithm.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <stdexcept>
#include <vector>

#include <boost/throw_exception.hpp>

#include "Access.hpp"
#include "Ancestry.hpp"
#include "Ordinals.hpp"
#include "fsdb/Database.hpp"

namespace fsdb {

namespace {

std::size_t directory_depth(Database const& db, Directory directory) {
  std::size_t result = 0;
  for(; directory != db.root(); directory = directory.parent(db)) {
    ++result;
  }
  return result;
}

// The directory itself for a directory, otherwise the directory it's in.
Directory innermost_directory(Database const& db, Record rec) {
  if(Directory dir = rec.as_directory()) {
    return dir;
  }
  return rec.parent(db);
}

// Up to n of the records below the directory with the largest keys, largest
// first. Records with equal keys stay in path order.
template <typename Key>
std::vector<Record> largest_by(
    Database const& db,
    Directory directory,
    std::size_t n,
    bool include_directories,
    Key key) {
  struct Keyed {
    decltype(key(Record())) value;
    std::size_t index = 0;
    Record record;
  };

  std::vector<Keyed> keyed;
  for_each_descendant(db, directory, [&](Record rec) {
    if(include_directories || rec.is_file()) {
      keyed.push_back({key(rec), keyed.size(), rec});
    }
  });

  auto const count = std::min(n, keyed.size());
  std::partial_sort(
      keyed.begin(),
      keyed.begin() + static_cast<std::ptrdiff_t>(count),
      keyed.end(),
      [](Keyed const& a, Keyed const& b) {
        return a.value != b.value ? b.value < a.value : a.index < b.index;
      });

  std::vector<Record> result;
  result.reserve(count);
  std::transform(
      keyed.begin(),
      keyed.begin() + static_cast<std::ptrdiff_t>(count),
      std::back_inserter(result),
      [](Keyed const& k) { return k.record; });
  return result;
}

} // namespace

bool is_ancestor_of(Database const& db, Directory ancestor, Record rec) {
  return detail::is_ancestor_of(db, ancestor, rec);
}

std::size_t depth(Database const& db, Record rec) {
  return detail::depth(db, rec);
}

Ordinal::ContainerType::const_iterator detail::skip_descendants(
    Database const& db,
    Directory directory,
    Ordinal::ContainerType::const_iterator from,
    Ordinal::ContainerType::const_iterator end) {
  auto const below = [&](Record rec) {
    return detail::is_ancestor_of(db, directory, rec);
  };
  auto low = from;
  std::ptrdiff_t step = 1;
  while(end - low >= step) {
    auto const probe = low + (step - 1);
    if(!below(*probe)) {
      return std::partition_point(low, probe, below);
    }
    low = probe + 1;
    step *= 2;
  }
  return std::partition_point(low, end, below);
}

Ordinal::ViewType detail::descendant_view(Database const& db, Directory directory) {
  PathOrdinal const& path = Access::ordinals(db).path();
  if(directory == db.root()) {
    return path.records();
  }
  return path.get_descendant_range(path.find(directory));
}

Directory common_ancestor(Database const& db, Record a, Record b) {
  Directory x = innermost_directory(db, a);
  Directory y = innermost_directory(db, b);
  std::size_t depth_x = directory_depth(db, x);
  std::size_t depth_y = directory_depth(db, y);
  for(; depth_x > depth_y; --depth_x) {
    x = x.parent(db);
  }
  for(; depth_y > depth_x; --depth_y) {
    y = y.parent(db);
  }
  while(x != y) {
    x = x.parent(db);
    y = y.parent(db);
  }
  return x;
}

std::size_t descendant_count(Database const& db, Directory directory) {
  if(directory == db.root()) {
    return db.record_count();
  }
  auto range = detail::descendant_view(db, directory);
  return static_cast<std::size_t>(std::distance(range.begin(), range.end()));
}

DescendantTotals descendant_totals(Database const& db, Directory directory) {
  DescendantTotals totals;
  bool const sizes = db.file_columns().has_size();
  if(sizes) {
    totals.file_bytes = 0;
  }
  for_each_descendant(db, directory, [&](Record rec) {
    if(File const file = rec.as_file()) {
      ++totals.files;
      if(sizes) {
        *totals.file_bytes += file.size(db);
      }
    }
    else {
      ++totals.directories;
    }
  });
  return totals;
}

std::vector<Record> largest(
    Database const& db,
    Directory directory,
    std::size_t n,
    RecordAttribute attr) {
  auto const require = [](bool has_column) {
    if(!has_column) {
      BOOST_THROW_EXCEPTION(
          std::invalid_argument(
              "The database doesn't have this attribute for files."));
    }
  };

  switch(attr) {
    case RecordAttribute::Size:
      require(db.file_columns().has_size());
      return largest_by(
          db,
          directory,
          n,
          db.directory_columns().has_size(),
          [&db](Record rec) { return rec.size(db); });
    case RecordAttribute::ModifiedDate:
      require(db.file_columns().has_modified());
      return largest_by(
          db,
          directory,
          n,
          db.directory_columns().has_modified(),
          [&db](Record rec) { return rec.modified(db); });
    case RecordAttribute::CreatedDate:
      require(db.file_columns().has_created());
      return largest_by(
          db,
          directory,
          n,
          db.directory_columns().has_created(),
          [&db](Record rec) { return rec.created(db); });
    case RecordAttribute::AccessedDate:
      require(db.file_columns().has_accessed());
      return largest_by(
          db,
          directory,
          n,
          db.directory_columns().has_accessed(),
          [&db](Record rec) { return rec.accessed(db); });
    case RecordAttribute::None:
    case RecordAttribute::Name:
    case RecordAttribute::Path:
    case RecordAttribute::NumRecordAttributes:
      break;
  }

  BOOST_THROW_EXCEPTION(
      std::invalid_argument("Records can only be ranked by size or a date."));
}

} // namespace fsdb
