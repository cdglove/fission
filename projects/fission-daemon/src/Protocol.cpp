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
#include "fission_daemon/Protocol.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>

#include <boost/asio/buffer.hpp>
#include <boost/asio/error.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/write.hpp>
#include <boost/filesystem/operations.hpp>
#include <boost/filesystem/path.hpp>

namespace fission_daemon {

// Only returns a literal on some platforms; on Windows it builds the path.
// NOLINTNEXTLINE(modernize-use-string-view)
std::string default_socket_path() {
#ifdef _WIN32
  if(wchar_t const* program_data = _wgetenv(L"ProgramData");
     program_data && *program_data) {
    return (boost::filesystem::path(program_data) / "Fission" /
            "fission-daemon.sock")
        .string();
  }
  boost::system::error_code ec;
  auto tmp = boost::filesystem::temp_directory_path(ec);
  if(!ec && !tmp.empty()) {
    return (tmp / "fission-daemon.sock").string();
  }
  return "fission-daemon.sock";
#else
  // Use /tmp so a root daemon and a non-root UI process resolve the same
  // short path (avoiding per-user $TMPDIR differences on macOS and staying
  // well within sockaddr_un::sun_path's ~104-byte limit).
  return "/tmp/fission-daemon.sock";
#endif
}

bool write_frame(Socket& socket, Payload const& payload, boost::system::error_code& ec) {
  // Payload cannot grow past kMaxFrameSize, so the length always fits.
  auto const len = static_cast<std::uint32_t>(payload.size());
  std::array<boost::asio::const_buffer, 2> const buffers = {
      boost::asio::buffer(&len, sizeof(len)),
      payload.data(),
  };

  boost::asio::write(socket, buffers, ec);
  return !ec;
}

namespace {

// Replaces the contents of payload with the next frame. Synchronous reads
// can't time out, so this reads asynchronously and runs the socket's
// io_context for no longer than timeout.
bool read_frame(
    Socket& socket,
    Payload& payload,
    std::chrono::steady_clock::duration timeout,
    boost::system::error_code& ec) {
  payload.consume(payload.size());

  auto& io = static_cast<boost::asio::io_context&>(socket.get_executor().context());
  std::uint32_t len = 0;
  bool done = false;
  ec.clear();

  auto finish = [&](boost::system::error_code const& result) {
    ec = result;
    done = true;
  };

  boost::asio::async_read(
      socket,
      boost::asio::buffer(&len, sizeof(len)),
      [&](boost::system::error_code const& length_ec, std::size_t /*bytes*/) {
        if(length_ec) {
          finish(length_ec);
          return;
        }
        if(len > kMaxFrameSize) {
          finish(boost::asio::error::message_size);
          return;
        }
        boost::asio::async_read(
            socket,
            payload.prepare(len),
            [&](boost::system::error_code const& body_ec, std::size_t /*bytes*/) {
              if(!body_ec) {
                payload.commit(len);
              }
              finish(body_ec);
            });
      });

  io.restart();
  io.run_for(timeout);
  if(!done) {
    // Closing cancels the read, whose handler has to run before the
    // buffers it refers to go away.
    boost::system::error_code close_ec;
    socket.close(close_ec);
    io.restart();
    io.run();
    ec = boost::asio::error::timed_out;
  }
  return !ec;
}

} // namespace

bool read_response(
    Socket& socket,
    Payload& payload,
    std::chrono::steady_clock::duration idle_timeout,
    ProgressHandler const& on_progress,
    boost::system::error_code& ec) {
  while(read_frame(socket, payload, idle_timeout, ec)) {
    auto const kind = static_cast<ResponseKind>(payload.sbumpc());
    if(kind == ResponseKind::Final) {
      return true;
    }
    if(kind != ResponseKind::Progress) {
      ec = boost::system::errc::make_error_code(boost::system::errc::protocol_error);
      return false;
    }
    ProgressReport report;
    {
      boost::archive::binary_iarchive ia(payload, boost::archive::no_header);
      ia >> report;
    }
    if(on_progress) {
      on_progress(report);
    }
  }
  return false;
}

} // namespace fission_daemon
