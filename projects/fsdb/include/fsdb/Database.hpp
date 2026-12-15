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
#ifndef FSDB_DATABASE_HPP
#define FSDB_DATABASE_HPP
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include <boost/core/noncopyable.hpp>
#include <boost/mpl/int.hpp>
#include <boost/mpl/integral_c_tag.hpp>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <iterator>
#include <memory>
#include <optional>
#include <type_traits>
#include <vector>

#include "fsdb/BulkRecordAdder.hpp"
#include "fsdb/Columns.hpp"
#include "fsdb/Ordinal.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/RecordAttribute.hpp"
#include "fsdb/View.hpp"
#include "fsdb/detail/Executor.hpp"
#include "fsdb/detail/Table.hpp"

namespace boost {
namespace archive {
class binary_iarchive;
class binary_oarchive;
} // namespace archive
namespace serialization {
class access;
} // namespace serialization
} // namespace boost

namespace fsdb {

class Database;
class Ordinals;
class Ordinal;
class Path;
class PathView;

// fsdb keeps every file and directory below the paths it's given in memory,
// laid out so that millions of records can be searched and sorted quickly.
//
// A Database holds two tables, one of files and one of directories. Each
// record is a row: its name, as an id in a pool that keeps each distinct name
// once, and its parent directory. Sizes and dates are optional columns,
// chosen when the database is made (see DatabaseCreationInfo and Columns), so
// that it only spends memory on what it's asked to keep. Records are reached
// through handles: File, Directory and Record (see Record.hpp).
//
// The tables keep records in no particular order. An Ordinal keeps every
// record sorted by one attribute, updated as records change. The path ordinal
// is always kept, and the others are optional. A View is the records that
// match a filter, sorted by an attribute. The database keeps its views up to
// date as it changes, and records what moved in each.
//
// Records are added one at a time, or many at once through a BulkRecordAdder,
// which RecordCollector uses to scan a directory tree.
//
// A Database can't be used by several threads at once. SynchronisedDatabase
// shares one between threads through locks. Saving and loading are in the
// separate fsdb::serialisation library, with Boost.Serialization.

// What a Database stores besides names and parents, and which ordinals it
// keeps, chosen when it's made. Tracking an ordinal includes the columns it
// needs. Columns can be removed from a database later, but not added.
class DatabaseCreationInfo {
 public:
  DatabaseCreationInfo() = default;

  DatabaseCreationInfo& track_name_ordinal(bool track) {
    track_name_ordinal_ = track;
    return *this;
  }

  DatabaseCreationInfo& track_size_ordinal(bool track) {
    track_size_ordinal_ = track;
    if(track_size_ordinal_) {
      file_columns_.set(Columns::Size, true);
      directory_columns_.set(Columns::Size, true);
    }
    return *this;
  }

  DatabaseCreationInfo& track_created_ordinal(bool track) {
    track_created_ordinal_ = track;
    if(track_created_ordinal_) {
      file_columns_.set(Columns::CreatedDate, true);
      directory_columns_.set(Columns::CreatedDate, true);
    }
    return *this;
  }

  DatabaseCreationInfo& track_accessed_ordinal(bool track) {
    track_accessed_ordinal_ = track;
    if(track_accessed_ordinal_) {
      file_columns_.set(Columns::AccessedDate, true);
      directory_columns_.set(Columns::AccessedDate, true);
    }
    return *this;
  }

  DatabaseCreationInfo& track_modified_ordinal(bool track) {
    track_modified_ordinal_ = track;
    if(track_modified_ordinal_) {
      file_columns_.set(Columns::ModifiedDate, true);
      directory_columns_.set(Columns::ModifiedDate, true);
    }
    return *this;
  }

  // Exactly these columns for each table, which untracks the ordinals that
  // need a column left out: a date's needs it in both tables, and the size
  // ordinal needs file sizes.
  DatabaseCreationInfo& file_columns(Columns columns) {
    file_columns_ = columns;
    drop_ordinals_without_columns();
    return *this;
  }
  DatabaseCreationInfo& directory_columns(Columns columns) {
    directory_columns_ = columns;
    drop_ordinals_without_columns();
    return *this;
  }

  DatabaseCreationInfo& include_file_size(bool want) {
    file_columns_.set(Columns::Size, want);
    if(!want) {
      BOOST_ASSERT_MSG(
          !track_size_ordinal_,
          "Size cache required for size ordinal.");
      track_size_ordinal_ = false;
    }
    return *this;
  }
  DatabaseCreationInfo& include_file_created(bool want) {
    file_columns_.set(Columns::CreatedDate, want);
    if(!want) {
      BOOST_ASSERT_MSG(
          !track_created_ordinal_,
          "Created cache required for created ordinal.");
      track_created_ordinal_ = false;
    }
    return *this;
  }
  DatabaseCreationInfo& include_file_accessed(bool want) {
    file_columns_.set(Columns::AccessedDate, want);
    if(!want) {
      BOOST_ASSERT_MSG(
          !track_accessed_ordinal_,
          "Accessed cache required for accessed ordinal.");
      track_accessed_ordinal_ = false;
    }
    return *this;
  }
  DatabaseCreationInfo& include_file_modified(bool want) {
    file_columns_.set(Columns::ModifiedDate, want);
    if(!want) {
      BOOST_ASSERT_MSG(
          !track_modified_ordinal_,
          "Modified cache required for modified ordinal.");
      track_modified_ordinal_ = false;
    }
    return *this;
  }
  // The size ordinal only needs file sizes: without directory sizes,
  // directories sort before every file. So unlike the other columns, this can
  // be left out after tracking the size ordinal, which includes it.
  DatabaseCreationInfo& include_directory_size(bool want) {
    directory_columns_.set(Columns::Size, want);
    return *this;
  }
  DatabaseCreationInfo& include_directory_created(bool want) {
    directory_columns_.set(Columns::CreatedDate, want);
    if(!want) {
      BOOST_ASSERT_MSG(
          !track_created_ordinal_,
          "Created cache required for created ordinal.");
      track_created_ordinal_ = false;
    }
    return *this;
  }
  DatabaseCreationInfo& include_directory_accessed(bool want) {
    directory_columns_.set(Columns::AccessedDate, want);
    if(!want) {
      BOOST_ASSERT_MSG(
          !track_accessed_ordinal_,
          "Accessed cache required for accessed ordinal.");
      track_accessed_ordinal_ = false;
    }
    return *this;
  }
  DatabaseCreationInfo& include_directory_modified(bool want) {
    directory_columns_.set(Columns::ModifiedDate, want);
    if(!want) {
      BOOST_ASSERT_MSG(
          !track_modified_ordinal_,
          "Modified cache required for modified ordinal.");
      track_modified_ordinal_ = false;
    }
    return *this;
  }

  Columns file_columns() const {
    return file_columns_;
  }
  Columns directory_columns() const {
    return directory_columns_;
  }

  bool track_name_ordinal() const {
    return track_name_ordinal_;
  }
  bool track_size_ordinal() const {
    return track_size_ordinal_;
  }
  bool track_created_ordinal() const {
    return track_created_ordinal_;
  }
  bool track_accessed_ordinal() const {
    return track_accessed_ordinal_;
  }
  bool track_modified_ordinal() const {
    return track_modified_ordinal_;
  }

 private:
  void drop_ordinals_without_columns() {
    Columns const both = file_columns_ & directory_columns_;
    track_size_ordinal_ = track_size_ordinal_ && file_columns_.has_size();
    track_created_ordinal_ = track_created_ordinal_ && both.has_created();
    track_accessed_ordinal_ = track_accessed_ordinal_ && both.has_accessed();
    track_modified_ordinal_ = track_modified_ordinal_ && both.has_modified();
  }

  friend class boost::serialization::access;
  template <typename Ar>
  void serialize(Ar& ar, unsigned /* version */) {
    ar & track_name_ordinal_;
    ar & track_size_ordinal_;
    ar & track_created_ordinal_;
    ar & track_accessed_ordinal_;
    ar & track_modified_ordinal_;
    ar & file_columns_;
    ar & directory_columns_;
  }

  bool track_name_ordinal_ = false;
  bool track_size_ordinal_ = false;
  bool track_created_ordinal_ = false;
  bool track_accessed_ordinal_ = false;
  bool track_modified_ordinal_ = false;
  Columns file_columns_;
  Columns directory_columns_;
};

// Translates ids from before a call to Database::compact to after it.
class Remap {
 public:
  File operator()(File file) const;
  Directory operator()(Directory directory) const;
  Record operator()(Record rec) const;

 private:
  friend class Database;
  std::vector<std::uint32_t> files_;
  std::vector<std::uint32_t> directories_;
};

namespace detail {
template <typename Handle>
class SlotRange;
class RecordRange;
class RecordObserver;
class AddedRecords;
enum class RecordChange;
} // namespace detail

// Every file and directory added to it, as described at the top of this
// file.
class Database : boost::noncopyable {
 public:
  Database()
      : Database(DatabaseCreationInfo()) {
  }
  explicit Database(DatabaseCreationInfo const& info);
  ~Database();
  Database(Database&& other) noexcept;
  Database& operator=(Database&& other) noexcept;

  BulkRecordAdder begin_bulk_add();

  // Return null if the table is full.
  File add_file(Directory parent, RecordProperties const& props);
  Directory add_directory(Directory parent, RecordProperties const& props);

  void remove(File file);
  // Only removes empty directories.
  void remove(Directory directory);
  // Removes a directory along with everything below it.
  void remove_tree(Directory directory);
  // Returns false, leaving the name as it was, if there's no room for the new
  // name. new_name may be a view of a record's name, even this record's.
  bool rename(File file, StringView new_name);
  bool rename(Directory directory, StringView new_name);
  void move(File file, Directory new_parent);
  void move(Directory directory, Directory new_parent);

  void set_size(File file, std::uint64_t size);
  void set_created(File file, std::time_t time);
  void set_modified(File file, std::time_t time);
  void set_accessed(File file, std::time_t time);
  void set_size(Directory directory, std::uint64_t size);
  void set_created(Directory directory, std::time_t time);
  void set_modified(Directory directory, std::time_t time);
  void set_accessed(Directory directory, std::time_t time);

  Directory root() const;
  // Null if there's no record at the path.
  File find_file(PathView path) const;
  Directory find_directory(PathView path) const;
  Record find_record(PathView path) const;

  bool contains(File file) const;
  bool contains(Directory directory) const;
  bool contains(Record rec) const;

  // The root isn't counted, and isn't in any of the ranges.
  std::size_t file_count() const;
  std::size_t directory_count() const;
  std::size_t record_count() const;
  // The number of distinct names. Records share names, so this is usually
  // far fewer than the records.
  std::size_t name_count() const;

  // Every file, every directory, or both, in no particular order.
  detail::SlotRange<File> files() const;
  detail::SlotRange<Directory> directories() const;
  detail::RecordRange records() const;

  // Removing records leaves their slots free for reuse, and removing or
  // renaming the last record with a name leaves the name's characters
  // behind. Compacting moves the records down over the free slots, which
  // changes their ids, and moves the names down over the dead ones, which
  // invalidates views of names. So it only happens when this is called. Use
  // the Remap to translate any ids kept from before.
  Remap compact();
  // Whether enough slots are free, or names dead, for compacting to be worth
  // it.
  bool should_compact() const;

  // The ordinal for an attribute, which is empty if the database doesn't track
  // it. Throws std::invalid_argument for an attribute that has no ordinal. It's
  // valid until the database changes.
  Ordinal const& ordinal(RecordAttribute which) const;

  // These sort on the calling thread, or split the sorting into tasks for an
  // executor, which is anything with submit(std::function<void()>). The
  // calling thread takes part.
  void generate_ordinal(RecordAttribute which);
  template <typename Executor>
  void generate_ordinal(RecordAttribute which, Executor& executor) {
    detail::ExecutorAdapter<Executor> adapter(executor);
    generate_ordinal_with(which, adapter);
  }
  void generate_all_ordinals();
  template <typename Executor>
  void generate_all_ordinals(Executor& executor) {
    detail::ExecutorAdapter<Executor> adapter(executor);
    generate_all_ordinals_with(adapter);
  }
  // Throws std::invalid_argument for an attribute that has no ordinal to
  // clear, which includes the path ordinal because it's always tracked.
  void untrack_ordinal(RecordAttribute which);
  void untrack_all_ordinals();

  // The optional columns each table stores. Names and parents are always
  // stored.
  Columns file_columns() const;
  Columns directory_columns() const;

  // Remove columns, freeing their memory, along with the ordinals that need
  // them. Views sorted by their attributes are emptied, as if the database
  // were replaced, so anything holding one has to make it again, sorted by
  // something the database can still compare (sizes can be compared with
  // file sizes alone). Columns the database doesn't have are left out. A
  // column can't be added back: that takes a new database.
  //
  // The dates are compared for files and directories alike, so removing
  // either table's date column removes the date's ordinal. The size ordinal
  // goes with either size column, as without directory sizes the order is
  // different.
  void remove_file_columns(Columns columns);
  void remove_directory_columns(Columns columns);

  // Views are made in two steps, so that the work of building one only has
  // to stop the database changing, not stop it being read:
  //
  //   prepare_view reads the database to find and sort the view's records.
  //   make_view registers them as a view, which the database keeps up to date
  //     from then on. It's a change to the database.
  //
  // Nothing may change the database between the two, or the view would miss
  // the change and never catch up. A lock that lets readers in but keeps
  // writers out until it's upgraded ensures that.
  //
  // A view of the records that match filter, or of every record, in the order
  // of an attribute. Throws std::invalid_argument for an attribute that has no
  // ordinal.
  PreparedView prepare_view(
      RecordAttribute sort,
      std::optional<ViewFilter> filter = {}) const;
  // As above, splitting the sorting into tasks for an executor.
  template <typename Executor>
  PreparedView prepare_view(
      RecordAttribute sort,
      std::optional<ViewFilter> filter,
      Executor& executor) const {
    detail::ExecutorAdapter<Executor> adapter(executor);
    return prepare_view_with(sort, std::move(filter), adapter);
  }
  // A view of the records of from that match filter, which is cheaper than
  // searching the whole database. Throws std::invalid_argument unless filter
  // narrows from's filter (see ViewFilter::narrows).
  PreparedView prepare_refined_view(View const& from, ViewFilter filter) const;
  // Throws std::logic_error if the view was prepared from a different
  // database.
  View make_view(PreparedView&& prepared);
  // Prepares and makes a view in one, for when nothing else uses the
  // database at the same time.
  View make_view(RecordAttribute sort, std::optional<ViewFilter> filter = {});

 private:
  // Boost.Serialization calls these for `ar << db` and `ar >> db` on binary
  // archives. They're compiled into fsdb so that the ordinals' serialization
  // stays private. The class version is declared after this class so that
  // every caller agrees on it.
  friend class boost::serialization::access;
  void serialize(boost::archive::binary_oarchive& ar, unsigned version);
  void serialize(boost::archive::binary_iarchive& ar, unsigned version);

  // Named differently from the public templates, which would otherwise be a
  // better match for an ExecutorAdapter and call themselves.
  void generate_all_ordinals_with(detail::Executor& executor);
  void generate_ordinal_with(RecordAttribute which, detail::Executor& executor);
  // See remove_file_columns.
  void remove_columns(detail::Table& table, Columns columns);
  PreparedView prepare_view_with(
      RecordAttribute sort,
      std::optional<ViewFilter> filter,
      detail::Executor& executor) const;

  // Tell the ordinals, then the observers, about a change to the records.
  void notify_added(Record rec);
  void notify_bulk_added(detail::AddedRecords const& added, detail::Executor& executor);
  void notify_removing(Record rec);
  void notify_remapped(Remap const& remap);
  void notify_values_changed(detail::RecordChange change);
  // Only the observers: the ordinals are replaced with the records.
  void notify_reset();
  void notify_ordinal_untracking(RecordAttribute which);
  // Tells them about a change to a single record around calling change.
  template <typename Fn>
  void change_record(Record rec, detail::RecordChange change, Fn&& fn);

  // The handles read their own rows. A Record has to find which table its
  // row is in.
  friend class File;
  friend class Directory;
  friend class Record;
  template <typename Handle, typename T>
  friend class HandleMap;
  template <typename T>
  friend class NameMap;
  friend class BulkRecordAdder;
  // The rest of fsdb's way in. It's only defined inside the library.
  friend struct detail::Access;

  // Slot 0 is the null id in both tables, and slot 1 of the directory table
  // is the root.
  static constexpr std::uint32_t kRootSlot = 1;
  static constexpr std::uint32_t kFirstFileSlot = 1;
  static constexpr std::uint32_t kFirstDirectorySlot = 2;

  detail::Table const& table(Record rec) const {
    return rec.is_directory() ? directories_ : files_;
  }

  // A Record's raw id indexes the file table's rows and columns for either
  // kind of record, since the directory table's follow them at the distance
  // of the directory bit.
  static_assert(detail::TableMemory::kSlots == Record::kDirectoryBit);

  detail::Row const& row(Record rec) const {
    return files_.rows()[rec.raw_];
  }

  detail::NameId name_id(File file) const {
    return files_.row(file.slot_).name;
  }
  detail::NameId name_id(Directory directory) const {
    return directories_.row(directory.slot_).name;
  }
  detail::NameId name_id(Record rec) const {
    return row(rec).name;
  }

  // The tables keep their names in names_ and their rows and columns in
  // memory_, so those are declared, and constructed, first, and destroyed
  // last. The pool is held by pointer so that it stays where the tables
  // expect it when the database moves.
  std::unique_ptr<detail::NamePool> names_;
  // names_->base(), kept here so that reading a record's name doesn't go
  // through the pool first.
  char const* name_base_ = nullptr;
  detail::TableMemory memory_;
  detail::Table files_;
  detail::Table directories_;
  std::unique_ptr<Ordinals> ordinals_;
  // Told about changes after the ordinals. They belong to this database
  // object rather than to its records, so they aren't moved or serialised
  // with them. Not owned.
  std::vector<detail::RecordObserver*> observers_;
};

// Sets each directory's size to the total size of the files below it. Records
// added by a BulkRecordAdder that hasn't resolved yet are counted, and are put
// in order when it resolves.
void compute_directory_sizes(Database& db);

namespace detail {

// The live slots of a table as handles.
template <typename Handle>
class SlotRange {
 public:
  // Walks the parents column, which is where free slots are marked, so that
  // stepping over them doesn't go back to the table each time.
  class iterator {
   public:
    using iterator_concept = std::forward_iterator_tag;
    using iterator_category = std::forward_iterator_tag;
    using value_type = Handle;
    using reference = Handle;
    using difference_type = std::ptrdiff_t;

    iterator() = default;

    Handle operator*() const {
      auto const slot = static_cast<std::uint32_t>(at_ - base_);
      if constexpr(std::is_same_v<Handle, File>) {
        return File(slot);
      }
      else {
        return Directory(slot);
      }
    }

    iterator& operator++() {
      ++at_;
      skip_free();
      return *this;
    }

    iterator operator++(int) {
      iterator result = *this;
      ++*this;
      return result;
    }

    friend bool operator==(iterator const& a, iterator const& b) {
      return a.at_ == b.at_;
    }

   private:
    friend class SlotRange;
    iterator(Directory const* base, Directory const* at, Directory const* end, bool dense)
        : base_(base)
        , at_(at)
        , end_(end)
        , dense_(dense) {
      skip_free();
    }

    // A table with no free slots doesn't need its parents read to step over
    // them.
    void skip_free() {
      if(dense_) {
        return;
      }
      while(at_ != end_ && !*at_) {
        ++at_;
      }
    }

    Directory const* base_ = nullptr;
    Directory const* at_ = nullptr;
    Directory const* end_ = nullptr;
    bool dense_ = true;
  };

  explicit SlotRange(Table const& table)
      : table_(&table) {
  }

  iterator begin() const {
    Directory const* base = table_->parents();
    return {
        base,
        base + table_->first_slot(),
        base + table_->end_slot(),
        table_->free_count() == 0};
  }

  iterator end() const {
    Directory const* base = table_->parents();
    Directory const* end = base + table_->end_slot();
    return {base, end, end, true};
  }

  std::size_t size() const {
    return table_->size();
  }

  bool empty() const {
    return size() == 0;
  }

 private:
  Table const* table_;
};

// Every file and then every directory, as records.
class RecordRange {
 public:
  class iterator {
   public:
    using iterator_concept = std::forward_iterator_tag;
    using iterator_category = std::forward_iterator_tag;
    using value_type = Record;
    using reference = Record;
    using difference_type = std::ptrdiff_t;

    iterator() = default;

    Record operator*() const {
      auto const slot = static_cast<std::uint32_t>(at_ - base_);
      if(at_ < files_end_ && at_ >= files_base_) {
        return File(slot);
      }
      return Directory(slot);
    }

    iterator& operator++() {
      ++at_;
      skip_free();
      return *this;
    }

    iterator operator++(int) {
      iterator result = *this;
      ++*this;
      return result;
    }

    friend bool operator==(iterator const& a, iterator const& b) {
      return a.at_ == b.at_;
    }

   private:
    friend class RecordRange;
    iterator(Table const& files, Table const& directories, bool at_end)
        : files_base_(files.parents())
        , files_end_(files_base_ + files.end_slot())
        , directories_base_(directories.parents())
        , directories_begin_(directories_base_ + directories.first_slot())
        , directories_end_(directories_base_ + directories.end_slot())
        , files_dense_(files.free_count() == 0)
        , directories_dense_(directories.free_count() == 0) {
      if(at_end) {
        base_ = directories_base_;
        at_ = directories_end_;
        end_ = directories_end_;
      }
      else {
        base_ = files_base_;
        at_ = files_base_ + files.first_slot();
        end_ = files_end_;
        dense_ = files_dense_;
        skip_free();
      }
    }

    // Moves to the next live slot, going on to the directories after the
    // files. A table with no free slots doesn't need its parents read.
    void skip_free() {
      for(;;) {
        if(!dense_) {
          while(at_ != end_ && !*at_) {
            ++at_;
          }
        }
        if(at_ != files_end_ || end_ != files_end_) {
          return;
        }
        base_ = directories_base_;
        at_ = directories_begin_;
        end_ = directories_end_;
        dense_ = directories_dense_;
      }
    }

    Directory const* at_ = nullptr;
    Directory const* end_ = nullptr;
    Directory const* base_ = nullptr;
    Directory const* files_base_ = nullptr;
    Directory const* files_end_ = nullptr;
    Directory const* directories_base_ = nullptr;
    Directory const* directories_begin_ = nullptr;
    Directory const* directories_end_ = nullptr;
    bool files_dense_ = true;
    bool directories_dense_ = true;
    bool dense_ = true;
  };

  RecordRange(Table const& files, Table const& directories)
      : files_(&files)
      , directories_(&directories) {
  }

  iterator begin() const {
    return {*files_, *directories_, false};
  }

  iterator end() const {
    return {*files_, *directories_, true};
  }

  std::size_t size() const {
    return files_->size() + directories_->size();
  }

  bool empty() const {
    return size() == 0;
  }

 private:
  Table const* files_;
  Table const* directories_;
};

} // namespace detail

// Inline because loops over records call these. Measured with bench-fsdb,
// fsdb_find_paths is about 10% faster than with them out of line.
inline Directory Database::root() const {
  return Directory(kRootSlot);
}

inline Columns Database::file_columns() const {
  return files_.columns();
}

inline Columns Database::directory_columns() const {
  return directories_.columns();
}

inline bool Database::contains(File file) const {
  return files_.live(file.slot_);
}

inline bool Database::contains(Directory directory) const {
  return directory.slot_ == kRootSlot || directories_.live(directory.slot_);
}

inline bool Database::contains(Record rec) const {
  if(rec.is_directory()) {
    return contains(rec.as_directory());
  }
  return contains(rec.as_file());
}

inline std::size_t Database::file_count() const {
  return files_.size();
}

inline std::size_t Database::directory_count() const {
  return directories_.size();
}

inline std::size_t Database::record_count() const {
  return files_.size() + directories_.size();
}

inline std::size_t Database::name_count() const {
  return names_->size();
}

inline detail::SlotRange<File> Database::files() const {
  return detail::SlotRange<File>(files_);
}

inline detail::SlotRange<Directory> Database::directories() const {
  return detail::SlotRange<Directory>(directories_);
}

inline detail::RecordRange Database::records() const {
  return {files_, directories_};
}

// File and Directory index their own table. Only Record has to work out which
// table it's in.

inline StringView File::name(Database const& db) const {
  BOOST_ASSERT(exists(db));
  return db.files_.name(slot_);
}

inline Directory File::parent(Database const& db) const {
  BOOST_ASSERT(exists(db));
  return db.files_.parent(slot_);
}

inline std::uint64_t File::size(Database const& db) const {
  BOOST_ASSERT(exists(db) && db.file_columns().has_size());
  return db.files_.size(slot_);
}

inline std::time_t File::created(Database const& db) const {
  BOOST_ASSERT(exists(db) && db.file_columns().has_created());
  return db.files_.created(slot_);
}

inline std::time_t File::modified(Database const& db) const {
  BOOST_ASSERT(exists(db) && db.file_columns().has_modified());
  return db.files_.modified(slot_);
}

inline std::time_t File::accessed(Database const& db) const {
  BOOST_ASSERT(exists(db) && db.file_columns().has_accessed());
  return db.files_.accessed(slot_);
}

inline bool File::exists(Database const& db) const {
  return db.contains(*this);
}

inline StringView Directory::name(Database const& db) const {
  BOOST_ASSERT(exists(db));
  return db.directories_.name(slot_);
}

inline Directory Directory::parent(Database const& db) const {
  BOOST_ASSERT(exists(db));
  return db.directories_.parent(slot_);
}

inline std::uint64_t Directory::size(Database const& db) const {
  BOOST_ASSERT(exists(db) && db.directory_columns().has_size());
  return db.directories_.size(slot_);
}

inline std::time_t Directory::created(Database const& db) const {
  BOOST_ASSERT(exists(db) && db.directory_columns().has_created());
  return db.directories_.created(slot_);
}

inline std::time_t Directory::modified(Database const& db) const {
  BOOST_ASSERT(exists(db) && db.directory_columns().has_modified());
  return db.directories_.modified(slot_);
}

inline std::time_t Directory::accessed(Database const& db) const {
  BOOST_ASSERT(exists(db) && db.directory_columns().has_accessed());
  return db.directories_.accessed(slot_);
}

inline bool Directory::exists(Database const& db) const {
  return db.contains(*this);
}

inline StringView Record::name(Database const& db) const {
  BOOST_ASSERT(exists(db));
  return detail::NamePool::name_at(db.name_base_, db.row(*this).name);
}

inline Directory Record::parent(Database const& db) const {
  BOOST_ASSERT(exists(db));
  return db.files_.parents()[raw_];
}

inline std::uint64_t Record::size(Database const& db) const {
  BOOST_ASSERT(exists(db) && db.table(*this).has_size_column());
  return *db.files_.size_address(raw_);
}

inline std::time_t Record::created(Database const& db) const {
  BOOST_ASSERT(exists(db) && db.table(*this).has_created_column());
  return *db.files_.created_address(raw_);
}

inline std::time_t Record::modified(Database const& db) const {
  BOOST_ASSERT(exists(db) && db.table(*this).has_modified_column());
  return *db.files_.modified_address(raw_);
}

inline std::time_t Record::accessed(Database const& db) const {
  BOOST_ASSERT(exists(db) && db.table(*this).has_accessed_column());
  return *db.files_.accessed_address(raw_);
}

inline bool Record::exists(Database const& db) const {
  return db.contains(*this);
}

} // namespace fsdb

// The version Boost.Serialization stores with a Database. Version 1 has
// stable ids, with free slots in the tables. Version 2 keeps each distinct
// name once.
//
// This is what BOOST_CLASS_VERSION(fsdb::Database, 2) expands to, written out
// so that it stays with the class without including
// <boost/serialization/version.hpp>, which is part of Boost.Serialization.
// The serialization is in a separate library, fsdb::serialisation, so that
// this one doesn't need it. Boost.Serialization has no other way to give a
// class its version than specialising boost::serialization::version, or
// deriving the class from boost::serialization::traits, which also sets other
// traits.
namespace boost::serialization {
template <class T>
struct version;

template <>
struct version<fsdb::Database> {
  using type = mpl::int_<2>;
  using tag = mpl::integral_c_tag;
  static constexpr int value = type::value;
  static_assert(value < 256, "Boost.Serialization stores versions in a byte");
};
} // namespace boost::serialization

#endif // FSDB_DATABASE_HPP
