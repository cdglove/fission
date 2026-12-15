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
#ifndef FSDB_RECORDKEYS_HPP
#define FSDB_RECORDKEYS_HPP
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include <algorithm>
#include <array>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <iterator>
#include <limits>
#include <ranges>
#include <type_traits>
#include <vector>

#include <boost/assert.hpp>

#include "daily/detail/Prefetch.hpp"

#include "fsdb/Database.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/detail/CaseFold.hpp"

#include "Access.hpp"
#include "RecordCompare.hpp"
#include "Rows.hpp"

namespace fsdb::detail {

// Sorting with a RecordCompare looks up both records' values in the database
// on every comparison. It's much cheaper to look each record's key up once,
// as a number, and sort the records together with their keys.
//
// A keyed record has the record's row rather than its id. Comparing names
// reads the rows, and from an id each read first has to find the record's
// table, which measured the sort of 2,000 records with long shared prefixes
// 60% slower. Rows don't move while records are sorted, and Rows::record gives
// the id back afterwards.
template <typename Key>
struct KeyedRecord {
  Key key;
  Row const* row;
};

// The keys below order records as the RecordCompare that KeyFor maps them
// from. They look values up in the tables by id, so that callers walking a
// table don't need to work out which table a record is in.
//
// A key that only orders records partially, such as a name prefix, also has
// refine(), which compares records whose keys are equal.
template <typename Key>
concept PartialKey = requires(Key const& key, Row const& row) {
  { key.refine(row, row) } -> std::convertible_to<RecordOrdering>;
};

// Agrees with the RecordCompare the key stands in for.
template <typename Key>
RecordOrdering compare_keyed(
    Key const& key,
    KeyedRecord<typename Key::Type> const& a,
    KeyedRecord<typename Key::Type> const& b) {
  if(a.key != b.key) {
    return a.key <=> b.key;
  }
  if constexpr(PartialKey<Key>) {
    return key.refine(*a.row, *b.row);
  }
  else {
    return RecordOrdering::equivalent;
  }
}

// Orders keyed records as the RecordCompare the key stands in for. Equivalent
// records come out in an unspecified order, as they do with the RecordCompare.
template <typename Key>
class KeyOrder {
 public:
  explicit KeyOrder(Key const& key)
      : key_(&key) {
  }

  bool operator()(
      KeyedRecord<typename Key::Type> const& a,
      KeyedRecord<typename Key::Type> const& b) const {
    return compare_keyed(*key_, a, b) < 0;
  }

 private:
  Key const* key_;
};

// Agrees with RecordCompareName. The key packs the first characters of the
// name, so names that share them are refined by comparing the rest.
class NameKey {
 public:
  using Type = std::uint64_t;
  static constexpr std::size_t kKeyChars = sizeof(Type);

  // The tables mustn't change while the key is in use, because it keeps
  // their rows. Sorting compares names many times, and going straight to the
  // rows saves going through the database for each.
  explicit NameKey(Database const& db)
      : rows_{Access::files(db).rows(), Access::directories(db).rows()}
      , names_(&Access::names(db))
      , name_base_(names_->base()) {
  }

  template <typename Handle>
  Type operator()(Handle h) const {
    return key(name(h));
  }

  // Where the key is read from, for loading it ahead of use: the row, then
  // the name the row refers to, which can only be found once the row is
  // loaded.
  void const* location(Record rec) const {
    return &row(rec);
  }
  void const* indirect_location(Record rec) const {
    return names_->location(row(rec).name);
  }

  RecordOrdering refine(Row const& a, Row const& b) const {
    StringView const va = NamePool::name_at(name_base_, a.name);
    StringView const vb = NamePool::name_at(name_base_, b.name);
    std::size_t const count = std::min(va.size(), vb.size());
    // Equal keys mean the names agree as far as the key goes.
    for(std::size_t i = std::min(count, kKeyChars); i < count; ++i) {
      auto const ra = rank(va[i]);
      auto const rb = rank(vb[i]);
      if(ra != rb) {
        return ra <=> rb;
      }
    }
    return va.size() <=> vb.size();
  }

 private:
  // The ranks of the first characters, most significant first. Shorter names
  // are padded with 0, which is no more than any rank, so a name is never
  // after a name it's a prefix of. Where the padding equals a real
  // character's rank, refine tells them apart by length.
  Type key(StringView name) const {
    Type result = 0;
    std::size_t const count = std::min(name.size(), kKeyChars);
    for(std::size_t i = 0; i < count; ++i) {
      result |= Type{rank(name[i])} << (8 * (kKeyChars - 1 - i));
    }
    return result;
  }

  // A character's place in the order RecordCompareName gives characters.
  static std::uint8_t rank(char c) {
    return detail::fold_case(c);
  }

  Row const& row(File file) const {
    return rows_[0][Access::slot(file)];
  }

  Row const& row(Directory directory) const {
    return rows_[1][Access::slot(directory)];
  }

  Row const& row(Record rec) const {
    // A raw id indexes the file rows for either kind (see TableMemory).
    return rows_[0][Access::raw(rec)];
  }

  template <typename Handle>
  StringView name(Handle h) const {
    return NamePool::name_at(name_base_, row(h).name);
  }

  // Initialised from the constructor's argument, so it can't be a default
  // member initialiser.
  // NOLINTNEXTLINE(modernize-use-default-member-init)
  std::array<Row const*, 2> rows_;
  NamePool const* names_;
  char const* name_base_;
};

// Agrees with RecordCompareSize and RecordCompareFileSize.
class SizeKey {
 public:
  using Type = std::uint64_t;

  explicit SizeKey(Database const& db)
      : db_(&db)
      , directories_have_size_(db.directory_columns().has_size()) {
  }

  Type operator()(File file) const {
    std::uint64_t const size = file.size(*db_);
    if(directories_have_size_) {
      return size;
    }
    // Without directory sizes, directories are before every file, so files
    // start at 1.
    BOOST_ASSERT(size != std::numeric_limits<std::uint64_t>::max());
    return size + 1;
  }

  Type operator()(Directory directory) const {
    return directories_have_size_ ? directory.size(*db_) : 0;
  }

  void const* location(Record rec) const {
    return Access::files(*db_).size_address(Access::raw(rec));
  }

 private:
  Database const* db_;
  bool directories_have_size_;
};

// Agrees with RecordCompareModifiedDate.
struct ModifiedDateKey {
  using Type = std::time_t;

  explicit ModifiedDateKey(Database const& db)
      : db_(&db) {
  }

  template <typename Handle>
  Type operator()(Handle h) const {
    return h.modified(*db_);
  }

  void const* location(Record rec) const {
    return Access::files(*db_).modified_address(Access::raw(rec));
  }

  Database const* db_;
};

// Agrees with RecordCompareCreatedDate.
struct CreatedDateKey {
  using Type = std::time_t;

  explicit CreatedDateKey(Database const& db)
      : db_(&db) {
  }

  template <typename Handle>
  Type operator()(Handle h) const {
    return h.created(*db_);
  }

  void const* location(Record rec) const {
    return Access::files(*db_).created_address(Access::raw(rec));
  }

  Database const* db_;
};

// Agrees with RecordCompareAccessedDate.
struct AccessedDateKey {
  using Type = std::time_t;

  explicit AccessedDateKey(Database const& db)
      : db_(&db) {
  }

  template <typename Handle>
  Type operator()(Handle h) const {
    return h.accessed(*db_);
  }

  void const* location(Record rec) const {
    return Access::files(*db_).accessed_address(Access::raw(rec));
  }

  Database const* db_;
};

// The key that stands in for a comparison, or void if it has none.
template <typename Comparison>
struct KeyForComparison {
  using Type = void;
};

template <>
struct KeyForComparison<RecordCompareName> {
  using Type = NameKey;
};

template <>
struct KeyForComparison<RecordCompareSize> {
  using Type = SizeKey;
};

template <>
struct KeyForComparison<RecordCompareFileSize> {
  using Type = SizeKey;
};

template <>
struct KeyForComparison<RecordCompareModifiedDate> {
  using Type = ModifiedDateKey;
};

template <>
struct KeyForComparison<RecordCompareCreatedDate> {
  using Type = CreatedDateKey;
};

template <>
struct KeyForComparison<RecordCompareAccessedDate> {
  using Type = AccessedDateKey;
};

template <typename Comparison>
using KeyFor = KeyForComparison<Comparison>::Type;

template <typename Comparison>
inline constexpr bool kHasKey = !std::is_void_v<KeyFor<Comparison>>;

// The key of a record that could be in either table.
template <typename Key>
Key::Type key_of(Key const& key, Record record) {
  // A key that reads a record without telling files from directories avoids
  // a branch, which on records in no particular order is often mispredicted,
  // throwing away the loads of the rows that follow.
  if constexpr(requires { key(record); }) {
    return key(record);
  }
  else {
    if(record.is_directory()) {
      return key(record.as_directory());
    }
    return key(record.as_file());
  }
}

// How many records ahead keyed_records starts loading keys.
inline constexpr std::size_t kPrefetchDistance = 16;

// A key read through its row, such as a name, which the row refers to.
template <typename Key>
concept IndirectKey = requires(Key const& key, Record rec) {
  { key.indirect_location(rec) } -> std::convertible_to<void const*>;
};

// The records with their keys. Records in no particular order have their
// keys all over the tables, and each is a cache miss. Loading them ahead of
// time lets the misses overlap: without it the loop measured 3 times slower
// over 3M shuffled records. A key read through its row is loaded in two
// steps: the row twice as far ahead, then what it refers to, by which time
// the row is there to read.
template <typename Key, typename Range>
std::vector<KeyedRecord<typename Key::Type>>
keyed_records(Rows const& rows, Key const& key, Range const& records) {
  std::vector<KeyedRecord<typename Key::Type>> keyed;
  keyed.reserve(static_cast<std::size_t>(std::ranges::size(records)));
  auto const end = std::ranges::end(records);
  auto it = std::ranges::begin(records);
  // The records kPrefetchDistance and twice that ahead.
  auto near = std::ranges::next(it, kPrefetchDistance, end);
  auto far = std::ranges::next(it, 2 * kPrefetchDistance, end);
  for(; it != end; ++it) {
    if constexpr(IndirectKey<Key>) {
      if(far != end) {
        daily::detail::prefetch(key.location(*far));
        ++far;
      }
      if(near != end) {
        daily::detail::prefetch(key.indirect_location(*near));
        ++near;
      }
    }
    else if(near != end) {
      daily::detail::prefetch(key.location(*near));
      ++near;
    }
    Record const rec = *it;
    keyed.push_back({key_of(key, rec), rows.row(rec)});
  }
  return keyed;
}

} // namespace fsdb::detail

#endif // FSDB_RECORDKEYS_HPP
