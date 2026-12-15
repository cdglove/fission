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
#ifndef FISSIONDAEMON_FSREADERSERVICEIMPL_HPP_
#define FISSIONDAEMON_FSREADERSERVICEIMPL_HPP_
#pragma once

#include <algorithm>
#include <thread>

#include <boost/thread/executors/basic_thread_pool.hpp>

#include "fission_daemon/FsChangeReader.hpp"
#include "fission_daemon/Protocol.hpp"

namespace fission_daemon {

// Carries out the requests in Protocol.hpp, for FsReaderServer. Each
// function answers the request of the same name. Requests can run on several
// threads at once.
class FsReaderServiceImpl final {
 public:
  FsReaderServiceImpl() = default;
  ~FsReaderServiceImpl() = default;

  // Reports progress as it goes, which throws to abandon the request.
  Status append_to_database(
      AppendToDatabaseRequest const& request,
      AppendToDatabaseResponse& response,
      ProgressHandler const& progress);

  Status get_changes_since(
      RequestChangesSince const& request,
      ChangesSinceResponse& response);

  Status get_stat_for_paths(StatPaths const& request, StatPathsResponse& response);

 private:
  FsChangeReader change_reader_;
  // Shared by every request, so concurrent scans share the threads rather
  // than each starting their own.
  boost::executors::basic_thread_pool workers_{
      std::max(1u, std::thread::hardware_concurrency())};
};

} // namespace fission_daemon

#endif // FISSIONDAEMON_FSREADERSERVICEIMPL_HPP_
