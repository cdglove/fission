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
#ifndef FISSION_DAEMONCLIENT_HPP
#define FISSION_DAEMONCLIENT_HPP
#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "fission_daemon/DatabaseFile.hpp"
#include "fission_daemon/Protocol.hpp"
#include "fsdb/PathStat.hpp"

namespace fsdb {
class Database;
class SynchronisedDatabase;
} // namespace fsdb

namespace fission_daemon {

// The application's end of the protocol in Protocol.hpp. Each function sends
// one request to fission-daemon and waits for the answer. Connections are kept
// open and reused, so requests can be made from several threads at once, each
// on its own connection.
class FissionClient {
 public:
  explicit FissionClient(std::string socket_path = default_socket_path());
  ~FissionClient();
  FissionClient(FissionClient&&) noexcept;
  FissionClient& operator=(FissionClient&&) noexcept;

  // Returns the header of the database file the daemon wrote. on_progress
  // is called on this thread as the daemon reports progress.
  DatabaseFileHeader append_mount_points(
      std::vector<std::string> const& paths,
      std::vector<std::string> const& excluded_paths,
      fsdb::SynchronisedDatabase& database,
      std::string const& database_file_path,
      ProgressHandler const& on_progress = {});

  DatabaseFileHeader append_mount_point(
      std::string_view path,
      fsdb::SynchronisedDatabase& database,
      std::string const& database_file_path,
      ProgressHandler const& on_progress = {});

  // Has the daemon read path, and the directories above it, into contents,
  // which has to be empty, and has the columns wanted. For reading a
  // directory when the application isn't allowed to. Throws if it fails.
  void scan_path(
      std::string const& path,
      std::vector<std::string> const& excluded_paths,
      fsdb::Database& contents) const;

  // Throws if the request fails.
  ChangesSinceResponse get_changes_since(RequestChangesSince const& request) const;

  void get_stat_for_paths(
      std::vector<fsdb::Path> const& paths,
      std::vector<fsdb::RecordProperties>& results,
      fsdb::PathStatOptions const& options = fsdb::PathStatOptions()
                                                 .size(true)
                                                 .created_date(true)
                                                 .modified_date(true)
                                                 .accessed_date(true)) const;

  std::vector<fsdb::RecordProperties> get_stat_for_paths(
      std::vector<fsdb::Path> const& paths,
      fsdb::PathStatOptions const& options = fsdb::PathStatOptions()
                                                 .size(true)
                                                 .created_date(true)
                                                 .modified_date(true)
                                                 .accessed_date(true)) const;

  fsdb::RecordProperties get_stat_for_path(
      fsdb::Path const& path,
      fsdb::PathStatOptions const& options = fsdb::PathStatOptions()
                                                 .size(true)
                                                 .created_date(true)
                                                 .modified_date(true)
                                                 .accessed_date(true)) const;

 private:
  struct ConnectionPool;
  std::unique_ptr<ConnectionPool> pool_;
};

} // namespace fission_daemon

#endif // FISSION_DAEMONCLIENT_HPP
