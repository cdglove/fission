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
#ifndef FSDB_ORDINALORDER_HPP
#define FSDB_ORDINALORDER_HPP
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <type_traits>
#include <vector>

#include "RecordCompare.hpp"
#include "RecordObserver.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Ordinal.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/detail/Executor.hpp"

// The order of the ordinals, which views that sort by the same attribute
// share, so that a view can be built from an ordinal, or read it in place,
// without changing the order.

namespace fsdb {

// The order of an ordinal. Records that the comparison considers equivalent
// are ordered with files before directories and then by id, which means that
// every record has exactly one place in the ordinal. Searching for a record
// can then go straight to it instead of searching for the first of the
// equivalent records and scanning along them. The order is internal to the
// ordinals: nothing outside should rely on how equivalent records are
// ordered.
//
// Ids don't change while records exist, and compaction keeps their order, so
// a record's place among equivalent records doesn't change either.
template <typename Comparison>
class TieBrokenCompare {
 public:
  explicit TieBrokenCompare(Database const& db)
      : compare_(db) {
  }

  bool operator()(Record a, Record b) const {
    auto const result = three_way(a, b);
    if(result != 0) {
      return result < 0;
    }
    return a < b;
  }

 private:
  RecordOrdering three_way(Record a, Record b) const {
    if constexpr(requires { compare_.compare(a, b); }) {
      return compare_.compare(a, b);
    }
    else {
      if(compare_(a, b)) {
        return RecordOrdering::less;
      }
      return compare_(b, a) ? RecordOrdering::greater : RecordOrdering::equivalent;
    }
  }

  Comparison compare_;
};

// The path ordinal has no equivalent records, so it keeps its comparison.
template <typename Comparison>
inline constexpr bool kBreaksTies = !std::is_same_v<Comparison, RecordComparePath>;

template <typename Comparison>
using OrderFor =
    std::conditional_t<kBreaksTies<Comparison>, TieBrokenCompare<Comparison>, Comparison>;

namespace detail {

// Every record in the database, or just those added, in the order of the
// ordinal. Instantiated for each comparison an ordinal uses.
template <typename Comparison>
std::vector<Record>
sorted_records(Database const& db, AddedRecords const* only, Executor& executor);

// As sorted_records, but added to the end of out, which saves copying them
// there from a vector.
template <typename Comparison>
void append_sorted_records(
    Database const& db,
    AddedRecords const* only,
    Executor& executor,
    Ordinal::ContainerType& out);

// Records that reuse slots are listed rather than found from the slots, so
// listing these, with no slots after the ends of the tables, gives just them.
inline AddedRecords only_these(Database const& db, Span<Record const> records) {
  return {records, Access::files(db).end_slot(), Access::directories(db).end_slot()};
}

// Sorts records again, in the order of the ordinal, after their values
// changed. Sorting by key needs an array of the keys, which is 16 bytes a
// record, but no other copy: the records are written back over the old ones.
// That's faster than sorting them where they are by comparing them, from
// about 1M records by 2.5 times or more (bench-fsdb-segmented-sort).
template <typename Comparison>
void resort(Database const& db, Ordinal::ContainerType& records, Executor& executor);

// merge_sorted inserts new records one at a time while the container has
// more than this many records per new record, and otherwise rebuilds it.
// Measured with bench-fsdb-ordinal-container (the BulkInsert and BulkGallop
// benchmarks), the crossover is between 100 and 1000.
constexpr std::size_t kResolveInsertRatio = 256;

// partition_point in [first, c.end()) for a partition point expected to be
// near first, where remaining is the number of elements in that range. Probes
// 1, 2, 4, ... elements ahead until one fails pred, then binary searches
// within the last step. This takes about 2 * log2(distance to the result)
// calls to pred, so it's cheap whether the result is near or far.
template <typename Container, typename Iterator, typename Pred>
Iterator gallop_partition_point(
    Container& c,
    Iterator first,
    std::size_t remaining,
    Pred const& pred) {
  auto lo = first;
  std::size_t step = 1;
  while(step <= remaining) {
    auto probe = lo;
    probe += static_cast<std::ptrdiff_t>(step - 1);
    if(!pred(*probe)) {
      return c.partition_point(lo, probe, pred);
    }
    lo = std::next(probe);
    remaining -= step;
    step *= 2;
  }
  return c.partition_point(lo, c.end(), pred);
}

// upper_bound in [first, c.end()) for a value expected to be near first. See
// gallop_partition_point.
template <typename Container, typename Compare>
Container::iterator gallop_upper_bound(
    Container& c,
    typename Container::iterator first,
    std::size_t remaining,
    typename Container::value_type const& value,
    Compare const& compare) {
  return gallop_partition_point(c, first, remaining, [&](auto const& element) {
    return !compare(value, element);
  });
}

// Puts sorted, which is in compare's order, into into, which is too.
template <typename Container, typename Range, typename Compare>
void merge_sorted(Container& into, Range const& sorted, Compare const& compare) {
  if(std::size(sorted) * kResolveInsertRatio < into.size()) {
    // Small batches relative to the container are inserted individually.
    // The new records are sorted so each search can start after the previous
    // insertion.
    auto pos = into.begin();
    for(auto const& rec : sorted) {
      pos = into.upper_bound(pos, into.end(), rec, compare);
      pos = std::next(into.insert(pos, rec));
    }
    return;
  }

  // Otherwise rebuild in one pass, copying the existing records between the
  // new ones. Unlike a merge, the existing records aren't each compared:
  // galloping from the previous position finds where the next new record
  // goes in about 2 * log2(records skipped) comparisons.
  Container merged;
  auto it = into.begin();
  auto remaining = into.size();
  for(auto const& rec : sorted) {
    auto pos = gallop_upper_bound(into, it, remaining, rec, compare);
    for(; it != pos; ++it, --remaining) {
      merged.push_back(*it);
    }
    merged.push_back(rec);
  }
  for(; it != into.end(); ++it) {
    merged.push_back(*it);
  }
  into = std::move(merged);
}

} // namespace detail

} // namespace fsdb

#endif // FSDB_ORDINALORDER_HPP
