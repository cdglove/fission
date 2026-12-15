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
#include "DaemonClient.hpp"

#include <chrono>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <boost/asio/error.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/filesystem/operations.hpp>
#include <boost/filesystem/path.hpp>
#include <boost/scope_exit.hpp>
#include <boost/system/error_code.hpp>

#ifndef _WIN32
#  include <unistd.h>
#endif

#include "fission/ui/DatabaseOperator.hpp"
#include "fission/ui/Utility.hpp"
#include "fission_daemon/Protocol.hpp"
#include "fsdb/SynchronisedDatabase.hpp"

namespace fission_daemon {

namespace {
// The longest the daemon can go without sending anything before it's taken
// to be stuck. Long requests report progress well within this.
constexpr auto kIdleTimeout = std::chrono::seconds(60);

char const* describe(ProgressReport::Phase phase) {
  switch(phase) {
    case ProgressReport::Phase::Loading:
      return "loading";
    case ProgressReport::Phase::Scanning:
      return "scanning";
    case ProgressReport::Phase::Saving:
      return "saving";
  }
  return "unknown";
}
} // namespace

struct FissionClient::ConnectionPool {
  // Reads run the io_context to time out, so each connection has its own.
  struct Connection {
    boost::asio::io_context io_context;
    Socket socket{io_context};
  };

  explicit ConnectionPool(std::string path)
      : socket_path(std::move(path)) {
  }

  ~ConnectionPool() {
    std::scoped_lock const lock(mutex);
    boost::system::error_code ec;
    for(auto& connection : idle_connections) {
      if(connection->socket.is_open()) {
        connection->socket.close(ec);
      }
    }
  }

  std::unique_ptr<Connection> connect_new() const {
    auto connection = std::make_unique<Connection>();
    boost::system::error_code ec;
    Endpoint const endpoint(socket_path);
    connection->socket.connect(endpoint, ec);
    if(ec) {
      FISSION_THROW_EXCEPTION(std::runtime_error)
          << "Failed to connect to daemon on " << socket_path << ": "
          << ec.message();
    }
    return connection;
  }

  std::unique_ptr<Connection> acquire_connection(bool& reused) {
    {
      std::scoped_lock const lock(mutex);
      while(!idle_connections.empty()) {
        auto connection = std::move(idle_connections.back());
        idle_connections.pop_back();
        if(connection->socket.is_open()) {
          reused = true;
          return connection;
        }
      }
    }
    reused = false;
    return connect_new();
  }

  void release_connection(std::unique_ptr<Connection> connection) {
    if(!connection->socket.is_open()) {
      return;
    }
    std::scoped_lock lock(mutex);
    idle_connections.push_back(std::move(connection));
  }

  void invoke_raw(
      Payload const& request_payload,
      Payload& response_payload,
      ProgressHandler const& on_progress) {
    bool reused = false;
    auto connection = acquire_connection(reused);

    std::optional<ProgressReport> last_progress;
    auto track_progress = [&](ProgressReport const& report) {
      last_progress = report;
      if(on_progress) {
        on_progress(report);
      }
    };

    auto const exchange = [&](boost::system::error_code& ec) {
      return write_frame(connection->socket, request_payload, ec) &&
             read_response(
                 connection->socket,
                 response_payload,
                 kIdleTimeout,
                 track_progress,
                 ec);
    };

    boost::system::error_code ec;
    if(!exchange(ec)) {
      boost::system::error_code close_ec;
      connection->socket.close(close_ec);
      // A reused connection may have been closed by the daemon while idle,
      // so the request is tried once more on a new one. Not if the daemon
      // answered or went quiet, as it may be acting on the request.
      if(reused && !last_progress && ec != boost::asio::error::timed_out) {
        connection = connect_new();
        ec.clear();
        if(!exchange(ec)) {
          connection->socket.close(close_ec);
        }
      }
    }

    if(ec == boost::asio::error::timed_out) {
      std::string activity;
      if(last_progress) {
        activity = std::string(" while ") + describe(last_progress->phase) +
                   " (" + std::to_string(last_progress->records) + " records)";
      }
      FISSION_THROW_EXCEPTION(std::runtime_error)
          << "Daemon on " << socket_path << " stopped responding" << activity;
    }
    if(ec) {
      FISSION_THROW_EXCEPTION(std::runtime_error)
          << "Failed communicating with daemon on " << socket_path << ": "
          << ec.message();
    }

    release_connection(std::move(connection));
  }

  template <typename Request>
  Request::ResponseType call(
      Request const& request,
      std::string_view op_name,
      ProgressHandler const& on_progress = {}) {
    Payload request_payload;
    serialize_request(request, request_payload);
    Payload response_payload;
    invoke_raw(request_payload, response_payload, on_progress);

    typename Request::ResponseType response;
    Status const status = deserialize_response(response_payload, response);
    if(!status.ok()) {
      FISSION_THROW_EXCEPTION(std::runtime_error)
          << "Daemon failed to " << op_name << ": " << status.error_message();
    }
    return response;
  }

  std::string socket_path;
  std::mutex mutex;
  std::vector<std::unique_ptr<Connection>> idle_connections;
};

FissionClient::FissionClient(std::string socket_path)
    : pool_(std::make_unique<ConnectionPool>(std::move(socket_path))) {
}

FissionClient::~FissionClient() = default;
FissionClient::FissionClient(FissionClient&&) noexcept = default;
FissionClient& FissionClient::operator=(FissionClient&&) noexcept = default;

DatabaseFileHeader FissionClient::append_mount_points(
    std::vector<std::string> const& paths,
    std::vector<std::string> const& excluded_paths,
    fsdb::SynchronisedDatabase& database,
    std::string const& database_file_path,
    ProgressHandler const& on_progress) {
  boost::filesystem::path const db_path = boost::filesystem::absolute(
      database_file_path);

  AppendToDatabaseRequest request;
  request.mount_points = paths;
  request.excluded_paths = excluded_paths;
  request.database_path = db_path.string();
#ifndef _WIN32
  request.owner_uid = ::geteuid();
  request.owner_gid = ::getegid();
#endif

  pool_->call(request, "append paths", on_progress);

  auto writer = database.writer();
  return read_database_file(db_path.string(), *writer);
}

DatabaseFileHeader FissionClient::append_mount_point(
    std::string_view path,
    fsdb::SynchronisedDatabase& database,
    std::string const& database_file_path,
    ProgressHandler const& on_progress) {
  return append_mount_points(
      std::vector<std::string>{std::string(path)},
      {},
      database,
      database_file_path,
      on_progress);
}

void FissionClient::scan_path(
    std::string const& path,
    std::vector<std::string> const& excluded_paths,
    fsdb::Database& contents) const {
  // The daemon appends to a database file, so it's given one holding the
  // empty database, which has the columns it should read. It's the
  // application's own temporary file, which the daemon gives back to its user.
  boost::filesystem::path const file = boost::filesystem::temp_directory_path() /
                                       boost::filesystem::unique_path(
                                           "fission-scan-%%%%-%%%%.db");
  BOOST_SCOPE_EXIT(&file) {
    boost::system::error_code ec;
    boost::filesystem::remove(file, ec);
  };

  write_database_file(file.string(), DatabaseFileHeader(), contents);

  AppendToDatabaseRequest request;
  request.mount_points = {path};
  request.excluded_paths = excluded_paths;
  request.database_path = file.string();
#ifndef _WIN32
  request.owner_uid = ::geteuid();
  request.owner_gid = ::getegid();
#endif
  pool_->call(request, "scan path");

  read_database_file(file.string(), contents);
}

ChangesSinceResponse FissionClient::get_changes_since(
    RequestChangesSince const& request) const {
  return pool_->call(request, "get changes since");
}

void FissionClient::get_stat_for_paths(
    std::vector<fsdb::Path> const& paths,
    std::vector<fsdb::RecordProperties>& results,
    fsdb::PathStatOptions const& options) const {
  StatPaths request;
  request.paths.reserve(paths.size());
  for(auto&& path : paths) {
    request.paths.push_back(path.string());
  }

  request.include_size = options.size();
  request.include_created_date = options.created_date();
  request.include_modified_date = options.modified_date();
  request.include_accessed_date = options.accessed_date();

  StatPathsResponse const response = pool_->call(request, "get stat for paths");

  results.clear();
  results.reserve(response.results.size());
  for(auto const& res : response.results) {
    fsdb::RecordProperties props("");
    props.size(res.size);
    props.created(res.created_date);
    props.modified(res.modified_date);
    props.accessed(res.accessed_date);
    results.push_back(props);
  }
}

std::vector<fsdb::RecordProperties> FissionClient::get_stat_for_paths(
    std::vector<fsdb::Path> const& paths,
    fsdb::PathStatOptions const& options) const {
  std::vector<fsdb::RecordProperties> results;
  get_stat_for_paths(paths, results, options);
  return results;
}

fsdb::RecordProperties FissionClient::get_stat_for_path(
    fsdb::Path const& path,
    fsdb::PathStatOptions const& options) const {
  std::vector<fsdb::RecordProperties> results;
  get_stat_for_paths({path}, results, options);
  if(results.empty()) {
    FISSION_THROW_EXCEPTION(std::runtime_error)
        << "Daemon failed to get stat for path: " << path;
  }
  return results.front();
}

} // namespace fission_daemon
