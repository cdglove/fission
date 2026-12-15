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
#ifndef FSDB_RECORDCOMPARE_HPP
#define FSDB_RECORDCOMPARE_HPP
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include <compare>
#include "fsdb/Database.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/detail/CaseFold.hpp"

namespace fsdb {

// The result of a three way comparison of records. Weak because comparators
// such as RecordCompareName treat records that are not identical as equivalent.
using RecordOrdering = std::weak_ordering;

namespace detail {
// The database a comparison reads the records from.
struct RecordCompareBase {
 public:
  explicit RecordCompareBase(Database const& db)
      : db_(&db) {
  }

  Database const& db() const {
    return *db_;
  }

 private:
  Database const* db_;
};
} // namespace detail

// Orders names by their bytes, ignoring the case of ASCII letters.
struct RecordCompareName : private detail::RecordCompareBase {
  using RecordCompareBase::RecordCompareBase;
  bool operator()(Record a, Record b) const;
  // Whether a is before, equivalent to, or after b. Agrees with operator(),
  // and is cheaper than calling it both ways round to tell equivalent from
  // after.
  RecordOrdering compare(Record a, Record b) const;
};

// Orders records by their paths, name by name from the top down, with a
// directory before everything below it. Nothing is cached, so it's safe to
// use from several threads, but each comparison of records in different
// directories walks up the tree. Sorting many records is much cheaper with
// sort_records, which doesn't compare paths at all.
class RecordComparePath : private detail::RecordCompareBase {
 public:
  using RecordCompareBase::RecordCompareBase;
  bool operator()(Record a, Record b) const;
};

// Orders records by size. If the database doesn't store directory sizes,
// directories are before every file.
struct RecordCompareSize : private detail::RecordCompareBase {
  using RecordCompareBase::RecordCompareBase;
  bool operator()(Record a, Record b) const;
  // See RecordCompareName::compare.
  RecordOrdering compare(Record a, Record b) const;
};

// Orders by size where directories don't have one, so they're before every
// file.
struct RecordCompareFileSize : private detail::RecordCompareBase {
  using RecordCompareBase::RecordCompareBase;
  bool operator()(Record a, Record b) const;
};

// Orders records by modified date, which the database has to store for
// files and directories.
struct RecordCompareModifiedDate : private detail::RecordCompareBase {
  using RecordCompareBase::RecordCompareBase;
  bool operator()(Record a, Record b) const;
  // See RecordCompareName::compare.
  RecordOrdering compare(Record a, Record b) const;
};

// Orders records by created date, which the database has to store for
// files and directories.
struct RecordCompareCreatedDate : private detail::RecordCompareBase {
  using RecordCompareBase::RecordCompareBase;
  bool operator()(Record a, Record b) const;
  // See RecordCompareName::compare.
  RecordOrdering compare(Record a, Record b) const;
};

// Orders records by accessed date, which the database has to store for
// files and directories.
struct RecordCompareAccessedDate : private detail::RecordCompareBase {
  using RecordCompareBase::RecordCompareBase;
  bool operator()(Record a, Record b) const;
  // See RecordCompareName::compare.
  RecordOrdering compare(Record a, Record b) const;
};

} // namespace fsdb

// RecordCompare is split into it's own inl file because it's a non-trivial
// performance improvement to inline everything, but I was running into circular
// include issues. This allows be separate compilation if I need it again.
#include "RecordCompare.inl" // IWYU pragma: export

#endif // FSDB_RECORDCOMPARE_HPP
