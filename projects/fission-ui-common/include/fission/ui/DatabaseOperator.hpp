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
#ifndef FISSION_DATABASEOPERATOR_HPP
#define FISSION_DATABASEOPERATOR_HPP
#pragma once

#include <boost/operators.hpp>
#include <boost/thread/future.hpp>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "fission/ui/DatabaseUpdater.hpp"
#include "fission/ui/IndexSettings.hpp"
#include "fission/ui/MemoryCategory.hpp"
#include "fission_daemon/DatabaseFile.hpp"
#include "fission_daemon/Protocol.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Path.hpp"
#include "fsdb/PathStat.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/RecordAttribute.hpp"
#include "fsdb/View.hpp"

namespace fsdb {
class SynchronisedDatabase;
class SynchronisedView;
} // namespace fsdb

class VolumeInformation;

template <typename T>
using Future = boost::future<T>;

// Does the slow work for FissionSession on a pool of worker threads, and
// returns futures for it: talking to fission-daemon, loading and saving the
// database file, applying changes, and building views. Each function locks
// the database as it needs to.
//
// create() makes the real one. The member functions aren't virtual: tests
// link FakeDatabaseOperator.cpp in place of DatabaseOperator.cpp, which
// records the calls for the test to complete.
class DatabaseOperator {
 public:
  static std::unique_ptr<DatabaseOperator> create();
  virtual ~DatabaseOperator();

  DatabaseOperator(DatabaseOperator const&) = delete;
  DatabaseOperator& operator=(DatabaseOperator const&) = delete;

  Future<std::vector<VolumeInformation>> async_discover_volumes();
  Future<fission_daemon::DatabaseFileHeader> async_load_existing_database(
      fsdb::SynchronisedDatabase& database,
      std::string path_to_file);
  // The header is written with the database, which is read under a reader
  // lock, so it should describe the database as it will be when the lock is
  // acquired.
  Future<void> async_save_database(
      fsdb::SynchronisedDatabase& database,
      std::string path_to_file,
      fission_daemon::DatabaseFileHeader header);
  // The daemon reads the paths into the database file, which is then loaded,
  // leaving out the excluded paths below them along with everything in them.
  // Returns the file's header. on_progress is called on the operator's
  // thread as the daemon reports progress.
  Future<fission_daemon::DatabaseFileHeader> async_add_paths(
      fsdb::SynchronisedDatabase& database,
      std::vector<std::string> paths,
      std::vector<std::string> excluded_paths,
      std::string database_file_path,
      fission_daemon::ProgressHandler on_progress = {});
  Future<fission_daemon::DatabaseFileHeader> async_add_path(
      fsdb::SynchronisedDatabase& database,
      std::string path,
      std::string database_file_path);
  Future<void> async_compact(fsdb::SynchronisedDatabase& database);
  // Removes the columns the database has that the settings don't, then
  // generates the ordinals for the settings' fast sorts that the database
  // doesn't have, with the worker threads, and removes those it has that the
  // settings don't. The database has to store the settings' columns already
  // (see IndexSettings::columns_within). Views sorted by an attribute that
  // loses a column are emptied.
  Future<void> async_update_index(
      fsdb::SynchronisedDatabase& database,
      fission::ui::IndexSettings settings);

  struct FilterOptions : boost::equality_comparable<FilterOptions> {
    std::string term;
    bool files = true;
    bool directories = true;
    bool paths = true;
    bool case_sensitive = true;
    // The whole term is one regular expression, rather than words that all
    // have to match.
    bool regex = false;

    friend bool operator==(FilterOptions const& a, FilterOptions const& b) {
      return a.term == b.term && a.files == b.files &&
             a.directories == b.directories && a.paths == b.paths &&
             a.case_sensitive == b.case_sensitive && a.regex == b.regex;
    }
  };

  // Builds a view: prepares it under the upgrade lock, which lets readers
  // carry on, sorting with the worker threads, then upgrades the lock and
  // makes it. The database keeps it up to date from then on.
  Future<fsdb::View> async_make_view(
      fsdb::SynchronisedDatabase& database,
      fsdb::RecordAttribute sort,
      std::optional<fsdb::ViewFilter> filter);
  // As above, from the records of from that match filter, which has to
  // narrow from's filter. from must not be destroyed until the future is
  // ready.
  Future<fsdb::View> async_refine_view(
      fsdb::SynchronisedDatabase& database,
      fsdb::SynchronisedView const& from,
      fsdb::ViewFilter filter);
  // Destroying a view changes the database, so it's done under the writer
  // lock, on a worker thread rather than one that shouldn't wait for it.
  Future<void> async_release_view(fsdb::SynchronisedDatabase& database, fsdb::View view);

  Future<std::vector<fsdb::RecordProperties>> async_get_stat_for_paths(
      std::vector<fsdb::Path> const& paths,
      fsdb::PathStatOptions const& options = fsdb::PathStatOptions()
                                                 .size(true)
                                                 .created_date(true)
                                                 .modified_date(true)
                                                 .accessed_date(true));

  Future<fsdb::RecordProperties> async_get_stat_for_path(
      fsdb::Path const& path,
      fsdb::PathStatOptions const& options = fsdb::PathStatOptions()
                                                 .size(true)
                                                 .created_date(true)
                                                 .modified_date(true)
                                                 .accessed_date(true));

  Future<fission_daemon::ChangesSinceResponse> async_get_changes_since(
      fission_daemon::RequestChangesSince request);

  // Views of the database are kept up to date as the changes are applied.
  Future<fission::ui::DatabaseChange> async_apply_changes(
      fsdb::SynchronisedDatabase& database,
      std::vector<fission_daemon::ChangeRecord> changes);

 protected:
  DatabaseOperator();

 private:
  template <typename Fn>
  auto async(Fn&& fn);
};

#endif // FISSION_DATABASEOPERATOR_HPP
