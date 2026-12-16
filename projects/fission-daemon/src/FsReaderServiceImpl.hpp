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
#include <chrono>
#include <cstddef>
#include <memory>
#include <mutex>
#include <optional>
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

  // Returns true if the scan worker pool is currently instantiated.
  bool has_workers();

  // Shuts down the scan worker pool if it has been idle for at least max_idle.
  // Returns the remaining duration to wait before checking again, or nullopt
  // if no worker pool exists (never created or just reaped).
  std::optional<std::chrono::steady_clock::duration> reap_idle_workers(
      std::chrono::steady_clock::duration max_idle);

 private:
  class WorkerPoolLease {
   public:
    WorkerPoolLease(
        FsReaderServiceImpl& owner,
        std::shared_ptr<boost::executors::basic_thread_pool> pool)
        : owner_(&owner)
        , pool_(std::move(pool)) {
    }
    ~WorkerPoolLease();

    WorkerPoolLease(WorkerPoolLease const&) = delete;
    WorkerPoolLease& operator=(WorkerPoolLease const&) = delete;

    boost::executors::basic_thread_pool& get() const {
      return *pool_;
    }

   private:
    FsReaderServiceImpl* owner_;
    std::shared_ptr<boost::executors::basic_thread_pool> pool_;
  };

  WorkerPoolLease acquire_workers();

  FsChangeReader change_reader_;
  // Lazily created on the first scan and torn down after being idle so the
  // daemon doesn't hold hardware_concurrency() idle threads forever.
  std::mutex workers_mutex_;
  std::shared_ptr<boost::executors::basic_thread_pool> workers_;
  std::size_t active_scans_ = 0;
  std::chrono::steady_clock::time_point workers_idle_since_{};
};

} // namespace fission_daemon

#endif // FISSIONDAEMON_FSREADERSERVICEIMPL_HPP_
