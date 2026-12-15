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
#ifndef FSDB_RECORD_HPP
#define FSDB_RECORD_HPP
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <functional>
#include <iosfwd>
#include <string>
#include <type_traits>
#include <utility>

#include "daily/utility/CompactOptional.hpp"

namespace boost::serialization {
class access;
} // namespace boost::serialization

namespace fsdb {

class Database;
class Path;
class File;
class Directory;
class Record;

namespace detail {
// fsdb's own way to the slots behind the handles. It's only defined inside
// the library.
struct Access;
template <typename Handle>
class SlotRange;
class RecordRange;
} // namespace detail

template <typename Handle, typename T>
class HandleMap;

// A value of the type, or nothing if it wasn't read, such as the size of
// something that isn't a regular file.
using OptionalSize = daily::compact_optional_max<std::uint64_t>;
using OptionalTime = daily::compact_optional_max<std::time_t>;

// What a record is added with: its name, and whichever attributes are known.
// A database has to be given every attribute it stores, apart from directory
// sizes, which it can compute (see compute_directory_sizes). It ignores the
// ones it doesn't store.
class RecordProperties {
 public:
  explicit RecordProperties(StringView name)
      : name_(name) {
  }
  // Only the view of the name is kept, and a temporary string would be
  // destroyed while it's still in use. Name a string to pass instead. A
  // template so that only strings match it, not what converts to them.
  template <typename String>
    requires std::same_as<std::remove_cv_t<String>, std::string>
  RecordProperties(String&&) = delete;
  RecordProperties& size(OptionalSize val) {
    size_ = val;
    return *this;
  }

  RecordProperties& created(OptionalTime val) {
    created_ = val;
    return *this;
  }

  RecordProperties& accessed(OptionalTime val) {
    accessed_ = val;
    return *this;
  }

  RecordProperties& modified(OptionalTime val) {
    modified_ = val;
    return *this;
  }

  StringView name() const {
    return name_;
  }

  OptionalSize size() const {
    return size_;
  }

  OptionalTime created() const {
    return created_;
  }

  OptionalTime accessed() const {
    return accessed_;
  }

  OptionalTime modified() const {
    return modified_;
  }

  bool has_size() const {
    return size_.has_value();
  }

  bool has_created() const {
    return created_.has_value();
  }

  bool has_accessed() const {
    return accessed_.has_value();
  }

  bool has_modified() const {
    return modified_.has_value();
  }

 private:
  StringView name_;
  OptionalSize size_;
  OptionalTime created_;
  OptionalTime accessed_;
  OptionalTime modified_;
};

// Files, directories and records are handles: each is the id of a slot in the
// database, and its properties are read by passing the database back. An id
// stays the same for as long as its record exists, whatever else changes,
// until Database::compact. Once a record is removed its slot can be reused,
// so an id kept past the removal of its record can refer to a different one.
//
// A default constructed handle is null and refers to nothing.

// A file in a database.
class File {
 public:
  constexpr File() = default;

  constexpr explicit operator bool() const {
    return slot_ != 0;
  }

  friend constexpr bool operator==(File, File) = default;
  friend constexpr auto operator<=>(File, File) = default;

  StringView name(Database const& db) const;
  Directory parent(Database const& db) const;
  Path path(Database const& db) const;
  std::uint64_t size(Database const& db) const;
  std::time_t created(Database const& db) const;
  std::time_t modified(Database const& db) const;
  std::time_t accessed(Database const& db) const;
  // Whether the file is in the database, which is false once it's removed.
  bool exists(Database const& db) const;

 private:
  friend class Database;
  friend class Record;
  friend class detail::RecordRange;
  template <typename Handle, typename T>
  friend class HandleMap;
  friend struct detail::Access;
  friend class boost::serialization::access;
  friend class detail::SlotRange<File>;
  template <typename Ar>
  void serialize(Ar& ar, unsigned /* version */) {
    ar & slot_;
  }

  constexpr explicit File(std::uint32_t slot)
      : slot_(slot) {
  }

  std::uint32_t slot_ = 0;
};

// A directory in a database. The root is the directory above every record
// added, and has no name or parent of its own.
class Directory {
 public:
  constexpr Directory() = default;

  constexpr explicit operator bool() const {
    return slot_ != 0;
  }

  friend constexpr bool operator==(Directory, Directory) = default;
  friend constexpr auto operator<=>(Directory, Directory) = default;

  StringView name(Database const& db) const;
  // The root's parent is null.
  Directory parent(Database const& db) const;
  Path path(Database const& db) const;
  std::uint64_t size(Database const& db) const;
  std::time_t created(Database const& db) const;
  std::time_t modified(Database const& db) const;
  std::time_t accessed(Database const& db) const;
  // Whether the directory is in the database, which is false once it's
  // removed. The root always exists.
  bool exists(Database const& db) const;

 private:
  friend class Database;
  friend class detail::RecordRange;
  template <typename Handle, typename T>
  friend class HandleMap;
  friend struct detail::Access;
  friend class boost::serialization::access;
  friend class Record;
  friend class detail::SlotRange<Directory>;
  template <typename Ar>
  void serialize(Ar& ar, unsigned /* version */) {
    ar & slot_;
  }

  constexpr explicit Directory(std::uint32_t slot)
      : slot_(slot) {
  }

  std::uint32_t slot_ = 0;
};

// A file or a directory. Records order by their ids with every file before
// every directory, which is the order ordinals give records that are otherwise
// equivalent.
class Record {
 public:
  constexpr Record() = default;

  // A File or Directory converts to the Record it is.
  // NOLINTNEXTLINE(misc-explicit-constructor)
  constexpr Record(File file)
      : raw_(file.slot_) {
  }

  // A File or Directory converts to the Record it is.
  // NOLINTNEXTLINE(misc-explicit-constructor)
  constexpr Record(Directory directory)
      : raw_(directory.slot_ == 0 ? 0 : directory.slot_ | kDirectoryBit) {
  }

  constexpr explicit operator bool() const {
    return raw_ != 0;
  }

  friend constexpr bool operator==(Record, Record) = default;
  friend constexpr auto operator<=>(Record, Record) = default;

  constexpr bool is_file() const {
    return raw_ != 0 && (raw_ & kDirectoryBit) == 0;
  }

  constexpr bool is_directory() const {
    return (raw_ & kDirectoryBit) != 0;
  }

  // The file or directory, or null if the record is the other kind.
  constexpr File as_file() const {
    return is_file() ? File(raw_) : File();
  }

  constexpr Directory as_directory() const {
    return is_directory() ? Directory(raw_ & kSlotMask) : Directory();
  }

  StringView name(Database const& db) const;
  Directory parent(Database const& db) const;
  Path path(Database const& db) const;
  std::uint64_t size(Database const& db) const;
  std::time_t created(Database const& db) const;
  std::time_t modified(Database const& db) const;
  std::time_t accessed(Database const& db) const;
  bool exists(Database const& db) const;

 private:
  friend class Database;
  friend struct detail::Access;
  friend class boost::serialization::access;
  template <typename Ar>
  void serialize(Ar& ar, unsigned /* version */) {
    ar & raw_;
  }

  constexpr std::uint32_t slot() const {
    return raw_ & kSlotMask;
  }

  static constexpr std::uint32_t kDirectoryBit = 1u << 31;
  static constexpr std::uint32_t kSlotMask = ~kDirectoryBit;

  std::uint32_t raw_ = 0;
};

// The types that refer to records.
template <typename T>
concept RecordHandle = std::same_as<T, File> || std::same_as<T, Directory> ||
                       std::same_as<T, Record>;

// Calls fn with the record as a File or a Directory.
template <typename Fn>
decltype(auto) visit(Record rec, Fn&& fn) {
  if(rec.is_directory()) {
    return std::forward<Fn>(fn)(rec.as_directory());
  }
  return std::forward<Fn>(fn)(rec.as_file());
}

std::ostream& operator<<(std::ostream& out, File file);
std::ostream& operator<<(std::ostream& out, Directory directory);
std::ostream& operator<<(std::ostream& out, Record rec);

std::size_t hash_value(File file);
std::size_t hash_value(Directory directory);
std::size_t hash_value(Record rec);

} // namespace fsdb

// So that handles can be the keys of unordered containers.
template <>
struct std::hash<fsdb::File> {
  std::size_t operator()(fsdb::File file) const noexcept {
    return fsdb::hash_value(file);
  }
};

template <>
struct std::hash<fsdb::Directory> {
  std::size_t operator()(fsdb::Directory directory) const noexcept {
    return fsdb::hash_value(directory);
  }
};

template <>
struct std::hash<fsdb::Record> {
  std::size_t operator()(fsdb::Record rec) const noexcept {
    return fsdb::hash_value(rec);
  }
};

#endif // FSDB_RECORD_HPP
