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
#ifndef FSDB_DETAIL_TABLE_HPP
#define FSDB_DETAIL_TABLE_HPP
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include <boost/core/noncopyable.hpp>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <vector>

#include "daily/container/VirtualVector.hpp"
#include "daily/memory/VirtualMemory.hpp"
#include "fsdb/Columns.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/RecordAttribute.hpp"
#include "fsdb/detail/NamePool.hpp"

namespace boost::serialization {
class access;
} // namespace boost::serialization

namespace fsdb::detail {

// A file or directory's name, as an id in the database's NamePool. Parents
// are a column of their own, so that walking up the tree reads only them.
struct Row {
  NameId name;
};

// Where a table keeps its rows and each of its columns.
struct TableRegions {
  daily::VirtualRegion rows;
  daily::VirtualRegion parents;
  daily::VirtualRegion sizes;
  daily::VirtualRegion created;
  daily::VirtualRegion accessed;
  daily::VirtualRegion modified;
};

// The address space for a database's file and directory tables, reserved up
// front so that the tables grow in place and their rows never move.
//
// The rows, and each kind of column, have one range covering both tables:
// the file table's half first, then the directory table's. The halves are
// kSlots elements long, which is the value of a Record's directory bit, so a
// Record's raw id indexes the file table's rows and columns directly for
// either kind of record.
class TableMemory : boost::noncopyable {
 public:
  // The slots in each table. A Record keeps a slot in the 31 bits below its
  // directory bit.
  static constexpr std::size_t kSlots = std::size_t{1} << 31;

  // Reserves the address space, which uses no memory until the tables grow.
  TableMemory();
  TableMemory(TableMemory&& other) noexcept;
  TableMemory& operator=(TableMemory&& other) noexcept;

  TableRegions files() const {
    return regions(0);
  }

  TableRegions directories() const {
    return regions(1);
  }

 private:
  TableRegions regions(std::size_t half) const;

  daily::VirtualMemory memory_;
};

// The rows of every file, or of every directory, indexed by slot, with a
// column of parents and a column for each attribute the table keeps. A slot
// with a null parent is free, apart from the root directory's. The rows and
// columns are kept in the regions the table is given, and the names in the
// pool, both of which must outlive the table. Both tables of a database
// share its pool.
//
// The slots before first_slot() are reserved: slot 0 is the null id in both
// tables, and slot 1 of the directory table is the root. Removing a record
// frees its slot for the next insert to reuse, so slots don't move until the
// table is compacted.
class Table : boost::noncopyable {
 public:
  // Whether the size column is filled in on insert or computed afterwards.
  // Directory sizes are the totals of their contents, worked out once the
  // contents are in, so a directory can be inserted without one.
  enum class Sizes { Inserted, Computed };

  Table(
      TableRegions const& regions,
      NamePool& names,
      Columns columns,
      std::uint32_t reserved_slots,
      Sizes sizes = Sizes::Inserted);
  Table(Table&& other) noexcept;
  Table& operator=(Table&& other) noexcept;

  Row const& row(std::uint32_t slot) const {
    return rows_[slot];
  }

  StringView name(std::uint32_t slot) const {
    return NamePool::name_at(name_base_, rows_[slot].name);
  }

  NamePool const& names() const {
    return *names_;
  }

  Row const* rows() const {
    return rows_.data();
  }

  Directory parent(std::uint32_t slot) const {
    return parents_[slot];
  }

  void set_parent(std::uint32_t slot, Directory parent) {
    parents_[slot] = parent;
  }

  Directory const* parents() const {
    return parents_.data();
  }

  // Whether the slot holds a record. Reserved slots don't.
  bool live(std::uint32_t slot) const {
    return slot >= first_slot_ && slot < rows_.size() &&
           static_cast<bool>(parents_[slot]);
  }

  std::uint32_t first_slot() const {
    return first_slot_;
  }

  // One past the last slot, live or free.
  std::uint32_t end_slot() const {
    return static_cast<std::uint32_t>(rows_.size());
  }

  // The number of records.
  std::size_t size() const {
    return rows_.size() - first_slot_ - free_.size();
  }

  std::size_t free_count() const {
    return free_.size();
  }

  // Returns the new record's slot, or 0 if the table or the pool is full.
  std::uint32_t insert(Directory parent, RecordProperties const& props);
  void erase(std::uint32_t slot);
  // Returns false, leaving the name as it was, if the pool is full.
  bool rename(std::uint32_t slot, StringView name);
  // Gives every record the new id of its name, from the ids compacting the
  // pool gave, indexed by old id.
  void rename_all(std::vector<NameId> const& ids);

  // Moves the records down over the free slots, keeping their order, and
  // returns the new slot of each old one, with 0 for the free slots. Parents
  // aren't updated, because they're slots in the directory table.
  std::vector<std::uint32_t> compact();
  void shrink_to_fit();
  // Removes the columns, freeing their memory. Those the table doesn't have
  // are left out.
  void remove_columns(Columns columns);

  std::uint64_t size(std::uint32_t slot) const {
    return sizes_[slot];
  }
  std::time_t created(std::uint32_t slot) const {
    return created_[slot];
  }
  std::time_t accessed(std::uint32_t slot) const {
    return accessed_[slot];
  }
  std::time_t modified(std::uint32_t slot) const {
    return modified_[slot];
  }

  // Where the attributes are, for loading them ahead of use.
  std::uint64_t const* size_address(std::uint32_t slot) const {
    return sizes_.data() + slot;
  }
  std::time_t const* created_address(std::uint32_t slot) const {
    return created_.data() + slot;
  }
  std::time_t const* accessed_address(std::uint32_t slot) const {
    return accessed_.data() + slot;
  }
  std::time_t const* modified_address(std::uint32_t slot) const {
    return modified_.data() + slot;
  }

  void set_size(std::uint32_t slot, std::uint64_t size) {
    sizes_[slot] = size;
  }
  void set_created(std::uint32_t slot, std::time_t time) {
    created_[slot] = time;
  }
  void set_accessed(std::uint32_t slot, std::time_t time) {
    accessed_[slot] = time;
  }
  void set_modified(std::uint32_t slot, std::time_t time) {
    modified_[slot] = time;
  }

  bool has_size_column() const {
    return columns_.has_size();
  }
  bool has_created_column() const {
    return columns_.has_created();
  }
  bool has_accessed_column() const {
    return columns_.has_accessed();
  }
  bool has_modified_column() const {
    return columns_.has_modified();
  }

  Columns columns() const {
    return columns_;
  }

 private:
  friend class boost::serialization::access;
  template <typename Ar>
  void save(Ar& ar, unsigned version) const;
  template <typename Ar>
  void load(Ar& ar, unsigned version);
  template <typename Ar>
  void serialize(Ar& ar, unsigned version);

  // Adds a slot to the end of each column, or sets a reused one. A computed
  // size that isn't given starts at 0.
  void place(std::uint32_t slot, RecordProperties const& props);
  void rebuild_free_list();

  NamePool* names_;
  // names_->base(), so that reading a name doesn't go through the pool.
  char const* name_base_;
  daily::VirtualVector<Row> rows_;
  daily::VirtualVector<Directory> parents_;
  std::vector<std::uint32_t> free_;
  daily::VirtualVector<std::uint64_t> sizes_;
  daily::VirtualVector<std::time_t> created_;
  daily::VirtualVector<std::time_t> accessed_;
  daily::VirtualVector<std::time_t> modified_;
  Columns columns_;
  std::uint32_t first_slot_ = 1;
  Sizes sizes_source_ = Sizes::Inserted;
};

} // namespace fsdb::detail

#endif // FSDB_DETAIL_TABLE_HPP
