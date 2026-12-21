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
#include "fsdb/Database.hpp"

#include <algorithm>
#include <boost/throw_exception.hpp>
#include <memory>
#include <ranges>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "Access.hpp"
#include "Ordinals.hpp"
#include "PathString.hpp"
#include "RecordObserver.hpp"
#include "ZeroInitAllocator.hpp"
#include "fsdb/Algorithm.hpp"
#include "fsdb/BulkRecordAdder.hpp"
#include "fsdb/Exception.hpp"
#include "fsdb/Path.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/detail/Executor.hpp"

namespace fsdb {

using detail::Access;

namespace {
// Compacting is worth it once at least this many slots are free, and they're
// at least kCompactFraction of the table.
constexpr std::size_t kCompactMinFree = 65536;
constexpr std::size_t kCompactFraction = 5;

bool worth_compacting(detail::Table const& table) {
  return table.free_count() >= kCompactMinFree &&
         table.free_count() * kCompactFraction >= table.end_slot();
}

// Likewise for dead names' characters, from at least 4MiB.
constexpr std::size_t kCompactMinDeadChars = std::size_t{4} << 20;

bool worth_compacting(detail::NamePool const& names) {
  return names.dead_bytes() >= kCompactMinDeadChars &&
         names.dead_bytes() * kCompactFraction >= names.byte_count();
}

#if !defined(NDEBUG) || defined(BOOST_ENABLE_ASSERT_HANDLER)
bool has_child(
    Database const& db,
    PathOrdinal const& path_ordinal,
    Directory parent,
    StringView name) {
  std::vector<StringView> components;
  for(Directory dir = parent; dir != Directory() && dir != db.root();
      dir = dir.parent(db)) {
    components.push_back(dir.name(db));
  }
  std::ranges::reverse(components);
  components.push_back(name);
  return path_ordinal.find_path(components) != path_ordinal.end();
}
#endif
} // namespace

File Remap::operator()(File file) const {
  std::uint32_t const slot = Access::slot(file);
  return slot < files_.size() ? Access::file(files_[slot]) : File();
}

Directory Remap::operator()(Directory directory) const {
  std::uint32_t const slot = Access::slot(directory);
  return slot < directories_.size() ? Access::directory(directories_[slot])
                                    : Directory();
}

Record Remap::operator()(Record rec) const {
  if(rec.is_directory()) {
    return (*this)(rec.as_directory());
  }
  return (*this)(rec.as_file());
}

Database::Database(DatabaseCreationInfo const& info)
    : names_(std::make_unique<detail::NamePool>())
    , name_base_(names_->base())
    , files_(memory_.files(), *names_, info.file_columns(), Access::kFirstFileSlot)
    , directories_(
          memory_.directories(),
          *names_,
          info.directory_columns(),
          Access::kFirstDirectorySlot,
          detail::Table::Sizes::Computed) {
  ordinals_ = std::make_unique<Ordinals>(
      OrdinalsCreationInfo(*this)
          .track_name_ordinal(info.track_name_ordinal())
          .track_size_ordinal(info.track_size_ordinal())
          .track_created_ordinal(info.track_created_ordinal())
          .track_accessed_ordinal(info.track_accessed_ordinal())
          .track_modified_ordinal(info.track_modified_ordinal()));
}

Database::~Database() {
  BOOST_ASSERT_MSG(
      observers_.empty(),
      "Observers must be removed before the database is destroyed");
}

Database::Database(Database&& other) noexcept
    : names_(std::move(other.names_))
    , name_base_(other.name_base_)
    , memory_(std::move(other.memory_))
    , files_(std::move(other.files_))
    , directories_(std::move(other.directories_))
    , ordinals_(std::move(other.ordinals_)) {
  ordinals_->set_database(*this);
  other.notify_reset();
}

Database& Database::operator=(Database&& other) noexcept {
  files_ = std::move(other.files_);
  directories_ = std::move(other.directories_);
  // Only once the tables are done with the memory and names they had.
  memory_ = std::move(other.memory_);
  names_ = std::move(other.names_);
  name_base_ = other.name_base_;
  ordinals_ = std::move(other.ordinals_);
  ordinals_->set_database(*this);
  notify_reset();
  other.notify_reset();
  return *this;
}

BulkRecordAdder Database::begin_bulk_add() {
  return BulkRecordAdder(*this);
}

void Database::notify_added(Record rec) {
  ordinals_->on_added(rec);
  ordinals_->verify_integrity();
  for(detail::RecordObserver* observer : observers_) {
    observer->on_added(rec);
  }
}

void Database::notify_bulk_added(
    detail::AddedRecords const& added,
    detail::Executor& executor) {
  ordinals_->on_bulk_added(added, executor);
  for(detail::RecordObserver* observer : observers_) {
    observer->on_bulk_added(added, executor);
  }
}

void Database::notify_removing(Record rec) {
  ordinals_->on_removing(rec);
  for(detail::RecordObserver* observer : observers_) {
    observer->on_removing(rec);
  }
}

void Database::notify_remapped(Remap const& remap) {
  ordinals_->on_remapped(remap);
  for(detail::RecordObserver* observer : observers_) {
    observer->on_remapped(remap);
  }
}

void Database::notify_values_changed(detail::RecordChange change) {
  ordinals_->on_values_changed(change);
  for(detail::RecordObserver* observer : observers_) {
    observer->on_values_changed(change);
  }
}

void Database::notify_ordinal_untracking(RecordAttribute which) {
  for(detail::RecordObserver* observer : observers_) {
    observer->on_ordinal_untracking(which);
  }
}

void Database::notify_reset() {
  for(detail::RecordObserver* observer : observers_) {
    observer->on_reset();
  }
}

template <typename Fn>
void Database::change_record(Record rec, detail::RecordChange change, Fn&& fn) {
  ordinals_->on_changing(rec, change);
  for(detail::RecordObserver* observer : observers_) {
    observer->on_changing(rec, change);
  }
  fn();
  ordinals_->on_changed(rec, change);
  for(detail::RecordObserver* observer : observers_) {
    observer->on_changed(rec, change);
  }
}

File Database::add_file(Directory parent, RecordProperties const& props) {
  BOOST_ASSERT(contains(parent));
  BOOST_ASSERT_MSG(
      !has_child(*this, ordinals_->path(), parent, props.name()),
      "A record with this path already exists");
  File const file = Access::file(files_.insert(parent, props));
  if(file) {
    notify_added(file);
  }
  return file;
}

Directory Database::add_directory(Directory parent, RecordProperties const& props) {
  BOOST_ASSERT(contains(parent));
  BOOST_ASSERT_MSG(
      !has_child(*this, ordinals_->path(), parent, props.name()),
      "A record with this path already exists");
  Directory const directory = Access::directory(directories_.insert(parent, props));
  if(directory) {
    notify_added(directory);
  }
  return directory;
}

void Database::remove(File file) {
  BOOST_ASSERT(contains(file));
  notify_removing(file);
  files_.erase(Access::slot(file));
  ordinals_->verify_integrity();
}

void Database::remove(Directory directory) {
  BOOST_ASSERT(contains(directory) && directory != root());
  // Children would be left referring to a free slot.
  BOOST_ASSERT_MSG(
      descendants(*this, directory).empty(),
      "Only empty directories can be removed");
  notify_removing(directory);
  directories_.erase(Access::slot(directory));
  ordinals_->verify_integrity();
}

void Database::remove_tree(Directory directory) {
  // Descendants follow their parent in path order, so removing them from the
  // last removes each directory after everything below it.
  auto const range = detail::descendant_view(*this, directory);
  std::vector<Record> below(range.begin(), range.end());
  for(Record rec : std::views::reverse(below)) {
    visit(rec, [this](auto h) { remove(h); });
  }
  remove(directory);
}

bool Database::rename(File file, StringView new_name) {
  BOOST_ASSERT_MSG(
      new_name == file.name(*this) ||
          !has_child(*this, ordinals_->path(), file.parent(*this), new_name),
      "A record with this path already exists");
  bool renamed = false;
  change_record(file, detail::RecordChange::Name, [&] {
    renamed = files_.rename(Access::slot(file), new_name);
  });
  return renamed;
}

bool Database::rename(Directory directory, StringView new_name) {
  BOOST_ASSERT_MSG(
      new_name == directory.name(*this) ||
          !has_child(*this, ordinals_->path(), directory.parent(*this), new_name),
      "A record with this path already exists");
  bool renamed = false;
  change_record(directory, detail::RecordChange::Name, [&] {
    renamed = directories_.rename(Access::slot(directory), new_name);
  });
  return renamed;
}

void Database::move(File file, Directory new_parent) {
  BOOST_ASSERT(contains(new_parent));
  BOOST_ASSERT_MSG(
      new_parent == file.parent(*this) ||
          !has_child(*this, ordinals_->path(), new_parent, file.name(*this)),
      "A record with this path already exists");
  change_record(file, detail::RecordChange::Parent, [&] {
    files_.set_parent(Access::slot(file), new_parent);
  });
}

void Database::move(Directory directory, Directory new_parent) {
  BOOST_ASSERT(contains(new_parent));
  BOOST_ASSERT_MSG(
      new_parent != directory && !is_ancestor_of(*this, directory, new_parent),
      "A directory can't be moved below itself");
  BOOST_ASSERT_MSG(
      new_parent == directory.parent(*this) ||
          !has_child(*this, ordinals_->path(), new_parent, directory.name(*this)),
      "A record with this path already exists");
  change_record(directory, detail::RecordChange::Parent, [&] {
    directories_.set_parent(Access::slot(directory), new_parent);
  });
}

void Database::set_size(File file, std::uint64_t size) {
  change_record(file, detail::RecordChange::Size, [&] {
    files_.set_size(Access::slot(file), size);
  });
}

void Database::set_created(File file, std::time_t time) {
  change_record(file, detail::RecordChange::Created, [&] {
    files_.set_created(Access::slot(file), time);
  });
}

void Database::set_modified(File file, std::time_t time) {
  change_record(file, detail::RecordChange::Modified, [&] {
    files_.set_modified(Access::slot(file), time);
  });
}

void Database::set_accessed(File file, std::time_t time) {
  change_record(file, detail::RecordChange::Accessed, [&] {
    files_.set_accessed(Access::slot(file), time);
  });
}

void Database::set_size(Directory directory, std::uint64_t size) {
  change_record(directory, detail::RecordChange::Size, [&] {
    directories_.set_size(Access::slot(directory), size);
  });
}

void Database::set_created(Directory directory, std::time_t time) {
  change_record(directory, detail::RecordChange::Created, [&] {
    directories_.set_created(Access::slot(directory), time);
  });
}

void Database::set_modified(Directory directory, std::time_t time) {
  change_record(directory, detail::RecordChange::Modified, [&] {
    directories_.set_modified(Access::slot(directory), time);
  });
}

void Database::set_accessed(Directory directory, std::time_t time) {
  change_record(directory, detail::RecordChange::Accessed, [&] {
    directories_.set_accessed(Access::slot(directory), time);
  });
}

Remap Database::compact() {
  Remap remap;
  remap.files_ = files_.compact();
  remap.directories_ = directories_.compact();
  auto const reparent = [&](detail::Table& table) {
    for(std::uint32_t slot = table.first_slot(); slot != table.end_slot(); ++slot) {
      table.set_parent(slot, remap(table.parent(slot)));
    }
  };
  reparent(files_);
  reparent(directories_);
  notify_remapped(remap);
  // Compacting the names changes their ids, so the rows are given the new
  // ones.
  std::vector<detail::NameId> const names = names_->compact();
  files_.rename_all(names);
  directories_.rename_all(names);
  files_.shrink_to_fit();
  directories_.shrink_to_fit();
  names_->shrink_to_fit();
  ordinals_->shrink_to_fit();
  ordinals_->verify_integrity();
  BOOST_ASSERT(Access::names_counted(*this));
  return remap;
}

bool Database::should_compact() const {
  return worth_compacting(files_) || worth_compacting(directories_) ||
         worth_compacting(*names_);
}

Ordinal const& Database::ordinal(RecordAttribute which) const {
  switch(which) {
    case RecordAttribute::Name:
      return ordinals_->name();
    case RecordAttribute::Path:
      return ordinals_->path();
    case RecordAttribute::Size:
      return ordinals_->size();
    case RecordAttribute::ModifiedDate:
      return ordinals_->modified();
    case RecordAttribute::CreatedDate:
      return ordinals_->created();
    case RecordAttribute::AccessedDate:
      return ordinals_->accessed();
    case RecordAttribute::None:
    case RecordAttribute::NumRecordAttributes:
      break;
  }

  BOOST_THROW_EXCEPTION(
      std::invalid_argument("No ordinal for this attribute."));
}

void Database::generate_ordinal(RecordAttribute which) {
  detail::InlineExecutor executor;
  generate_ordinal_with(which, executor);
}

void Database::generate_all_ordinals() {
  detail::InlineExecutor executor;
  generate_all_ordinals_with(executor);
}

void Database::generate_all_ordinals_with(detail::Executor& executor) {
  ordinals_->track_all(executor);
}

void Database::generate_ordinal_with(RecordAttribute which, detail::Executor& executor) {
  switch(which) {
    case RecordAttribute::Name:
      ordinals_->track_name(executor);
      return;
    case RecordAttribute::Path:
      ordinals_->track_path(executor);
      return;
    case RecordAttribute::Size:
      ordinals_->track_size(executor);
      return;
    case RecordAttribute::ModifiedDate:
      ordinals_->track_modified(executor);
      return;
    case RecordAttribute::CreatedDate:
      ordinals_->track_created(executor);
      return;
    case RecordAttribute::AccessedDate:
      ordinals_->track_accessed(executor);
      return;
    case RecordAttribute::None:
    case RecordAttribute::NumRecordAttributes:
      break;
  }

  BOOST_THROW_EXCEPTION(
      std::invalid_argument("No ordinal to generate for this attribute."));
}

void Database::untrack_all_ordinals() {
  for(RecordAttribute which :
      {RecordAttribute::Name,
       RecordAttribute::Size,
       RecordAttribute::ModifiedDate,
       RecordAttribute::CreatedDate,
       RecordAttribute::AccessedDate}) {
    notify_ordinal_untracking(which);
  }
  ordinals_->untrack_all();
}

void Database::remove_columns(detail::Table& table, Columns columns) {
  columns &= table.columns();
  for(RecordAttribute const which : columns) {
    if(ordinal(which).active()) {
      untrack_ordinal(which);
    }
    for(detail::RecordObserver* observer : observers_) {
      observer->on_column_removing(which);
    }
  }
  table.remove_columns(columns);
}

void Database::remove_file_columns(Columns columns) {
  remove_columns(files_, columns);
}

void Database::remove_directory_columns(Columns columns) {
  remove_columns(directories_, columns);
}

void Database::untrack_ordinal(RecordAttribute which) {
  if(which != RecordAttribute::Path && which != RecordAttribute::None &&
     which != RecordAttribute::NumRecordAttributes) {
    notify_ordinal_untracking(which);
  }
  switch(which) {
    case RecordAttribute::Name:
      ordinals_->untrack_name();
      return;
    case RecordAttribute::Size:
      ordinals_->untrack_size();
      return;
    case RecordAttribute::ModifiedDate:
      ordinals_->untrack_modified();
      return;
    case RecordAttribute::CreatedDate:
      ordinals_->untrack_created();
      return;
    case RecordAttribute::AccessedDate:
      ordinals_->untrack_accessed();
      return;
    case RecordAttribute::Path:
    case RecordAttribute::None:
    case RecordAttribute::NumRecordAttributes:
      break;
  }

  BOOST_THROW_EXCEPTION(
      std::invalid_argument("No ordinal to untrack for this attribute."));
}

// Finds the record at path in the path ordinal. Records are named after the
// elements of their path, so path is split the same way.
Record Database::find_record(PathView path) const {
  // Names are stored in fsdb's format, in which a Windows drive's root is
  // C:/, so a native path's root has to be converted to match.
  std::string generic;
  if(Path::preferred_separator != Path::separator &&
     path.string_view().contains(Path::preferred_separator)) {
    generic = path.generic_string();
    path = generic;
  }
  while(path.string_view().size() > path.root_path().string_view().size() &&
        PathView::is_separator(path.string_view().back())) {
    path.remove_trailing_separator();
  }

  std::vector<StringView> components;
  for(auto&& element : path) {
    components.push_back(element.string_view());
  }

  PathOrdinal const& ordinal = ordinals_->path();
  auto found = ordinal.find_path(components);
  if(found == ordinal.end()) {
    return {};
  }
  return *found;
}

Directory Database::find_directory(PathView path) const {
  return find_record(path).as_directory();
}

File Database::find_file(PathView path) const {
  return find_record(path).as_file();
}

void detail::assign_path(Database const& db, Record to, std::string& ret) {
  ret.clear();
  StringView const name = to.name(db);
  if(!name.empty()) {
    thread_local std::vector<StringView> dir_stack;
    dir_stack.clear();
    std::size_t final_length = 0;
    for_each_ancestor(db, to, [&](Directory dir) {
      dir_stack.push_back(dir.name(db));
      final_length += dir_stack.back().length();
    });

    final_length += dir_stack.size() + name.size(); // Account for separators.
    ret.reserve(final_length);

    // Dir stack will be empty if a direct child of the root.
    // Paths are built in fsdb's format, with / between names. A name that
    // ends in a separator already, such as the root directory of a POSIX
    // system, /, or a drive's, C:/, isn't followed by another. The database
    // doesn't assume there's a root like that: the tests, for example,
    // don't add one.
    for(auto const& d : std::views::reverse(dir_stack)) {
      ret.append(d.begin(), d.end());
      if(d.empty() || !PathView::is_separator(d.back())) {
        ret.push_back(fsdb::Path::separator);
      }
    }

    ret.append(name.begin(), name.end());
  }
}

namespace {
Path construct_path(Database const& db, Record to) {
  std::string ret;
  detail::assign_path(db, to, ret);
  return std::move(ret);
}
} // namespace

Path File::path(Database const& db) const {
  return construct_path(db, *this);
}

Path Directory::path(Database const& db) const {
  return construct_path(db, *this);
}

Path Record::path(Database const& db) const {
  return construct_path(db, *this);
}

void compute_directory_sizes(Database& db) {
  detail::Table& directories = Access::directories(db);
  detail::Table const& files = Access::files(db);
  std::uint32_t const root = Access::kRootSlot;
  std::uint32_t const end = directories.end_slot();
  for(std::uint32_t slot = root; slot != end; ++slot) {
    directories.set_size(slot, 0);
  }

  for(File const file : db.files()) {
    std::uint32_t const parent = Access::slot(file.parent(db));
    if(parent != root) {
      std::uint32_t const slot = Access::slot(file);
      directories.set_size(parent, directories.size(parent) + files.size(slot));
    }
  }

  auto const parent_of = [&](std::uint32_t slot) {
    return Access::slot(directories.parent(slot));
  };

  std::vector<std::pair<int, std::uint32_t>, ZeroInitAllocator<std::pair<int, std::uint32_t>>>
      dirs_by_depth;
  dirs_by_depth.resize(end);

  for(Directory const dir : db.directories()) {
    std::uint32_t const dir_slot = Access::slot(dir);
    int depth = 0;
    auto current = dir_slot;
    while(current != root) {
      ++depth;

      auto parent = parent_of(current);
      BOOST_ASSERT(parent < dirs_by_depth.size());
      auto const parent_depth = dirs_by_depth[parent];
      // Use parent depth if available.
      if(parent_depth.first != 0) {
        depth += parent_depth.first;
        break;
      }
      current = parent;
    }
    dirs_by_depth[dir_slot] = {depth, dir_slot};
  }

  // Order by deepest first so that we know we're always bubbling upwards.
  std::ranges::sort(dirs_by_depth, [](auto const& a, auto const& b) {
    return a.first > b.first;
  });

  // The free slots and the root have a depth of zero, so they're last and can
  // be popped.
  while(!dirs_by_depth.empty() && dirs_by_depth.back().first == 0) {
    dirs_by_depth.pop_back();
  }

  for(auto&& item : dirs_by_depth) {
    auto dir_slot = item.second;
    auto parent = parent_of(dir_slot);
    directories.set_size(
        parent,
        directories.size(parent) + directories.size(dir_slot));
  }

  directories.set_size(root, 0);
  // The sizes were set directly, so whatever is ordered by them has to be
  // told.
  Access::notify_values_changed(db, detail::RecordChange::Size);
}

void detail::Access::add_observer(Database& db, RecordObserver& observer) {
  BOOST_ASSERT(
      std::find(db.observers_.begin(), db.observers_.end(), &observer) ==
      db.observers_.end());
  db.observers_.push_back(&observer);
}

void detail::Access::remove_observer(Database& db, RecordObserver& observer) {
  auto it = std::ranges::find(db.observers_, &observer);
  BOOST_ASSERT(it != db.observers_.end());
  db.observers_.erase(it);
}

bool detail::Access::names_counted(Database const& db) {
  NamePool const& names = *db.names_;
  std::vector<std::uint32_t> counts(names.id_end(), 0);
  for(Table const* table : {&db.files_, &db.directories_}) {
    for(std::uint32_t slot = table->first_slot(); slot != table->end_slot();
        ++slot) {
      if(!table->live(slot)) {
        continue;
      }
      NameId const id = table->row(slot).name;
      if(id >= counts.size()) {
        return false;
      }
      if(id != NamePool::kEmpty) {
        ++counts[id];
      }
    }
  }
  // Each record's name has to be the start of a name, not part of one.
  std::size_t names_seen = 0;
  for(NameId id = names.next(NamePool::kEmpty); id != names.id_end();
      id = names.next(id)) {
    if(counts[id] != names.count(id)) {
      return false;
    }
    if(counts[id] > 0) {
      if(names.find(names.name(id)) != id) {
        return false;
      }
      ++names_seen;
    }
  }
  std::size_t names_counted = 0;
  for(std::uint32_t count : counts) {
    names_counted += count > 0;
  }
  return names_seen == names_counted && names_seen == names.size();
}

} // namespace fsdb
