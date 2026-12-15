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
#ifndef FSDB_TEST_ORDINALCHECKS_HPP
#define FSDB_TEST_ORDINALCHECKS_HPP
#pragma once

#include <boost/test/unit_test.hpp>

#include <cstddef>

#include "RecordCompare.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Ordinal.hpp"

namespace ordinal_checks {

// The ordinals keep records that compare as equivalent in a fixed order,
// files before directories and then by id, so that find() can go straight to
// a record. The order is internal to the ordinals, but it's what
// find() relies on, so this checks it.
template <typename Compare>
std::size_t count_misordered_ties(
    fsdb::Database const& /*db*/,
    fsdb::Ordinal const& ordinal,
    Compare compare) {
  std::size_t misordered = 0;
  auto it = ordinal.begin();
  auto const end = ordinal.end();
  if(it == end) {
    return 0;
  }
  for(auto next = std::next(it); next != end; ++it, ++next) {
    fsdb::Record const a = *it;
    fsdb::Record const b = *next;
    if(compare(a, b) || compare(b, a)) {
      continue;
    }
    bool const in_order = a.is_file() != b.is_file() ? a.is_file() : a < b;
    misordered += in_order ? 0 : 1;
  }
  return misordered;
}

inline void check_tie_order(fsdb::Database const& db) {
  BOOST_TEST(
      count_misordered_ties(
          db,
          db.ordinal(fsdb::RecordAttribute::Name),
          fsdb::RecordCompareName(db)) == 0);
  BOOST_TEST(
      count_misordered_ties(
          db,
          db.ordinal(fsdb::RecordAttribute::Size),
          fsdb::RecordCompareSize(db)) == 0);
  BOOST_TEST(
      count_misordered_ties(
          db,
          db.ordinal(fsdb::RecordAttribute::CreatedDate),
          fsdb::RecordCompareCreatedDate(db)) == 0);
  BOOST_TEST(
      count_misordered_ties(
          db,
          db.ordinal(fsdb::RecordAttribute::AccessedDate),
          fsdb::RecordCompareAccessedDate(db)) == 0);
  BOOST_TEST(
      count_misordered_ties(
          db,
          db.ordinal(fsdb::RecordAttribute::ModifiedDate),
          fsdb::RecordCompareModifiedDate(db)) == 0);
}

} // namespace ordinal_checks

#endif // FSDB_TEST_ORDINALCHECKS_HPP
