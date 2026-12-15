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
#ifndef FISSION_UI_DATABASEUPDATER_HPP
#define FISSION_UI_DATABASEUPDATER_HPP
#pragma once

#include <functional>
#include <optional>
#include <span>

#include <boost/describe/enum.hpp>

#include "fission_daemon/Protocol.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Path.hpp"

namespace fission::ui {

// Whether applying changes altered the database. Many change records don't,
// such as removing a file that was never added.
enum class DatabaseChange {
  Unchanged,
  Changed,
};

BOOST_DESCRIBE_ENUM(DatabaseChange, Unchanged, Changed);

// Reads a directory, and the directories above it, into contents, which has
// the columns wanted and nothing in it. The UI process doesn't read the
// filesystem itself, as it may not have permission to, so what reads it is
// the daemon's job. This is how the updater asks for that. Throws if the
// directory can't be read.
using DirectoryReader =
    std::function<void(fsdb::Path const& path, fsdb::Database& contents)>;

// The contents of a directory that a change brings into the database, such as
// one moved into the watched tree. Reading it can take a long time, so it's
// read into a separate database without holding the real one's lock, and
// copied in when the change is applied.
class DirectoryScan {
 public:
  // Empty if applying the change won't need to read a directory.
  static std::optional<DirectoryScan> prepare(
      fsdb::Database const& db,
      fission_daemon::ChangeRecord const& change);

  // For a directory that's needed straight away, rather than prepared.
  DirectoryScan(fsdb::Path path, fsdb::DatabaseCreationInfo const& columns);

  // Reads the directory with reader. Doesn't touch the database it was
  // prepared from. If the directory can't be read it's left empty, and a
  // warning is logged.
  void run(DirectoryReader const& reader);

  fsdb::Path const& path() const {
    return path_;
  }

  fsdb::Database const& contents() const {
    return contents_;
  }

 private:
  fsdb::Path path_;
  fsdb::Database contents_;
};

// Applies a change the daemon reported to the database, which keeps its views
// up to date. A change the database already reflects, such as creating a
// file it has, changes nothing. Uses scan for the directory it read, if the
// change still needs it, and reads any other directory the change needs with
// reader. Without a reader, such a directory is added empty.
DatabaseChange apply_change(
    fsdb::Database& db,
    fission_daemon::ChangeRecord const& change,
    DirectoryScan const* scan = nullptr,
    DirectoryReader const& reader = {});

// Applies the changes in order, as apply_change does.
DatabaseChange apply_changes(
    fsdb::Database& db,
    std::span<fission_daemon::ChangeRecord const> changes,
    DirectoryReader const& reader = {});

} // namespace fission::ui

#endif // FISSION_UI_DATABASEUPDATER_HPP
