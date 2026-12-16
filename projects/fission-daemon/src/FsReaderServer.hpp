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
#ifndef FISSIONDAEMON_FSREADERSERVER_HPP_
#define FISSIONDAEMON_FSREADERSERVER_HPP_
#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <boost/asio/io_context.hpp>
#include <boost/asio/steady_timer.hpp>

#include "FsReaderServiceImpl.hpp"
#include "fission_daemon/Protocol.hpp"

namespace fission_daemon {

// Listens on a local domain socket, reads requests from each connection,
// and answers them with FsReaderServiceImpl on a pool of threads. Each
// connection's requests are answered in turn.
class FsReaderServer {
 public:
  explicit FsReaderServer(
      FsReaderServiceImpl& service,
      std::string socket_path = default_socket_path(),
      std::size_t num_threads = 2);
  ~FsReaderServer();

  FsReaderServer(FsReaderServer const&) = delete;
  FsReaderServer& operator=(FsReaderServer const&) = delete;

  bool start();
  void wait();
  void stop();

  std::string const& socket_path() const noexcept {
    return socket_path_;
  }

  // Long requests send progress reports through progress before the
  // response is written to out_buf.
  static void dispatch_request(
      FsReaderServiceImpl& service,
      Payload& in_buf,
      Payload& out_buf,
      ProgressHandler const& progress);

 private:
  class Session;

  void start_accept();
  void schedule_worker_reap();
  void arm_reap_timer_locked(std::chrono::steady_clock::duration delay);

  FsReaderServiceImpl& service_;
  std::string socket_path_;
  std::size_t num_threads_;
  bool bound_ = false;
  std::atomic<bool> stopping_{false};

  boost::asio::io_context io_context_;
  Acceptor acceptor_;
  std::mutex timer_mutex_;
  boost::asio::steady_timer idle_reap_timer_;
  bool reap_timer_armed_ = false;
  std::vector<std::thread> worker_threads_;
};

} // namespace fission_daemon

#endif // FISSIONDAEMON_FSREADERSERVER_HPP_
