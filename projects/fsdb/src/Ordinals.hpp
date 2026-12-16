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
#ifndef FSDB_ORDINALS_HPP
#define FSDB_ORDINALS_HPP
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include <boost/core/noncopyable.hpp>
#include <cstddef>
#include <iterator>
#include <optional>

#include "Access.hpp"
#include "RecordObserver.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Ordinal.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/detail/Executor.hpp"

namespace boost::serialization {
class access;
} // namespace boost::serialization

namespace fsdb {

struct RecordCompareName;
struct RecordCompareSize;
struct RecordCompareCreatedDate;
struct RecordCompareAccessedDate;
struct RecordCompareModifiedDate;
class RecordComparePath;

// An Ordinal kept in the order of Comparison as records are added, removed
// and changed.
template <typename Comparison>
class GenericOrdinal : public Ordinal {
 public:
  explicit GenericOrdinal(Database const& db);
  GenericOrdinal(GenericOrdinal&& other) = default;
  GenericOrdinal& operator=(GenericOrdinal&& other) = default;
  void set_database(Database const& db);
  // Orders every record in the database.
  void prepare(detail::Executor& executor);
  // Adds records that are in the database but not yet in the ordinal.
  void resolve(detail::AddedRecords const& added, detail::Executor& executor);
  void remove(Record rec);
  void add(Record rec);
  // Explicitly instantiated in Ordinals.cpp for every Comparison type.
  ContainerType::const_iterator find(Record rec) const override; // NOLINT(portability-template-virtual-member-function)
  ContainerType::iterator find(Record rec);
  void handle_record_changed(ContainerType::iterator old_location, Record rec);
  // Sorts the records it has again, after their values changed. Unlike
  // prepare, it doesn't add records it doesn't have.
  void reorder();
  // Replaces each record with its id after compaction. Compaction keeps the
  // order of ids, so the order doesn't change.
  void remap(Remap const& remap);
  // Stops maintaining this ordinal and releases its records.
  // It must be regenerated before it can be used again.
  void untrack();
  void shrink_to_fit();
  void verify_integrity() const;

  Database const& db() const {
    return *db_;
  }

 protected:
  template <typename Compare>
  auto lower_bound(Record rec, Compare const& compare) {
    return records_.lower_bound(records_.begin(), records_.end(), rec, compare);
  }

  template <typename Compare>
  auto upper_bound(Record rec, Compare const& compare) {
    return records_.upper_bound(records_.begin(), records_.end(), rec, compare);
  }

  template <typename Compare>
  auto lower_bound(Record rec, Compare const& compare) const {
    return records_.lower_bound(records_.begin(), records_.end(), rec, compare);
  }

  template <typename Compare>
  auto lower_bound(
      ContainerType::iterator begin,
      ContainerType::iterator end,
      Record rec,
      Compare const& compare) {
    return records_.lower_bound(begin, end, rec, compare);
  }

 private:
  Database const* db_;
};

extern template class GenericOrdinal<RecordCompareName>;
extern template class GenericOrdinal<RecordCompareSize>;
extern template class GenericOrdinal<RecordCompareCreatedDate>;
extern template class GenericOrdinal<RecordCompareAccessedDate>;
extern template class GenericOrdinal<RecordCompareModifiedDate>;
extern template class GenericOrdinal<RecordComparePath>;

// The ordinal of each attribute.
class NameOrdinal : public GenericOrdinal<RecordCompareName> {
 public:
  using GenericOrdinal::GenericOrdinal;
};

class SizeOrdinal : public GenericOrdinal<RecordCompareSize> {
 public:
  using GenericOrdinal::GenericOrdinal;
};

class CreatedOrdinal : public GenericOrdinal<RecordCompareCreatedDate> {
 public:
  using GenericOrdinal::GenericOrdinal;
};

class AccessedOrdinal : public GenericOrdinal<RecordCompareAccessedDate> {
 public:
  using GenericOrdinal::GenericOrdinal;
};

class ModifiedOrdinal : public GenericOrdinal<RecordCompareModifiedDate> {
 public:
  using GenericOrdinal::GenericOrdinal;
};

// The path ordinal is special because reordering a one item
// can reorder several (the descendants).
class PathOrdinal : public GenericOrdinal<RecordComparePath> {
 public:
  explicit PathOrdinal(Database const& db);

  // The records below the directory at of, which follow it.
  SliceType get_descendant_range(ContainerType::iterator of);
  ViewType get_descendant_range(ContainerType::const_iterator of) const;
  void handle_records_changed(SliceType changed_range, Record rec);

  // The record whose path has these components, from the top down, or end()
  // if there isn't one.
  ContainerType::const_iterator find_path(Span<StringView const> components) const;
};

// Which of the optional ordinals Ordinals keeps, from DatabaseCreationInfo.
class OrdinalsCreationInfo {
 public:
  explicit OrdinalsCreationInfo(Database const& db)
      : db_(&db) {
  }
  OrdinalsCreationInfo& track_name_ordinal(bool value) {
    track_name_ordinal_ = value;
    return *this;
  }
  OrdinalsCreationInfo& track_size_ordinal(bool value) {
    track_size_ordinal_ = value;
    return *this;
  }
  OrdinalsCreationInfo& track_modified_ordinal(bool value) {
    track_modified_ordinal_ = value;
    return *this;
  }
  OrdinalsCreationInfo& track_created_ordinal(bool value) {
    track_created_ordinal_ = value;
    return *this;
  }
  OrdinalsCreationInfo& track_accessed_ordinal(bool value) {
    track_accessed_ordinal_ = value;
    return *this;
  }
  bool track_name_ordinal() const {
    return track_name_ordinal_;
  }
  bool track_size_ordinal() const {
    return track_size_ordinal_;
  }
  bool track_modified_ordinal() const {
    return track_modified_ordinal_;
  }
  bool track_created_ordinal() const {
    return track_created_ordinal_;
  }
  bool track_accessed_ordinal() const {
    return track_accessed_ordinal_;
  }
  Database const& db() const {
    return *db_;
  }

 private:
  Database const* db_;
  bool track_name_ordinal_ = false;
  bool track_modified_ordinal_ = false;
  bool track_size_ordinal_ = false;
  bool track_created_ordinal_ = false;
  bool track_accessed_ordinal_ = false;
};

// The database's ordinals. They're told about changes to the records before
// any other observer.
class Ordinals final : public detail::RecordObserver {
 public:
  explicit Ordinals(OrdinalsCreationInfo const& info);
  Ordinals(Ordinals const&) = delete;
  Ordinals(Ordinals&& other) = default;
  Ordinals& operator=(Ordinals&& other) = default;
  Ordinals& operator=(Ordinals const&) = delete;
  void set_database(Database const& db);
  Database const& db() const {
    return *db_;
  }

  void on_added(Record rec) override;
  void on_bulk_added(detail::AddedRecords const& added, detail::Executor& executor) override;
  void on_removing(Record rec) override;
  void on_changing(Record rec, detail::RecordChange change) override;
  void on_changed(Record rec, detail::RecordChange change) override;
  void on_values_changed(detail::RecordChange change) override;
  void on_remapped(Remap const& remap) override;
  // The ordinals are replaced along with the records they order, so they're
  // never told about a reset.
  void on_reset() override;
  // The ordinals untrack themselves, so they don't need telling.
  void on_ordinal_untracking(RecordAttribute which) override;
  // The database untracks or regenerates the ordinals that need the column.
  void on_column_removing(RecordAttribute which) override;

  // Untracking releases the ordinal's records and stops maintaining it.
  // The path ordinal is always tracked, so there's no untrack_path.
  void untrack_all();
  void untrack_name();
  void untrack_size();
  void untrack_created();
  void untrack_accessed();
  void untrack_modified();
  void shrink_to_fit();

  void track_all(detail::Executor& executor);
  void track_name(detail::Executor& executor);
  void track_path(detail::Executor& executor);
  void track_size(detail::Executor& executor);
  void track_created(detail::Executor& executor);
  void track_accessed(detail::Executor& executor);
  void track_modified(detail::Executor& executor);

  NameOrdinal const& name() const;
  SizeOrdinal const& size() const;
  CreatedOrdinal const& created() const;
  AccessedOrdinal const& accessed() const;
  ModifiedOrdinal const& modified() const;
  PathOrdinal const& path() const;
  NameOrdinal& name();
  SizeOrdinal& size();
  CreatedOrdinal& created();
  AccessedOrdinal& accessed();
  ModifiedOrdinal& modified();
  PathOrdinal& path();
  void verify_integrity() const;

 private:
  friend class boost::serialization::access;
  // Defined in Database.cpp, which is the only place it's used.
  template <typename Ar>
  void serialize(Ar& ar, unsigned version);

  template <typename Fn>
  void for_each_active(Fn&& fn);
  // Calls fn with the ordinal, other than the path ordinal, that a change
  // reorders, if it's active.
  template <typename Fn>
  void with_reordered(detail::RecordChange change, Fn&& fn);

  Database const* db_;
  NameOrdinal name_;
  SizeOrdinal size_;
  CreatedOrdinal created_;
  AccessedOrdinal accessed_;
  ModifiedOrdinal modified_;
  PathOrdinal path_;

  // Where the record being changed was, found by on_changing for
  // on_changed: in the ordinal with_reordered gives, and, for changes to its
  // path, the range in the path ordinal of it and everything below it.
  Ordinal::ContainerType::iterator pending_location_;
  Ordinal::SliceType pending_path_range_;
};

} // namespace fsdb

#endif // FSDB_ORDINALS_HPP
