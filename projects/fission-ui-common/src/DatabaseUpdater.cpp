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

#include "fission/ui/DatabaseUpdater.hpp"

#include <algorithm>
#include <exception>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "absl/log/log.h"
#include "fsdb/Algorithm.hpp"
#include "fsdb/BulkRecordAdder.hpp"
#include "fsdb/HandleMap.hpp"
#include "fsdb/Path.hpp"

namespace fission::ui {

namespace {

// For a directory that has to be added because something below it was, which
// nothing has been read for. The database needs a value for each column it
// tracks, so zero stands in for them: sizes are computed from contents, and
// the dates are filled in if a change for the directory itself arrives.
fsdb::RecordProperties new_directory_properties(
    fsdb::Database const& db,
    fsdb::StringView name) {
  fsdb::RecordProperties props(name);
  if(db.directory_columns().has_size()) {
    props.size(0);
  }
  if(db.directory_columns().has_created()) {
    props.created(0);
  }
  if(db.directory_columns().has_modified()) {
    props.modified(0);
  }
  if(db.directory_columns().has_accessed()) {
    props.accessed(0);
  }
  return props;
}

void remove_record(fsdb::Database& db, fsdb::Record rec) {
  if(rec.is_directory()) {
    fsdb::Directory const dir = rec.as_directory();
    if(dir != db.root()) {
      db.remove_tree(dir);
    }
  }
  else {
    db.remove(rec.as_file());
  }
}

fsdb::Directory ensure_directory(fsdb::Database& db, fsdb::PathView path) {
  // In fsdb's format, so a Windows drive's root is stored as C:/.
  fsdb::Path clean_path = path.generic_string();
  while(clean_path.size() > clean_path.root_path().size() &&
        fsdb::PathView::is_separator(clean_path.string().back())) {
    clean_path.remove_trailing_separator();
  }
  if(clean_path.empty()) {
    return db.root();
  }

  // Find the nearest directory on the path that exists, and add the rest of
  // the path below it.
  fsdb::PathView ancestor_path = clean_path;
  fsdb::Directory ancestor = db.find_directory(ancestor_path);
  while(!ancestor && ancestor_path != ancestor_path.root_path()) {
    ancestor_path.remove_filename();
    ancestor = db.find_directory(ancestor_path);
  }
  if(!ancestor) {
    ancestor = db.root();
    ancestor_path = fsdb::PathView();
  }

  if(ancestor != db.root() && ancestor_path == clean_path) {
    return ancestor;
  }

  auto const diff = std::ranges::mismatch(clean_path, ancestor_path);
  fsdb::Path current_path(ancestor_path.string());

  for(auto i = diff.in1; i != clean_path.end(); ++i) {
    current_path /= *i;
    // A stale file may occupy this path if a file was replaced by a directory
    // in a coalesced event window.
    if(fsdb::Record const conflict = db.find_record(current_path);
       conflict && !conflict.is_directory()) {
      VLOG(1) << "  Removing file replaced by directory \""
              << current_path.string() << "\"";
      db.remove(conflict.as_file());
    }
    VLOG(1) << "  Adding directory \"" << i->string_view() << "\" under \""
            << clean_path.string() << "\"";
    ancestor = db.add_directory(
        ancestor,
        new_directory_properties(db, i->string_view()));
  }

  return ancestor;
}

// The database needs a value for each column it tracks, so where the daemon
// couldn't read one, such as the size of a socket, zero stands in for it.
fsdb::RecordProperties file_properties(
    fsdb::Database const& db,
    fsdb::StringView name,
    fission_daemon::ChangeRecord const& change) {
  fsdb::RecordProperties props(name);
  if(db.file_columns().has_size()) {
    props.size(change.size.value_or(0));
  }
  if(db.file_columns().has_created()) {
    props.created(change.created_date.value_or(0));
  }
  if(db.file_columns().has_modified()) {
    props.modified(change.modified_date.value_or(0));
  }
  if(db.file_columns().has_accessed()) {
    props.accessed(change.accessed_date.value_or(0));
  }
  return props;
}

char const* change_type_name(fission_daemon::ChangeRecord::RecordChangeType type) {
  using fission_daemon::ChangeRecord;
  switch(type) {
    case ChangeRecord::RecordChangeType::Create:
      return "Create";
    case ChangeRecord::RecordChangeType::Modify:
      return "Modify";
    case ChangeRecord::RecordChangeType::Delete:
      return "Delete";
    case ChangeRecord::RecordChangeType::Rename:
      return "Rename";
  }
  return "Unknown";
}

// Updates the columns the database tracks whose values differ, and returns
// whether any did. Change records often repeat values the database
// already has, and an update costs a reorder of the column's ordinal. A
// value the daemon couldn't read leaves what the database has.
DatabaseChange update_file(
    fsdb::Database& db,
    fsdb::File file,
    fission_daemon::ChangeRecord const& change) {
  auto result = DatabaseChange::Unchanged;
  if(db.file_columns().has_size() && change.size && file.size(db) != *change.size) {
    db.set_size(file, *change.size);
    VLOG(1) << "  Updated file size to " << *change.size;
    result = DatabaseChange::Changed;
  }
  if(db.file_columns().has_created() && change.created_date &&
     file.created(db) != *change.created_date) {
    db.set_created(file, *change.created_date);
    VLOG(1) << "  Updated file created to " << *change.created_date;
    result = DatabaseChange::Changed;
  }
  if(db.file_columns().has_modified() && change.modified_date &&
     file.modified(db) != *change.modified_date) {
    db.set_modified(file, *change.modified_date);
    VLOG(1) << "  Updated file modified to " << *change.modified_date;
    result = DatabaseChange::Changed;
  }
  if(db.file_columns().has_accessed() && change.accessed_date &&
     file.accessed(db) != *change.accessed_date) {
    db.set_accessed(file, *change.accessed_date);
    VLOG(1) << "  Updated file accessed to " << *change.accessed_date;
    result = DatabaseChange::Changed;
  }
  if(result == DatabaseChange::Unchanged) {
    VLOG(1) << "  File is unchanged";
  }
  return result;
}

// As update_file, except for the size: a directory's size is computed from
// its contents, so the size the daemon reports isn't used.
DatabaseChange update_directory(
    fsdb::Database& db,
    fsdb::Directory dir,
    fission_daemon::ChangeRecord const& change) {
  auto result = DatabaseChange::Unchanged;
  if(db.directory_columns().has_created() && change.created_date &&
     dir.created(db) != *change.created_date) {
    db.set_created(dir, *change.created_date);
    VLOG(1) << "  Updated directory created to " << *change.created_date;
    result = DatabaseChange::Changed;
  }
  if(db.directory_columns().has_modified() && change.modified_date &&
     dir.modified(db) != *change.modified_date) {
    db.set_modified(dir, *change.modified_date);
    VLOG(1) << "  Updated directory modified to " << *change.modified_date;
    result = DatabaseChange::Changed;
  }
  if(db.directory_columns().has_accessed() && change.accessed_date &&
     dir.accessed(db) != *change.accessed_date) {
    db.set_accessed(dir, *change.accessed_date);
    VLOG(1) << "  Updated directory accessed to " << *change.accessed_date;
    result = DatabaseChange::Changed;
  }
  if(result == DatabaseChange::Unchanged) {
    VLOG(1) << "  Directory is unchanged";
  }
  return result;
}

// The columns a scan needs, so what it reads can be copied into db.
fsdb::DatabaseCreationInfo scan_columns(fsdb::Database const& db) {
  return fsdb::DatabaseCreationInfo()
      .include_file_size(db.file_columns().has_size())
      .include_file_created(db.file_columns().has_created())
      .include_file_modified(db.file_columns().has_modified())
      .include_file_accessed(db.file_columns().has_accessed())
      .include_directory_size(db.directory_columns().has_size())
      .include_directory_created(db.directory_columns().has_created())
      .include_directory_modified(db.directory_columns().has_modified())
      .include_directory_accessed(db.directory_columns().has_accessed());
}

// Copies the record's values for the columns the scanned database has, which
// are the same columns as the database it's copied into.
fsdb::RecordProperties scanned_file_properties(
    fsdb::Database const& contents,
    fsdb::File file) {
  fsdb::RecordProperties props(file.name(contents));
  if(contents.file_columns().has_size()) {
    props.size(file.size(contents));
  }
  if(contents.file_columns().has_created()) {
    props.created(file.created(contents));
  }
  if(contents.file_columns().has_modified()) {
    props.modified(file.modified(contents));
  }
  if(contents.file_columns().has_accessed()) {
    props.accessed(file.accessed(contents));
  }
  return props;
}

fsdb::RecordProperties scanned_directory_properties(
    fsdb::Database const& contents,
    fsdb::Directory dir) {
  fsdb::RecordProperties props(dir.name(contents));
  if(contents.directory_columns().has_size()) {
    props.size(dir.size(contents));
  }
  if(contents.directory_columns().has_created()) {
    props.created(dir.created(contents));
  }
  if(contents.directory_columns().has_modified()) {
    props.modified(dir.modified(contents));
  }
  if(contents.directory_columns().has_accessed()) {
    props.accessed(dir.accessed(contents));
  }
  return props;
}

// Copies everything below the scanned directory to below target. The scanned
// database also holds the directories above it, which are skipped.
void add_scanned_contents(
    fsdb::Database& db,
    fsdb::Directory target,
    DirectoryScan const& scan) {
  auto const& contents = scan.contents();
  fsdb::Directory const source = contents.find_directory(scan.path());
  if(!source) {
    return;
  }

  VLOG(1) << "  Adding " << contents.directory_count() << " directories and "
          << contents.file_count() << " files scanned from \""
          << scan.path().string() << "\"";

  // Maps the scanned database's directories to the ones added for them. The
  // scanned database has had nothing removed, so a directory's id is after its
  // parent's, and going in id order maps the parent first.
  fsdb::DirectoryMap<fsdb::Directory> added(contents);
  added[source] = target;
  fsdb::BulkRecordAdder adder = db.begin_bulk_add();
  for(fsdb::Directory const dir : contents.directories()) {
    fsdb::Directory const parent = added[dir.parent(contents)];
    if(parent) {
      added[dir] = adder.add_directory_unordered(
          parent,
          scanned_directory_properties(contents, dir));
    }
  }
  for(fsdb::File file : contents.files()) {
    fsdb::Directory parent = added[file.parent(contents)];
    if(parent) {
      adder.add_file_unordered(parent, scanned_file_properties(contents, file));
    }
  }

  // As RecordCollector::commit does, the sizes are needed before the
  // ordinals are resolved.
  if(db.file_columns().has_size() && db.directory_columns().has_size()) {
    compute_directory_sizes(db);
  }
  adder.resolve();
}

// Makes sure a directory exists and, if it didn't, reads its contents.
fsdb::Directory ensure_scanned_directory(
    fsdb::Database& db,
    fsdb::PathView path,
    DirectoryScan const* scan,
    DirectoryReader const& reader) {
  bool const known = static_cast<bool>(db.find_directory(path));
  fsdb::Directory const dir = ensure_directory(db, path);
  if(known) {
    return dir;
  }
  if(scan && scan->path() == path) {
    add_scanned_contents(db, dir, *scan);
  }
  else if(reader) {
    // Nothing was read ahead, so it's read now, with db's lock held.
    DirectoryScan own(fsdb::Path(path.string()), scan_columns(db));
    own.run(reader);
    add_scanned_contents(db, dir, own);
  }
  return dir;
}

// Moves and renames a directory when both its parent and name change,
// avoiding transient collisions with existing records at intermediate paths.
void relocate_directory(
    fsdb::Database& db,
    fsdb::Directory dir,
    fsdb::Path const& old_path,
    fsdb::Path const& new_path,
    fsdb::Directory new_parent,
    fsdb::StringView new_name) {
  fsdb::Path const intermediate = new_path.parent_path() / dir.name(db);
  if(!db.find_record(intermediate)) {
    VLOG(1) << "  Moving directory to \"" << new_path.parent_path().string()
            << "\"";
    db.move(dir, new_parent);
    VLOG(1) << "  Renaming directory to \"" << new_name << "\"";
    db.rename(dir, new_name);
    return;
  }
  fsdb::Path const alt = old_path.parent_path() / new_name;
  if(!db.find_record(alt)) {
    VLOG(1) << "  Renaming directory to \"" << new_name << "\"";
    db.rename(dir, new_name);
    VLOG(1) << "  Moving directory to \"" << new_path.parent_path().string()
            << "\"";
    db.move(dir, new_parent);
    return;
  }
  // Both intermediate paths exist; stage through a unique temporary name so
  // descendants stay attached without violating path uniqueness.
  for(std::size_t n = 0;; ++n) {
    std::string const tmp_name = ".fission-relocate-" + std::to_string(n);
    if(!db.find_record(old_path.parent_path() / tmp_name) &&
       !db.find_record(new_path.parent_path() / tmp_name)) {
      db.rename(dir, tmp_name);
      db.move(dir, new_parent);
      db.rename(dir, new_name);
      return;
    }
  }
}

} // namespace

DirectoryScan::DirectoryScan(fsdb::Path path, fsdb::DatabaseCreationInfo const& columns)
    : path_(std::move(path))
    , contents_(columns) {
}

std::optional<DirectoryScan> DirectoryScan::prepare(
    fsdb::Database const& db,
    fission_daemon::ChangeRecord const& change) {
  using fission_daemon::ChangeRecord;
  if(!change.is_directory) {
    return std::nullopt;
  }

  // These match the cases where apply_change reads a directory.
  auto const unknown = [&db](std::string const& path) {
    return !db.find_directory(path);
  };
  bool needed = false;
  switch(change.change_type) {
    case ChangeRecord::RecordChangeType::Create:
      needed = unknown(change.path);
      break;
    case ChangeRecord::RecordChangeType::Rename:
      needed = unknown(change.old_path) && unknown(change.path);
      break;
    case ChangeRecord::RecordChangeType::Modify:
    case ChangeRecord::RecordChangeType::Delete:
      break;
  }
  if(!needed) {
    return std::nullopt;
  }

  // The scanned records are copied into db, so they need its columns.
  auto const columns = scan_columns(db);
  return DirectoryScan(fsdb::Path(change.path), columns);
}

void DirectoryScan::run(DirectoryReader const& reader) {
  if(!reader) {
    return;
  }
  VLOG(1) << "  Scanning new directory \"" << path_.string() << "\"";
  try {
    reader(path_, contents_);
  }
  catch(std::exception const& e) {
    // Whatever was read is dropped, so the directory is added empty.
    contents_ = fsdb::Database(scan_columns(contents_));
    LOG(WARNING) << "Failed to scan \"" << path_.string() << "\" (" << e.what()
                 << ")";
  }
}

DatabaseChange apply_change(
    fsdb::Database& db,
    fission_daemon::ChangeRecord const& change,
    DirectoryScan const* scan,
    DirectoryReader const& reader) {
  using fission_daemon::ChangeRecord;

  // Adding and removing records shows up in the record count; anything else
  // that changes the database sets result. No single change both adds and
  // removes records.
  auto const record_count = [&db] { return db.record_count(); };
  auto const records_before = record_count();
  auto result = DatabaseChange::Unchanged;

  VLOG(1) << "Applying " << change_type_name(change.change_type) << " "
          << (change.is_directory ? "directory" : "file") << " \""
          << change.path << "\""
          << (change.old_path.empty() ? ""
                                      : " (from \"" + change.old_path + "\")")
          << " size=" << change.size << " created=" << change.created_date
          << " modified=" << change.modified_date
          << " accessed=" << change.accessed_date;

  switch(change.change_type) {
    case ChangeRecord::RecordChangeType::Create: {
      if(change.is_directory) {
        fsdb::Directory const dir =
            ensure_scanned_directory(db, change.path, scan, reader);
        if(dir != db.root() &&
           update_directory(db, dir, change) == DatabaseChange::Changed) {
          result = DatabaseChange::Changed;
        }
      }
      else {
        // Events are coalesced, so a create can be for a file we already know,
        // or a file replacing a stale directory at the same path.
        fsdb::Record const existing = db.find_record(change.path);
        if(existing.is_directory()) {
          VLOG(1) << "  Removing directory replaced by file \"" << change.path
                  << "\"";
          remove_record(db, existing);
        }
        if(!existing || existing.is_directory()) {
          fsdb::Path const file_path(change.path);
          fsdb::Directory const parent = ensure_directory(
              db,
              file_path.parent_path());
          fsdb::RecordProperties props =
              file_properties(db, file_path.filename().string_view(), change);
          VLOG(1) << "  Adding file \"" << change.path << "\"";
          db.add_file(parent, props);
        }
        else {
          VLOG(1) << "  File already exists, updating it";
          result = update_file(db, existing.as_file(), change);
        }
      }
      break;
    }
    case ChangeRecord::RecordChangeType::Delete: {
      fsdb::Record const existing = db.find_record(change.path);
      if(existing && existing != db.root()) {
        VLOG(1) << "  Removing "
                << (existing.is_directory() ? "directory" : "file") << " \""
                << change.path << "\"";
        remove_record(db, existing);
      }
      else {
        VLOG(1) << "  Record not found or is the root, nothing to remove";
      }
      break;
    }
    case ChangeRecord::RecordChangeType::Modify: {
      if(change.is_directory) {
        fsdb::Directory const dir = db.find_directory(change.path);
        if(!dir) {
          VLOG(1) << "  Directory not found, nothing to update";
        }
        else {
          result = update_directory(db, dir, change);
        }
      }
      else {
        fsdb::File const file = db.find_file(change.path);
        if(!file) {
          VLOG(1) << "  File not found, nothing to update";
        }
        else {
          result = update_file(db, file, change);
        }
      }
      break;
    }
    case ChangeRecord::RecordChangeType::Rename: {
      if(change.is_directory) {
        fsdb::Directory const dir = db.find_directory(change.old_path);
        if(dir && dir != db.root()) {
          fsdb::Record const existing = db.find_record(change.path);
          if(existing && existing != dir) {
            if(existing.is_directory() &&
               (existing.as_directory() == db.root() ||
                fsdb::is_ancestor_of(db, existing.as_directory(), dir))) {
              LOG(WARNING) << "Ignoring directory rename \"" << change.old_path
                           << "\" -> \"" << change.path
                           << "\" onto an ancestor directory";
              break;
            }
            VLOG(1) << "  Removing replaced record \"" << change.path << "\"";
            remove_record(db, existing);
          }
          fsdb::Path const new_path(change.path);
          fsdb::Directory const new_parent = ensure_directory(
              db,
              new_path.parent_path());
          if(new_parent == dir || fsdb::is_ancestor_of(db, dir, new_parent)) {
            LOG(WARNING) << "Ignoring directory rename \"" << change.old_path
                         << "\" -> \"" << change.path
                         << "\" into itself or a descendant";
            break;
          }
          fsdb::StringView const new_name = new_path.filename().string_view();
          bool const parent_changed = new_parent != dir.parent(db);
          bool const name_changed = new_name != dir.name(db);
          if(parent_changed && name_changed) {
            relocate_directory(
                db,
                dir,
                fsdb::Path(change.old_path),
                new_path,
                new_parent,
                new_name);
            result = DatabaseChange::Changed;
          }
          else if(parent_changed) {
            VLOG(1) << "  Moving directory to \""
                    << new_path.parent_path().string() << "\"";
            db.move(dir, new_parent);
            result = DatabaseChange::Changed;
          }
          else if(name_changed) {
            VLOG(1) << "  Renaming directory to \"" << new_name << "\"";
            db.rename(dir, new_name);
            result = DatabaseChange::Changed;
          }
          if(update_directory(db, dir, change) == DatabaseChange::Changed) {
            result = DatabaseChange::Changed;
          }
        }
        else {
          VLOG(1) << "  Old directory not found, ensuring the new one exists";
          fsdb::Directory const created =
              ensure_scanned_directory(db, change.path, scan, reader);
          if(created != db.root() &&
             update_directory(db, created, change) == DatabaseChange::Changed) {
            result = DatabaseChange::Changed;
          }
        }
      }
      else {
        fsdb::File const file = db.find_file(change.old_path);
        if(file) {
          fsdb::Record const existing = db.find_record(change.path);
          if(existing && existing != file) {
            if(existing.is_directory() &&
               (existing.as_directory() == db.root() ||
                fsdb::is_ancestor_of(db, existing.as_directory(), file))) {
              LOG(WARNING) << "Ignoring file rename \"" << change.old_path
                           << "\" -> \"" << change.path
                           << "\" onto an ancestor directory";
              break;
            }
            VLOG(1) << "  Removing replaced record \"" << change.path << "\"";
            remove_record(db, existing);
          }
          fsdb::Path const new_path(change.path);
          fsdb::Directory const new_parent = ensure_directory(
              db,
              new_path.parent_path());
          fsdb::StringView const new_name = new_path.filename().string_view();
          bool const parent_changed = new_parent != file.parent(db);
          bool const name_changed = new_name != file.name(db);
          if(parent_changed && name_changed) {
            // Avoid a transient path collision if another record already has
            // the intermediate (new_parent, old_name) path.
            fsdb::Path const intermediate = new_path.parent_path() / file.name(db);
            if(!db.find_record(intermediate)) {
              VLOG(1) << "  Moving file to \""
                      << new_path.parent_path().string() << "\"";
              db.move(file, new_parent);
              VLOG(1) << "  Renaming file to \"" << new_name << "\"";
              db.rename(file, new_name);
            }
            else {
              fsdb::Path const alt = fsdb::Path(change.old_path).parent_path() / new_name;
              if(!db.find_record(alt)) {
                VLOG(1) << "  Renaming file to \"" << new_name << "\"";
                db.rename(file, new_name);
                VLOG(1) << "  Moving file to \""
                        << new_path.parent_path().string() << "\"";
                db.move(file, new_parent);
              }
              else {
                // Both intermediate paths exist; replace in place.
                fsdb::RecordProperties props = file_properties(db, new_name, change);
                db.remove(file);
                db.add_file(new_parent, props);
                result = DatabaseChange::Changed;
                break;
              }
            }
            result = DatabaseChange::Changed;
          }
          else if(parent_changed) {
            VLOG(1) << "  Moving file to \"" << new_path.parent_path().string()
                    << "\"";
            db.move(file, new_parent);
            result = DatabaseChange::Changed;
          }
          else if(name_changed) {
            VLOG(1) << "  Renaming file to \"" << new_name << "\"";
            db.rename(file, new_name);
            result = DatabaseChange::Changed;
          }
          if(update_file(db, file, change) == DatabaseChange::Changed) {
            result = DatabaseChange::Changed;
          }
        }
        else {
          fsdb::Record const existing = db.find_record(change.path);
          if(existing.is_directory()) {
            VLOG(1) << "  Removing directory replaced by file \"" << change.path
                    << "\"";
            remove_record(db, existing);
          }
          if(!existing || existing.is_directory()) {
            fsdb::Path const new_path(change.path);
            fsdb::Directory const parent = ensure_directory(
                db,
                new_path.parent_path());
            fsdb::RecordProperties props =
                file_properties(db, new_path.filename().string_view(), change);
            VLOG(1) << "  Old file not found, adding \"" << change.path << "\"";
            db.add_file(parent, props);
          }
          else {
            VLOG(1) << "  Old file not found, updating existing \""
                    << change.path << "\"";
            result = update_file(db, existing.as_file(), change);
          }
        }
      }
      break;
    }
  }

  if(record_count() != records_before) {
    result = DatabaseChange::Changed;
  }
  return result;
}

DatabaseChange apply_changes(
    fsdb::Database& db,
    std::span<fission_daemon::ChangeRecord const> changes,
    DirectoryReader const& reader) {
  auto result = DatabaseChange::Unchanged;
  for(auto const& change : changes) {
    if(apply_change(db, change, nullptr, reader) == DatabaseChange::Changed) {
      result = DatabaseChange::Changed;
    }
  }
  return result;
}

} // namespace fission::ui
