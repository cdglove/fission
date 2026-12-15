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
#ifndef FISSIONDAEMON_DATABASEFILE_HPP_
#define FISSIONDAEMON_DATABASEFILE_HPP_
#pragma once

#include <boost/serialization/version.hpp>
#include <cstdint>
#include <string>
#include <vector>

namespace fsdb {
class Database;
}

namespace fission_daemon {

// State about a database that isn't part of the fsdb::Database itself, stored
// ahead of it in the database file so the two are always written together.
struct DatabaseFileHeader {
  // The database reflects every filesystem change up to and including this
  // id, so this is where to resume reading changes. Zero if unknown.
  std::uint64_t last_change_id = 0;
  // The mount points the database was populated from.
  std::vector<std::string> mount_points;
  // Identifies the change history of each volume the mount points are on,
  // which last_change_id is an id in, see FsChangeReader::history_ids. Empty
  // if unknown, such as in files from before version 1.
  std::vector<std::string> history_ids;
  // The directories below the mount points that the database leaves out.
  // Empty in files from before version 2.
  std::vector<std::string> excluded_paths;

  template <typename Archive>
  void serialize(Archive& ar, unsigned int version) {
    ar & last_change_id;
    ar & mount_points;
    if(version >= 1) {
      ar & history_ids;
    }
    if(version >= 2) {
      ar & excluded_paths;
    }
  }
};

// Throws if the file can't be read or isn't a database file.
DatabaseFileHeader read_database_file(std::string const& path, fsdb::Database& db);

// Writes to a temporary file which then replaces path, so path always holds a
// complete database. Throws on failure.
void write_database_file(
    std::string const& path,
    DatabaseFileHeader const& header,
    fsdb::Database const& db);

} // namespace fission_daemon

// Increment when DatabaseFileHeader's fields change, and read the old version
// in its serialize function. Files from newer versions fail to load.
BOOST_CLASS_VERSION(fission_daemon::DatabaseFileHeader, 2);

#endif // FISSIONDAEMON_DATABASEFILE_HPP_
