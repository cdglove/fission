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
#ifndef FISSIONDAEMON_PROTOCOL_HPP_
#define FISSIONDAEMON_PROTOCOL_HPP_
#pragma once

#include <boost/archive/binary_iarchive.hpp>
#include <boost/archive/binary_oarchive.hpp>
#include <boost/asio/local/stream_protocol.hpp>
#include <boost/asio/streambuf.hpp>
#include <boost/assert.hpp>
#include <boost/serialization/split_member.hpp>
#include <boost/serialization/string.hpp>
#include <boost/serialization/vector.hpp>
#include <boost/serialization/wrapper.hpp>
#include <boost/system/error_code.hpp>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <functional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "daily/support/BoostSerialization.hpp"
#include "daily/utility/CompactOptional.hpp"

// The protocol fission-daemon and the application speak over a local domain
// socket.
//
// Every message is a frame: its length as a 32-bit integer in host byte
// order, which both ends share as they're on the same machine, then that
// many bytes of payload, at most kMaxFrameSize.
//
// A request's payload is its MethodId then the request, written with a
// Boost.Serialization binary archive. The daemon answers with any number of
// progress frames, then one final frame. Each response payload starts with
// its ResponseKind as a byte. A progress frame holds a ProgressReport, and the
// final frame a Status, followed by the response if the status is Ok. A
// connection can carry any number of requests, one after the other.
//
// There are three requests:
//
//   AppendToDatabaseRequest scans mount points into a database file.
//   RequestChangesSince reads what changed on mount points since a change id.
//   StatPaths reads the attributes of paths.
//
// Nothing is negotiated, and the archives have no headers, so both ends must
// be built from the same version of this file.

namespace fission_daemon {

using Socket = boost::asio::local::stream_protocol::socket;
using Endpoint = boost::asio::local::stream_protocol::endpoint;
using Acceptor = boost::asio::local::stream_protocol::acceptor;

// The largest payload a frame can carry.
inline constexpr std::uint32_t kMaxFrameSize = 64 * 1024 * 1024;

// Frame payload buffer. Archives read and write it in place, and it throws
// std::length_error rather than grow beyond kMaxFrameSize.
class Payload : public boost::asio::streambuf {
 public:
  Payload()
      : boost::asio::streambuf(kMaxFrameSize) {
  }
};

// Default local domain socket path shared by fission-daemon and UI clients.
std::string default_socket_path();

namespace detail {

// Boost.Serialization unconditionally writes enums as int, ignoring any
// user-provided serialize overload, so enum fields are wrapped in this to
// put them on the wire as their underlying type instead.
template <typename Enum>
class UnderlyingEnum
    : public boost::serialization::wrapper_traits<UnderlyingEnum<Enum> const> {
 public:
  explicit UnderlyingEnum(Enum& value)
      : value_(value) {
  }

  template <typename Archive>
  void save(Archive& ar, unsigned int /*version*/) const {
    auto const value = static_cast<std::underlying_type_t<Enum>>(value_);
    ar << value;
  }

  template <typename Archive>
  void load(Archive& ar, unsigned int /*version*/) const {
    std::underlying_type_t<Enum> value{};
    ar >> value;
    value_ = static_cast<Enum>(value);
  }

  BOOST_SERIALIZATION_SPLIT_MEMBER()

 private:
  Enum& value_;
};

} // namespace detail

// Returned const so it can bind to input archives, as with
// boost::serialization::make_nvp.
template <typename Enum>
// NOLINTNEXTLINE(readability-const-return-type)
detail::UnderlyingEnum<Enum> const as_underlying(Enum& value) {
  static_assert(std::is_enum_v<Enum>);
  return detail::UnderlyingEnum<Enum>(value);
}

// A value the daemon read, or nothing if it couldn't be read, such as the
// size of something that isn't a regular file.
using OptionalSize = daily::compact_optional_max<std::uint64_t>;
using OptionalTime = daily::compact_optional_max<std::time_t>;

// Which request a request payload holds. Each request type names its own as
// kMethod.
enum class MethodId : std::uint8_t {
  AppendToDatabase = 1,
  GetChangesSince = 2,
  GetStatForPaths = 3,
};

// Whether a request succeeded, and if not, why.
enum class StatusCode : std::uint8_t {
  Ok = 0,
  InvalidArgument = 1,
  NotFound = 2,
  Internal = 3,
  Unknown = 4,
};

// The outcome of a request, with a message for the log if it failed. Every
// final response starts with one.
class Status {
 public:
  Status() = default;
  Status(StatusCode code, std::string message)
      : code_(code)
      , message_(std::move(message)) {
  }

  static Status ok_status() {
    return {};
  }

  bool ok() const noexcept {
    return code_ == StatusCode::Ok;
  }

  StatusCode error_code() const noexcept {
    return code_;
  }

  std::string const& error_message() const noexcept {
    return message_;
  }

  template <typename Archive>
  void serialize(Archive& ar, unsigned int /*version*/) {
    ar& as_underlying(code_);
    ar & message_;
  }

 private:
  StatusCode code_ = StatusCode::Ok;
  std::string message_;
};

// Every response payload starts with one of these as a raw byte. A request
// can be answered with any number of progress reports before its final
// response, which lets the client tell a long request from a stuck one.
enum class ResponseKind : std::uint8_t {
  Progress = 0,
  Final = 1,
};

// How far a long request has got, sent while it runs.
struct ProgressReport {
  enum class Phase : std::uint8_t {
    Loading = 0,
    Scanning = 1,
    Saving = 2,
  };

  Phase phase = Phase::Scanning;
  // Records in the database so far.
  std::uint64_t records = 0;

  template <typename Archive>
  void serialize(Archive& ar, unsigned int /*version*/) {
    ar& as_underlying(phase);
    ar & records;
  }
};

using ProgressHandler = std::function<void(ProgressReport const&)>;

// What an AppendToDatabaseRequest wrote.
struct AppendToDatabaseResponse {
  std::uint64_t total_records = 0;
  std::uint64_t file_size_bytes = 0;
  std::uint64_t duration_ms = 0;
  std::uint64_t last_change_id = 0;

  template <typename Archive>
  void serialize(Archive& ar, unsigned int /*version*/) {
    ar & total_records;
    ar & file_size_bytes;
    ar & duration_ms;
    ar & last_change_id;
  }
};

// Loads the database file at database_path, scans each mount point into it,
// and writes it back, with a header saying where to start reading changes.
// The daemon runs as root, so the file is given to owner_uid and owner_gid,
// the application's user, if they aren't zero. Sends progress reports while
// it runs.
struct AppendToDatabaseRequest {
  using ResponseType = AppendToDatabaseResponse;
  static constexpr MethodId kMethod = MethodId::AppendToDatabase;

  std::vector<std::string> mount_points;
  // Directories below the mount points that the scans leave out, along with
  // everything in them, such as cloud storage folders on an internal volume.
  std::vector<std::string> excluded_paths;
  std::string database_path;
  std::uint32_t owner_uid = 0;
  std::uint32_t owner_gid = 0;

  template <typename Archive>
  void serialize(Archive& ar, unsigned int /*version*/) {
    ar & mount_points;
    ar & excluded_paths;
    ar & database_path;
    ar & owner_uid;
    ar & owner_gid;
  }
};

// Whether the changes since the requested id could be read. SinceTooOld
// means some are lost, because the system discarded them or replaced a
// volume's change history, so the database has to be scanned again.
struct ChangesSinceHeader {
  enum class ErrorCode : std::uint8_t {
    Ok = 0,
    SinceTooOld = 1,
  };

  ErrorCode error_code = ErrorCode::Ok;
  std::uint64_t server_first_change_id = 0;

  template <typename Archive>
  void serialize(Archive& ar, unsigned int /*version*/) {
    ar& as_underlying(error_code);
    ar & server_first_change_id;
  }
};

// Where the changes in a response end, which is where the next request for
// changes starts.
struct ChangesSinceFooter {
  std::uint64_t last_change_id = 0;
  // The change histories of the requested mount points, which
  // last_change_id is an id in.
  std::vector<std::string> history_ids;
  // The changes didn't fit in one response, so there are more after
  // last_change_id, to be asked for straight away.
  bool more = false;

  template <typename Archive>
  void serialize(Archive& ar, unsigned int /*version*/) {
    ar & last_change_id;
    ar & history_ids;
    ar & more;
  }
};

// A change to a file or directory. A rename has the old path as well as the
// new one. The attributes are those the request asked for, where they could
// be read.
struct ChangeRecord {
  enum class RecordChangeType : std::uint8_t {
    Create = 0,
    Modify = 1,
    Delete = 2,
    Rename = 3,
  };

  RecordChangeType change_type = RecordChangeType::Create;
  bool is_directory = false;
  std::string path;
  std::string old_path;
  OptionalSize size;
  OptionalTime created_date;
  OptionalTime modified_date;
  OptionalTime accessed_date;

  template <typename Archive>
  void serialize(Archive& ar, unsigned int /*version*/) {
    ar& as_underlying(change_type);
    ar & is_directory;
    ar & path;
    ar & old_path;
    ar & size;
    ar & created_date;
    ar & modified_date;
    ar & accessed_date;
  }
};

// The answer to RequestChangesSince.
struct ChangesSinceResponse {
  ChangesSinceHeader header;
  std::vector<ChangeRecord> changes;
  ChangesSinceFooter footer;

  template <typename Archive>
  void serialize(Archive& ar, unsigned int /*version*/) {
    ar & header;
    ar & changes;
    ar & footer;
  }
};

// Reads the changes to anything below the mount points after the change id
// since, with the attributes asked for. A since of 0 reads no changes, and
// only gives the current id, from which to start reading them.
struct RequestChangesSince {
  using ResponseType = ChangesSinceResponse;
  static constexpr MethodId kMethod = MethodId::GetChangesSince;

  std::vector<std::string> mount_points;
  // Directories below the mount points that aren't collected, as in
  // AppendToDatabaseRequest. Changes to anything in them aren't reported.
  std::vector<std::string> excluded_paths;
  std::uint64_t since = 0;
  // The change histories since is an id in. If a mount point's volume has a
  // history that isn't one of these, the changes since then are lost and the
  // response is SinceTooOld. Not checked if empty.
  std::vector<std::string> history_ids;
  bool include_file_size = false;
  bool include_file_created_date = false;
  bool include_file_modified_date = false;
  bool include_file_accessed_date = false;
  bool include_directory_size = false;
  bool include_directory_created_date = false;
  bool include_directory_modified_date = false;
  bool include_directory_accessed_date = false;

  template <typename Archive>
  void serialize(Archive& ar, unsigned int /*version*/) {
    ar & mount_points;
    ar & excluded_paths;
    ar & since;
    ar & history_ids;
    ar & include_file_size;
    ar & include_file_created_date;
    ar & include_file_modified_date;
    ar & include_file_accessed_date;
    ar & include_directory_size;
    ar & include_directory_created_date;
    ar & include_directory_modified_date;
    ar & include_directory_accessed_date;
  }
};

// The attributes of one path, where they could be read.
struct StatPathResult {
  std::string path;
  OptionalSize size;
  OptionalTime created_date;
  OptionalTime modified_date;
  OptionalTime accessed_date;

  template <typename Archive>
  void serialize(Archive& ar, unsigned int /*version*/) {
    ar & path;
    ar & size;
    ar & created_date;
    ar & modified_date;
    ar & accessed_date;
  }
};

// The answer to StatPaths, with a result for each path, in the same order.
struct StatPathsResponse {
  std::vector<StatPathResult> results;

  template <typename Archive>
  void serialize(Archive& ar, unsigned int /*version*/) {
    ar & results;
  }
};

// Reads the attributes asked for of each path. The application uses this for
// the attributes the database doesn't store, for the rows it's showing.
struct StatPaths {
  using ResponseType = StatPathsResponse;
  static constexpr MethodId kMethod = MethodId::GetStatForPaths;

  std::vector<std::string> paths;
  bool include_size = false;
  bool include_created_date = false;
  bool include_modified_date = false;
  bool include_accessed_date = false;

  template <typename Archive>
  void serialize(Archive& ar, unsigned int /*version*/) {
    ar & paths;
    ar & include_size;
    ar & include_created_date;
    ar & include_modified_date;
    ar & include_accessed_date;
  }
};

// Writes payload as one frame, returning false with ec set if it can't.
bool write_frame(Socket& socket, Payload const& payload, boost::system::error_code& ec);

// Reads frames until the final response, passing progress reports to
// on_progress, and leaves the final one in payload for deserialize_response.
// Fails with boost::asio::error::timed_out if a frame takes longer than
// idle_timeout to arrive, closing the socket. Runs the socket's io_context,
// which nothing else may be using.
bool read_response(
    Socket& socket,
    Payload& payload,
    std::chrono::steady_clock::duration idle_timeout,
    ProgressHandler const& on_progress,
    boost::system::error_code& ec);

// The serialize functions replace the contents of buffer. Archives write
// straight into the streambuf, so there is nothing to flush afterwards.
template <typename Request>
void serialize_request(Request const& request, Payload& buffer) {
  buffer.consume(buffer.size());
  boost::archive::binary_oarchive oa(buffer, boost::archive::no_header);
  MethodId method = Request::kMethod;
  oa << as_underlying(method) << request;
}

// Reads the method id up front so the caller can choose which request type to
// read. Consumes the bytes it reads from buffer.
class RequestReader {
 public:
  explicit RequestReader(Payload& buffer)
      : ia_(buffer, boost::archive::no_header)
      , method_(read_method(ia_)) {
  }

  MethodId method() const noexcept {
    return method_;
  }

  template <typename Request>
  void read(Request& request) {
    BOOST_ASSERT(Request::kMethod == method_);
    ia_ >> request;
  }

 private:
  // Reads what as_underlying writes: UnderlyingEnum is a wrapper, which Boost
  // writes as just the underlying value.
  static MethodId read_method(boost::archive::binary_iarchive& ia) {
    std::underlying_type_t<MethodId> id = 0;
    ia >> id;
    return static_cast<MethodId>(id);
  }

  boost::archive::binary_iarchive ia_;
  MethodId method_;
};

// The daemon's side: these replace the contents of buffer with a response
// payload, ready for write_frame. serialize_error_response is for a failure
// with no response to send.
inline void serialize_progress(ProgressReport const& report, Payload& buffer) {
  buffer.consume(buffer.size());
  buffer.sputc(static_cast<char>(ResponseKind::Progress));
  boost::archive::binary_oarchive oa(buffer, boost::archive::no_header);
  oa << report;
}

template <typename Response>
void serialize_response(Status const& status, Response const& response, Payload& buffer) {
  buffer.consume(buffer.size());
  buffer.sputc(static_cast<char>(ResponseKind::Final));
  boost::archive::binary_oarchive oa(buffer, boost::archive::no_header);
  oa << status;
  if(status.ok()) {
    oa << response;
  }
}

inline void serialize_error_response(Status const& status, Payload& buffer) {
  buffer.consume(buffer.size());
  buffer.sputc(static_cast<char>(ResponseKind::Final));
  boost::archive::binary_oarchive oa(buffer, boost::archive::no_header);
  oa << status;
}

// Reads the final response read_response leaves in buffer. Consumes the
// bytes it reads.
template <typename Response>
Status deserialize_response(Payload& buffer, Response& response) {
  boost::archive::binary_iarchive ia(buffer, boost::archive::no_header);
  Status status;
  ia >> status;
  if(status.ok()) {
    ia >> response;
  }
  return status;
}

} // namespace fission_daemon

#endif // FISSIONDAEMON_PROTOCOL_HPP_
