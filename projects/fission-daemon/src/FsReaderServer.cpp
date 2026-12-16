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
#include "FsReaderServer.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#  include "win32/SocketSecurity.hpp"
#else
#  include <sys/stat.h>
#endif

#include <boost/asio/buffer.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/socket_base.hpp>
#include <boost/asio/write.hpp>
#include <boost/filesystem/operations.hpp>
#include <boost/filesystem/path.hpp>
#include <boost/system/error_code.hpp>

#include "absl/log/log.h"
#include "fission_daemon/Protocol.hpp"

namespace fission_daemon {

class FsReaderServer::Session
    : public std::enable_shared_from_this<FsReaderServer::Session> {
 public:
  Session(FsReaderServer& server, Socket socket)
      : server_(server)
      , socket_(std::move(socket)) {
  }

  void start() {
    read_header();
  }

 private:
  void read_header() {
    auto const self = shared_from_this();
    boost::asio::async_read(
        socket_,
        boost::asio::buffer(&in_length_, sizeof(in_length_)),
        [this, self](boost::system::error_code ec, std::size_t /*bytes*/) {
          if(ec) {
            return;
          }

          if(in_length_ > kMaxFrameSize) {
            boost::system::error_code close_ec;
            socket_.close(close_ec);
            return;
          }

          read_body(in_length_);
        });
  }

  void read_body(std::uint32_t len) {
    in_buf_.consume(in_buf_.size());
    auto const self = shared_from_this();
    boost::asio::async_read(
        socket_,
        in_buf_.prepare(len),
        [this, self, len](boost::system::error_code ec, std::size_t /*bytes*/) {
          if(ec) {
            return;
          }
          in_buf_.commit(len);
          handle_request();
        });
  }

  void handle_request() {
    // Nothing else uses the socket while a request is handled, so progress
    // is written synchronously. Failing to write means the client has gone,
    // and throwing abandons the request.
    auto const send_progress = [this](ProgressReport const& report) {
      serialize_progress(report, progress_buf_);
      boost::system::error_code ec;
      if(!write_frame(socket_, progress_buf_, ec)) {
        throw std::runtime_error("Failed to send progress: " + ec.message());
      }
    };
    FsReaderServer::dispatch_request(
        server_.service_,
        in_buf_,
        out_buf_,
        send_progress);
    server_.schedule_worker_reap();

    out_length_ = static_cast<std::uint32_t>(out_buf_.size());
    std::array<boost::asio::const_buffer, 2> const buffers = {
        boost::asio::buffer(&out_length_, sizeof(out_length_)),
        out_buf_.data(),
    };

    auto const self = shared_from_this();
    boost::asio::async_write(
        socket_,
        buffers,
        [this, self](boost::system::error_code ec, std::size_t /*bytes*/) {
          if(ec) {
            return;
          }
          read_header();
        });
  }

  FsReaderServer& server_;
  Socket socket_;
  // Frames start with their length. Client and daemon always run on the same
  // machine, so it's sent as it's laid out in memory.
  std::uint32_t in_length_ = 0;
  Payload in_buf_;
  std::uint32_t out_length_ = 0;
  Payload out_buf_;
  Payload progress_buf_;
};

FsReaderServer::FsReaderServer(
    FsReaderServiceImpl& service,
    std::string socket_path,
    std::size_t num_threads)
    : service_(service)
    , socket_path_(std::move(socket_path))
    , num_threads_(num_threads > 0 ? num_threads : 1)
    , acceptor_(io_context_)
    , idle_reap_timer_(io_context_) {
}

// A throw while shutting down ends the program.
// NOLINTNEXTLINE(bugprone-exception-escape)
FsReaderServer::~FsReaderServer() {
  stop();
}

bool FsReaderServer::start() {
  if(socket_path_.empty()) {
    LOG(ERROR) << "Socket path must not be empty";
    return false;
  }

  boost::system::error_code ec;
  boost::filesystem::path const fs_path(socket_path_);
  if(fs_path.has_parent_path()) {
#ifdef _WIN32
    if(!prepare_socket_directory(fs_path.parent_path())) {
      return false;
    }
#else
    boost::filesystem::create_directories(fs_path.parent_path(), ec);
#endif
  }

  Endpoint const endpoint(socket_path_);

  if(boost::filesystem::exists(fs_path, ec)) {
    // Probe whether an existing daemon instance is actively listening.
    boost::asio::io_context probe_io;
    Socket probe(probe_io);
    probe.connect(endpoint, ec);
    if(!ec) {
      probe.close(ec);
      LOG(ERROR) << "Another fission-daemon instance is already listening on "
                 << socket_path_;
      return false;
    }
    // Stale socket file from a previous run; remove it before binding.
    boost::filesystem::remove(fs_path, ec);
  }

  acceptor_.open(endpoint.protocol(), ec);
  if(ec) {
    LOG(ERROR) << "Failed to open local socket acceptor: " << ec.message();
    return false;
  }

  acceptor_.bind(endpoint, ec);
  if(ec) {
    LOG(ERROR) << "Failed to bind to " << socket_path_ << ": " << ec.message();
    return false;
  }
  bound_ = true;

  // Allow unprivileged UI clients to connect when the daemon runs as root or
  // SYSTEM.
#ifdef _WIN32
  if(!set_socket_access(fs_path)) {
    LOG(WARNING) << "Other users may not be able to connect to " << socket_path_;
  }
#else
  if(::chmod(socket_path_.c_str(), 0666) != 0) {
    LOG(WARNING) << "Failed to chmod " << socket_path_;
  }
#endif

  acceptor_.listen(boost::asio::socket_base::max_listen_connections, ec);
  if(ec) {
    LOG(ERROR) << "Failed to listen on " << socket_path_ << ": " << ec.message();
    boost::filesystem::remove(fs_path, ec);
    bound_ = false;
    return false;
  }

  stopping_.store(false);
  io_context_.restart();
  start_accept();

  worker_threads_.reserve(num_threads_);
  for(std::size_t i = 0; i < num_threads_; ++i) {
    worker_threads_.emplace_back([this] { io_context_.run(); });
  }
  return true;
}

void FsReaderServer::wait() {
  for(auto& t : worker_threads_) {
    if(t.joinable()) {
      t.join();
    }
  }
  worker_threads_.clear();
}

void FsReaderServer::stop() {
  stopping_.store(true);
  {
    std::scoped_lock const lock(timer_mutex_);
    reap_timer_armed_ = false;
    idle_reap_timer_.cancel();
  }
  io_context_.stop();
  wait();

  boost::system::error_code ec;
  if(acceptor_.is_open()) {
    acceptor_.close(ec);
  }

  if(bound_) {
    boost::filesystem::remove(socket_path_, ec);
    bound_ = false;
  }
}

void FsReaderServer::start_accept() {
  acceptor_.async_accept([this](boost::system::error_code ec, Socket socket) {
    if(!ec && !stopping_.load()) {
      std::make_shared<Session>(*this, std::move(socket))->start();
    }
    if(!stopping_.load() && acceptor_.is_open()) {
      start_accept();
    }
  });
}

void FsReaderServer::schedule_worker_reap() {
  if(stopping_.load() || !service_.has_workers()) {
    return;
  }
  std::scoped_lock const lock(timer_mutex_);
  if(reap_timer_armed_ || stopping_.load()) {
    return;
  }
  arm_reap_timer_locked(std::chrono::seconds(30));
}

void FsReaderServer::arm_reap_timer_locked(
    std::chrono::steady_clock::duration delay) {
  constexpr auto kWorkerIdleTimeout = std::chrono::seconds(30);
  reap_timer_armed_ = true;
  idle_reap_timer_.expires_after(delay);
  idle_reap_timer_.async_wait(
      [this, kWorkerIdleTimeout](boost::system::error_code ec) {
        if(ec || stopping_.load()) {
          std::scoped_lock const lock(timer_mutex_);
          reap_timer_armed_ = false;
          return;
        }
        auto const next_delay = service_.reap_idle_workers(kWorkerIdleTimeout);
        std::scoped_lock const lock(timer_mutex_);
        if(next_delay && !stopping_.load()) {
          arm_reap_timer_locked(*next_delay);
        }
        else {
          reap_timer_armed_ = false;
        }
      });
}

void FsReaderServer::dispatch_request(
    FsReaderServiceImpl& service,
    Payload& in_buf,
    Payload& out_buf,
    ProgressHandler const& progress) {
  try {
    RequestReader reader(in_buf);

    switch(reader.method()) {
      case MethodId::AppendToDatabase: {
        AppendToDatabaseRequest request;
        reader.read(request);
        AppendToDatabaseResponse response;
        Status status = service.append_to_database(request, response, progress);
        serialize_response(status, response, out_buf);
        return;
      }
      case MethodId::GetChangesSince: {
        RequestChangesSince request;
        reader.read(request);
        ChangesSinceResponse response;
        Status status = service.get_changes_since(request, response);
        serialize_response(status, response, out_buf);
        return;
      }
      case MethodId::GetStatForPaths: {
        StatPaths request;
        reader.read(request);
        StatPathsResponse response;
        Status status = service.get_stat_for_paths(request, response);
        serialize_response(status, response, out_buf);
        return;
      }
    }

    serialize_error_response(
        Status(StatusCode::InvalidArgument, "Unknown RPC method ID"),
        out_buf);
  }
  catch(std::exception const& ex) {
    LOG(ERROR) << "RPC dispatch exception: " << ex.what();
    serialize_error_response(Status(StatusCode::Internal, ex.what()), out_buf);
  }
}

} // namespace fission_daemon
