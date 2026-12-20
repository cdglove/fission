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
#ifndef FISSIONDAEMON_FSCHANGEREADER_HPP_
#define FISSIONDAEMON_FSCHANGEREADER_HPP_
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "fission_daemon/Protocol.hpp"

namespace fission_daemon {

// Reads what has changed below a set of paths since a change id, from the
// system's record of filesystem changes: FSEvents on macOS, the NTFS USN
// change journal on Windows, and fanotify on Linux. Change ids are the
// system's where a single volume history applies, so a client can keep one
// across restarts of the daemon and the system, and ask for what changed
// since. On Linux, changes are buffered in memory while the daemon runs. On
// other systems there's no record to read yet, and every request reports no
// changes.
class FsChangeReader {
 public:
  // About how much of a response the changes take before the rest are left
  // for the next request, see ChangesSinceFooter::more. Well inside
  // kMaxFrameSize, as it's an estimate.
  static constexpr std::size_t kDefaultPageBytes = kMaxFrameSize / 4;

  explicit FsChangeReader(std::size_t page_bytes = kDefaultPageBytes);
  ~FsChangeReader();
  FsChangeReader(FsChangeReader&&) noexcept;
  FsChangeReader& operator=(FsChangeReader&&) noexcept;
  FsChangeReader(FsChangeReader const&) = delete;
  FsChangeReader& operator=(FsChangeReader const&) = delete;

  // The id of the latest change on the volumes of paths, for a client to read
  // changes after.
  std::uint64_t get_current_change_id(std::vector<std::string> const& paths = {}) const;
  // Identifies the change history of each volume the paths are on, sorted
  // and without duplicates. A volume's history is replaced when the system
  // discards it, such as when the volume is erased or its history is
  // damaged, and change ids from before then don't refer to it. Volumes
  // without a stored history are left out.
  std::vector<std::string> history_ids(std::vector<std::string> const& paths) const;
  // See RequestChangesSince.
  Status get_changes_since(
      RequestChangesSince const& request,
      ChangesSinceResponse& response);

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace fission_daemon

#endif // FISSIONDAEMON_FSCHANGEREADER_HPP_
