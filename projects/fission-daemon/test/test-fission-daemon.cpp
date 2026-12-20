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
// NOLINTNEXTLINE(bugprone-macro-parentheses): Boost.Test turns it into the name
#define BOOST_TEST_MODULE fission - daemon
#include <boost/test/unit_test.hpp>

#include <algorithm>
#include <boost/archive/binary_oarchive.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/filesystem/directory.hpp>
#include <boost/filesystem/operations.hpp>
#include <boost/filesystem/path.hpp>
#include <boost/iostreams/device/file.hpp>
#include <boost/iostreams/stream.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX 1
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN 1
#  endif
#  include <windows.h>
#endif

#include "EventPage.hpp"
#include "FsReaderServer.hpp"
#include "FsReaderServiceImpl.hpp"
#include "absl/log/globals.h"
#include "absl/log/initialize.h"
#include "fission_daemon/DatabaseFile.hpp"
#include "fission_daemon/FsChangeReader.hpp"
#include "fission_daemon/Protocol.hpp"
#include "fsdb/BulkRecordAdder.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Path.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/RecordCollector.hpp"

namespace {

struct QuietLogging {
  QuietLogging() {
    absl::InitializeLog();
    absl::SetStderrThreshold(absl::LogSeverityAtLeast::kInfinity);
  }
};

BOOST_TEST_GLOBAL_FIXTURE(QuietLogging);

// macOS (FSEvents), Windows NTFS (USN journal, when running with volume
// access), and Linux (fanotify, when running with CAP_SYS_ADMIN) have a change
// history reader. Elsewhere, or without privileges, the daemon reports no
// changes and databases are updated by scanning.
bool has_change_history() {
#ifdef __APPLE__
  return true;
#elif defined(_WIN32) || defined(__linux__)
  static bool const available =
      !fission_daemon::FsChangeReader()
           .history_ids({boost::filesystem::temp_directory_path().string()})
           .empty();
  return available;
#else
  return false;
#endif
}

boost::test_tools::assertion_result require_change_history(boost::unit_test::test_unit_id) {
  return has_change_history();
}

struct ScopedTempDir {
  boost::filesystem::path dir;
  boost::filesystem::path socket_path;

  ScopedTempDir() {
    dir = boost::filesystem::temp_directory_path() /
          boost::filesystem::unique_path("fission-daemon-test-%%%%-%%%%");
    boost::filesystem::create_directories(dir);
    boost::system::error_code ec;
    auto const canonical_dir = boost::filesystem::canonical(dir, ec);
    if(!ec) {
      dir = canonical_dir;
    }
#ifdef _WIN32
    socket_path = dir / "d.sock";
#else
    // Keep sun_path short (< 104 bytes on macOS).
    socket_path = boost::filesystem::path("/tmp") /
                  boost::filesystem::unique_path("fission-test-%%%%-%%%%.sock");
#endif
  }

  ~ScopedTempDir() {
    boost::system::error_code ec;
    boost::filesystem::remove(socket_path, ec);
    boost::filesystem::remove_all(dir, ec);
  }
};

template <typename Request>
fission_daemon::Status call_rpc(
    fission_daemon::Socket& socket,
    Request const& request,
    typename Request::ResponseType& response,
    std::vector<fission_daemon::ProgressReport>* progress = nullptr) {
  fission_daemon::Payload req_bytes;
  fission_daemon::serialize_request(request, req_bytes);
  boost::system::error_code ec;
  BOOST_REQUIRE(fission_daemon::write_frame(socket, req_bytes, ec));

  fission_daemon::Payload resp_bytes;
  BOOST_REQUIRE_MESSAGE(
      fission_daemon::read_response(
          socket,
          resp_bytes,
          std::chrono::seconds(30),
          [&](fission_daemon::ProgressReport const& report) {
            if(progress) {
              progress->push_back(report);
            }
          },
          ec),
      ec.message());
  return fission_daemon::deserialize_response(resp_bytes, response);
}

} // namespace

BOOST_AUTO_TEST_CASE(stat_paths_and_connection_reuse) {
  ScopedTempDir const temp;
  boost::filesystem::path const file_a = temp.dir / "alpha.txt";
  boost::filesystem::path const file_b = temp.dir / "beta.txt";
  {
    std::ofstream out_a(file_a.string(), std::ios::binary);
    out_a << "hello";
    std::ofstream out_b(file_b.string(), std::ios::binary);
    out_b << "world12345";
  }

  fission_daemon::FsReaderServiceImpl service;
  fission_daemon::FsReaderServer server(service, temp.socket_path.string());
  BOOST_REQUIRE(server.start());

  boost::asio::io_context io;
  fission_daemon::Socket socket(io);
  socket.connect(fission_daemon::Endpoint(server.socket_path()));

  fission_daemon::StatPaths req;
  req.paths = {file_a.string(), file_b.string()};
  req.include_size = true;
  req.include_modified_date = true;

  // Send two sequential RPCs over the same persistent socket.
  for(int i = 0; i < 2; ++i) {
    fission_daemon::StatPathsResponse resp;
    fission_daemon::Status const status = call_rpc(socket, req, resp);
    BOOST_REQUIRE(status.ok());
    BOOST_REQUIRE_EQUAL(resp.results.size(), 2u);
    BOOST_CHECK_EQUAL(resp.results[0].path, file_a.string());
    BOOST_CHECK_EQUAL(resp.results[0].size, 5u);
    BOOST_CHECK_EQUAL(resp.results[1].path, file_b.string());
    BOOST_CHECK_EQUAL(resp.results[1].size, 10u);
  }

  server.stop();
  BOOST_CHECK(!boost::filesystem::exists(temp.socket_path));
}

BOOST_AUTO_TEST_CASE(change_record_keeps_missing_values_across_the_wire) {
  fission_daemon::ChangeRecord sent;
  sent.path = "/tmp/fission-daemon.sock";
  sent.modified_date = -86400; // Before the epoch.
  sent.accessed_date = 0;

  std::stringstream wire;
  {
    boost::archive::binary_oarchive out(wire);
    out << sent;
  }
  fission_daemon::ChangeRecord received;
  {
    boost::archive::binary_iarchive in(wire);
    in >> received;
  }

  BOOST_CHECK_EQUAL(received.path, sent.path);
  BOOST_CHECK(!received.size.has_value());
  BOOST_CHECK(!received.created_date.has_value());
  BOOST_REQUIRE(received.modified_date.has_value());
  BOOST_CHECK_EQUAL(*received.modified_date, -86400);
  BOOST_REQUIRE(received.accessed_date.has_value());
  BOOST_CHECK_EQUAL(*received.accessed_date, 0);
}

BOOST_AUTO_TEST_CASE(stat_paths_without_a_size_report_it_missing) {
  ScopedTempDir const temp;
  fission_daemon::FsReaderServiceImpl service;
  fission_daemon::FsReaderServer server(service, temp.socket_path.string());
  BOOST_REQUIRE(server.start());

  boost::asio::io_context io;
  fission_daemon::Socket socket(io);
  socket.connect(fission_daemon::Endpoint(server.socket_path()));

  // Neither a socket nor a directory has a file size to report.
  fission_daemon::StatPaths req;
  req.paths = {temp.socket_path.string(), temp.dir.string()};
  req.include_size = true;
  fission_daemon::StatPathsResponse resp;
  BOOST_REQUIRE(call_rpc(socket, req, resp).ok());
  BOOST_REQUIRE_EQUAL(resp.results.size(), 2u);
  for(auto const& result : resp.results) {
    BOOST_TEST_INFO(result.path);
    BOOST_CHECK(!result.size.has_value());
  }

  server.stop();
}

BOOST_AUTO_TEST_CASE(stale_socket_recovery_and_live_daemon_collision) {
  ScopedTempDir const temp;
  {
    // Simulate a stale file left behind at the socket path.
    std::ofstream stale(temp.socket_path.string());
    stale << "stale";
  }
  BOOST_REQUIRE(boost::filesystem::exists(temp.socket_path));

  fission_daemon::FsReaderServiceImpl service;
  fission_daemon::FsReaderServer server1(service, temp.socket_path.string());
  BOOST_REQUIRE(server1.start());

  // Starting a second server on the same active socket path must fail without
  // breaking the running server.
  fission_daemon::FsReaderServer server2(service, temp.socket_path.string());
  BOOST_CHECK(!server2.start());

  boost::asio::io_context io;
  fission_daemon::Socket socket(io);
  socket.connect(fission_daemon::Endpoint(server1.socket_path()));

  fission_daemon::StatPaths const req;
  fission_daemon::StatPathsResponse resp;
  fission_daemon::Status status = call_rpc(socket, req, resp);
  BOOST_CHECK(status.ok());

  server1.stop();
}

BOOST_AUTO_TEST_CASE(database_file_roundtrip) {
  ScopedTempDir const temp;
  std::string const db_file = (temp.dir / "test.db").string();

  fission_daemon::DatabaseFileHeader header;
  header.last_change_id = 1234;
  header.mount_points = {"/", "/Volumes/Data"};
  header.history_ids = {"history-a", "history-b"};
  header.excluded_paths = {"/Users/someone/Library/Mobile Documents"};
  fission_daemon::write_database_file(db_file, header, fsdb::Database());
  // Overwriting replaces the file.
  header.last_change_id = 5678;
  fission_daemon::write_database_file(db_file, header, fsdb::Database());

  fsdb::Database loaded;
  auto const loaded_header = fission_daemon::read_database_file(db_file, loaded);
  BOOST_CHECK_EQUAL(loaded_header.last_change_id, 5678u);
  BOOST_CHECK(loaded_header.mount_points == header.mount_points);
  BOOST_CHECK(loaded_header.history_ids == header.history_ids);
  BOOST_CHECK(loaded_header.excluded_paths == header.excluded_paths);

  // Only the database file is left behind.
  std::size_t files = 0;
  for(auto&& entry : boost::filesystem::directory_iterator(temp.dir)) {
    BOOST_CHECK_EQUAL(entry.path().filename().string(), "test.db");
    ++files;
  }
  BOOST_CHECK_EQUAL(files, 1u);
}

BOOST_AUTO_TEST_CASE(database_file_rejects_database_without_header) {
  ScopedTempDir const temp;
  std::string const db_file = (temp.dir / "test.db").string();
  {
    using boost::iostreams::file_sink;
    using boost::iostreams::stream;
    file_sink sink(db_file, BOOST_IOS::out | BOOST_IOS::binary | BOOST_IOS::trunc);
    stream<file_sink> outs(sink);
    boost::archive::binary_oarchive oa(outs);
    oa << fsdb::Database();
  }

  fsdb::Database loaded;
  BOOST_CHECK_THROW(
      fission_daemon::read_database_file(db_file, loaded),
      std::exception);
}

BOOST_AUTO_TEST_CASE(read_response_times_out_without_frames) {
  // A listening socket rather than connect_pair, which Windows' Unix domain
  // sockets don't support.
  ScopedTempDir const temp;
  boost::asio::io_context io;
  // No SO_REUSEADDR, as in FsReaderServer. With it, Windows refuses to bind
  // a Unix domain socket.
  fission_daemon::Acceptor acceptor(
      io,
      fission_daemon::Endpoint(temp.socket_path.string()),
      /*reuse_addr=*/false);
  fission_daemon::Socket client(io);
  client.connect(fission_daemon::Endpoint(temp.socket_path.string()));
  fission_daemon::Socket server = acceptor.accept();

  // A progress report resets the timeout, but the response never follows.
  fission_daemon::Payload progress;
  fission_daemon::serialize_progress({}, progress);
  boost::system::error_code ec;
  BOOST_REQUIRE(fission_daemon::write_frame(server, progress, ec));

  int reports = 0;
  fission_daemon::Payload response;
  BOOST_CHECK(!fission_daemon::read_response(
      client,
      response,
      std::chrono::milliseconds(50),
      [&](fission_daemon::ProgressReport const&) { ++reports; },
      ec));
  BOOST_CHECK(ec == boost::asio::error::timed_out);
  BOOST_CHECK_EQUAL(reports, 1);
  BOOST_CHECK(!client.is_open());
}

BOOST_AUTO_TEST_CASE(append_to_database_roundtrip_and_errors) {
  ScopedTempDir const temp;
  boost::filesystem::path const scan_root = temp.dir / "root";
  boost::filesystem::create_directories(scan_root / "subdir");
  {
    std::ofstream f1((scan_root / "file1.txt").string());
    f1 << "abc";
    std::ofstream f2((scan_root / "subdir" / "file2.txt").string());
    f2 << "defgh";
  }

  boost::filesystem::path const db_file = temp.dir / "test.db";
  fission_daemon::write_database_file(db_file.string(), {}, fsdb::Database());

  fission_daemon::FsReaderServiceImpl service;
  fission_daemon::FsReaderServer server(service, temp.socket_path.string());
  BOOST_REQUIRE(server.start());

  boost::asio::io_context io;
  fission_daemon::Socket socket(io);
  socket.connect(fission_daemon::Endpoint(server.socket_path()));

  // 1. Missing database_path returns InvalidArgument.
  {
    fission_daemon::AppendToDatabaseRequest bad_req;
    fission_daemon::AppendToDatabaseResponse bad_resp;
    fission_daemon::Status status = call_rpc(socket, bad_req, bad_resp);
    BOOST_CHECK(!status.ok());
    BOOST_CHECK(status.error_code() == fission_daemon::StatusCode::InvalidArgument);
  }

  // 2. Valid AppendToDatabase request populates and serializes the database.
  {
    fission_daemon::AppendToDatabaseRequest req;
    req.mount_points = {scan_root.string()};
    req.database_path = db_file.string();

    fission_daemon::AppendToDatabaseResponse resp;
    std::vector<fission_daemon::ProgressReport> progress;
    fission_daemon::Status const status = call_rpc(socket, req, resp, &progress);
    BOOST_REQUIRE_MESSAGE(status.ok(), status.error_message());
    using Phase = fission_daemon::ProgressReport::Phase;
    BOOST_REQUIRE_GE(progress.size(), 3u);
    BOOST_CHECK(progress.front().phase == Phase::Loading);
    BOOST_CHECK(progress[1].phase == Phase::Scanning);
    BOOST_CHECK(progress.back().phase == Phase::Saving);
    BOOST_CHECK_EQUAL(progress.back().records, resp.total_records);
    BOOST_CHECK_GE(resp.total_records, 3u);
    BOOST_CHECK_GT(resp.file_size_bytes, 0u);
    if(has_change_history()) {
      BOOST_CHECK_GT(resp.last_change_id, 0u);
    }

    fsdb::Database loaded_db;
    auto const header = fission_daemon::read_database_file(db_file.string(), loaded_db);
    BOOST_CHECK_EQUAL(loaded_db.record_count(), resp.total_records);
    BOOST_CHECK_EQUAL(header.last_change_id, resp.last_change_id);
    BOOST_CHECK(header.mount_points == req.mount_points);
    // The history last_change_id is in.
    BOOST_CHECK_EQUAL(header.history_ids.size(), has_change_history() ? 1u : 0u);
  }

  server.stop();
}

BOOST_AUTO_TEST_CASE(
    append_to_database_keeps_replaced_history,
    *boost::unit_test::precondition(require_change_history)) {
  ScopedTempDir temp;
  boost::filesystem::create_directories(temp.dir / "old");
  boost::filesystem::create_directories(temp.dir / "new");
  boost::filesystem::path const db_file = temp.dir / "test.db";
  fission_daemon::FsReaderServiceImpl service;
  auto const append = [&](fission_daemon::DatabaseFileHeader const& header) {
    fission_daemon::write_database_file(db_file.string(), header, fsdb::Database());
    fission_daemon::AppendToDatabaseRequest req;
    req.mount_points = {(temp.dir / "new").string()};
    req.database_path = db_file.string();
    fission_daemon::AppendToDatabaseResponse resp;
    auto status = service.append_to_database(req, resp, [](auto const&) {});
    BOOST_REQUIRE_MESSAGE(status.ok(), status.error_message());
    fsdb::Database loaded;
    return fission_daemon::read_database_file(db_file.string(), loaded);
  };

  fission_daemon::DatabaseFileHeader header;
  header.last_change_id = 1;
  header.mount_points = {(temp.dir / "old").string()};

  // Unknown histories become the current one, which "new" shares.
  auto const current = append(header).history_ids;
  BOOST_REQUIRE_EQUAL(current.size(), 1u);

  // The current history is still the one recorded.
  header.history_ids = current;
  BOOST_CHECK(append(header).history_ids == current);

  // "old" has a history that replaced the recorded one, so the database is
  // missing its changes, and the current history isn't recorded.
  header.history_ids = {"replaced-history"};
  BOOST_CHECK(append(header).history_ids == header.history_ids);
}

// Excluded paths are left out of the scan, and kept in the header so that
// the changes read later can leave them out too.
BOOST_AUTO_TEST_CASE(append_to_database_leaves_out_excluded_paths) {
  ScopedTempDir const temp;
  auto const root = temp.dir / "root";
  auto const excluded = root / "cloud";
  boost::filesystem::create_directories(excluded / "inside");
  boost::filesystem::create_directories(root / "kept");
  std::ofstream((excluded / "file.txt").string()) << "x";
  std::ofstream((root / "kept" / "file.txt").string()) << "x";

  boost::filesystem::path const db_file = temp.dir / "test.db";
  fission_daemon::write_database_file(db_file.string(), {}, fsdb::Database());

  fission_daemon::FsReaderServiceImpl service;
  fission_daemon::AppendToDatabaseRequest req;
  req.mount_points = {root.string()};
  req.excluded_paths = {excluded.string()};
  req.database_path = db_file.string();
  fission_daemon::AppendToDatabaseResponse resp;
  auto const status = service.append_to_database(req, resp, [](auto const&) {});
  BOOST_REQUIRE_MESSAGE(status.ok(), status.error_message());

  fsdb::Database loaded;
  auto const header = fission_daemon::read_database_file(db_file.string(), loaded);
  BOOST_CHECK(header.excluded_paths == req.excluded_paths);
  std::vector<std::string> names;
  for(fsdb::Record r : loaded.records()) {
    names.emplace_back(r.name(loaded));
  }
  BOOST_CHECK(std::ranges::find(names, "kept") != names.end());
  BOOST_CHECK(std::ranges::find(names, "cloud") == names.end());
  BOOST_CHECK(std::ranges::find(names, "inside") == names.end());
  // Only kept/file.txt, not cloud/file.txt.
  BOOST_CHECK_EQUAL(std::ranges::count(names, "file.txt"), 1);
}

BOOST_AUTO_TEST_CASE(
    get_changes_since_leaves_out_excluded_paths,
    *boost::unit_test::precondition(require_change_history)) {
  ScopedTempDir const temp;
  auto const excluded = temp.dir / "cloud";
  boost::filesystem::create_directories(excluded);
  fission_daemon::FsReaderServiceImpl service;

  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  fission_daemon::RequestChangesSince request;
  request.mount_points = {temp.dir.string()};
  request.excluded_paths = {excluded.string()};
  fission_daemon::ChangesSinceResponse response;
  BOOST_REQUIRE(service.get_changes_since(request, response).ok());

  auto const kept = temp.dir / "kept.txt";
  auto const hidden = excluded / "hidden.txt";
  std::ofstream(kept.string()) << "x";
  std::ofstream(hidden.string()) << "x";
  std::this_thread::sleep_for(std::chrono::milliseconds(200));

  request.since = response.footer.last_change_id;
  response = fission_daemon::ChangesSinceResponse();
  BOOST_REQUIRE(service.get_changes_since(request, response).ok());
  auto const reported = [&](boost::filesystem::path const& path) {
    return std::ranges::any_of(
        response.changes,
        [&](fission_daemon::ChangeRecord const& c) {
          return c.path == path.string();
        });
  };
  BOOST_CHECK(reported(kept));
  BOOST_CHECK(!reported(hidden));
}

BOOST_AUTO_TEST_CASE(
    get_changes_since_detects_replaced_history,
    *boost::unit_test::precondition(require_change_history)) {
  ScopedTempDir const temp;
  fission_daemon::FsReaderServiceImpl service;

  fission_daemon::RequestChangesSince base_req;
  base_req.mount_points = {temp.dir.string()};
  fission_daemon::ChangesSinceResponse base_resp;
  BOOST_REQUIRE(service.get_changes_since(base_req, base_resp).ok());
  // The temporary directory is on a volume with a stored history.
  BOOST_REQUIRE_EQUAL(base_resp.footer.history_ids.size(), 1u);

  fission_daemon::RequestChangesSince same_req;
  same_req.mount_points = {temp.dir.string()};
  same_req.since = base_resp.footer.last_change_id;
  same_req.history_ids = base_resp.footer.history_ids;
  fission_daemon::ChangesSinceResponse same_resp;
  BOOST_REQUIRE(service.get_changes_since(same_req, same_resp).ok());
  BOOST_CHECK(
      same_resp.header.error_code ==
      fission_daemon::ChangesSinceHeader::ErrorCode::Ok);
  BOOST_CHECK(same_resp.footer.history_ids == base_resp.footer.history_ids);

  fission_daemon::RequestChangesSince replaced_req;
  replaced_req.mount_points = {temp.dir.string()};
  replaced_req.since = base_resp.footer.last_change_id;
  replaced_req.history_ids = {"replaced-history"};
  fission_daemon::ChangesSinceResponse replaced_resp;
  BOOST_REQUIRE(service.get_changes_since(replaced_req, replaced_resp).ok());
  BOOST_CHECK(
      replaced_resp.header.error_code ==
      fission_daemon::ChangesSinceHeader::ErrorCode::SinceTooOld);
}

// The change history isn't replayed in order of id, so a page can't stop at
// the first event that doesn't fit. Paging through a shuffled replay
// collects each event once, keeps each page about within its budget, and
// doesn't split a pair.
BOOST_AUTO_TEST_CASE(event_page_pages_shuffled_events) {
  using fission_daemon::EventPage;
  constexpr std::uint32_t kPair = 1;
  constexpr std::uint64_t kSince = 100;
  constexpr std::uint64_t kLast = 1100;
  std::vector<EventPage::Event> replay;
  for(std::uint64_t id = kSince + 1; id <= kLast; ++id) {
    // Every tenth event is the first half of a pair with the next.
    replay.push_back(
        {.path = "/p" + std::to_string(id),
         .flags = (id % 10 == 0) ? kPair : 0,
         .id = id});
  }
  std::mt19937 rng(1);
  std::ranges::shuffle(replay, rng);

  constexpr std::size_t kPageBytes = 50 * EventPage::kOverheadBytes;
  std::vector<std::uint64_t> collected;
  std::uint64_t since = kSince;
  int pages = 0;
  while(true) {
    EventPage page(since, kPageBytes, kPair);
    for(auto const& event : replay) {
      page.add(event);
    }
    auto const events = page.take();
    BOOST_REQUIRE(!events.empty());
    BOOST_REQUIRE(std::ranges::is_sorted(events, {}, &EventPage::Event::id));
    std::size_t bytes = 0;
    for(auto const& event : events) {
      BOOST_REQUIRE_GT(event.id, since);
      bytes += event.path.size() + EventPage::kOverheadBytes;
      collected.push_back(event.id);
    }
    // The other half of a pair can take it over.
    BOOST_CHECK_LE(bytes, kPageBytes + 2 * EventPage::kOverheadBytes);
    BOOST_REQUIRE_LT(++pages, 1000);
    if(!page.full()) {
      break;
    }
    BOOST_CHECK_GE(page.last_id(), events.back().id);
    BOOST_CHECK(!(events.back().flags & kPair));
    since = page.last_id();
  }

  BOOST_CHECK_GT(pages, 10);
  std::vector<std::uint64_t> expected;
  for(std::uint64_t id = kSince + 1; id <= kLast; ++id) {
    expected.push_back(id);
  }
  BOOST_CHECK(collected == expected);
}

// Changes that don't fit in a response are split across several, each
// starting where the last ended, without splitting a rename.
BOOST_AUTO_TEST_CASE(
    get_changes_since_pages_changes,
    *boost::unit_test::precondition(require_change_history)) {
  ScopedTempDir const temp;
  auto const old_name = temp.dir / "old_name.txt";
  auto const new_name = temp.dir / "new_name.txt";
  std::ofstream(old_name.string()) << "renamed";
  // Each page takes a single event, or the two halves of a rename.
  fission_daemon::FsChangeReader reader(1);

  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  fission_daemon::RequestChangesSince request;
  request.mount_points = {temp.dir.string()};
  fission_daemon::ChangesSinceResponse response;
  BOOST_REQUIRE(reader.get_changes_since(request, response).ok());
  BOOST_CHECK(!response.footer.more);

  std::vector<boost::filesystem::path> created;
  for(int i = 0; i != 5; ++i) {
    created.push_back(temp.dir / ("file" + std::to_string(i) + ".txt"));
    std::ofstream(created.back().string()) << i;
  }
  boost::filesystem::rename(old_name, new_name);
  std::this_thread::sleep_for(std::chrono::milliseconds(200));

  std::vector<fission_daemon::ChangeRecord> changes;
  int pages = 0;
  // The change history can cover the whole volume, so other activity on the
  // system adds events that each take a page. Bound the loop by time rather
  // than by a number of pages, so a busy system only slows the test down.
  auto const deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(60);
  request.since = response.footer.last_change_id;
  do {
    response = fission_daemon::ChangesSinceResponse();
    BOOST_REQUIRE(reader.get_changes_since(request, response).ok());
    BOOST_REQUIRE(
        response.header.error_code ==
        fission_daemon::ChangesSinceHeader::ErrorCode::Ok);
    if(response.footer.more) {
      BOOST_REQUIRE_GT(response.footer.last_change_id, request.since);
    }
    changes.insert(changes.end(), response.changes.begin(), response.changes.end());
    request.since = response.footer.last_change_id;
    ++pages;
    BOOST_REQUIRE_MESSAGE(
        std::chrono::steady_clock::now() < deadline,
        "Still paging after " << pages << " pages");
  } while(response.footer.more);

  BOOST_CHECK_GT(pages, 5);
  for(auto const& path : created) {
    BOOST_CHECK_MESSAGE(
        std::ranges::any_of(
            changes,
            [&](fission_daemon::ChangeRecord const& c) {
              return c.path == path.string();
            }),
        path << " isn't among the changes");
  }
  BOOST_CHECK(
      std::ranges::any_of(changes, [&](fission_daemon::ChangeRecord const& c) {
        return c.change_type ==
                   fission_daemon::ChangeRecord::RecordChangeType::Rename &&
               c.old_path == old_name.string() && c.path == new_name.string();
      }));
}

BOOST_AUTO_TEST_CASE(
    get_changes_since_baseline_and_updates,
    *boost::unit_test::precondition(require_change_history)) {
  ScopedTempDir const temp;
  fission_daemon::FsReaderServiceImpl service;
  fission_daemon::FsReaderServer server(service, temp.socket_path.string());
  BOOST_REQUIRE(server.start());

  boost::asio::io_context io;
  fission_daemon::Socket socket(io);
  socket.connect(fission_daemon::Endpoint(server.socket_path()));

  // Wait for directory creation to settle in filesystem event journal
  std::this_thread::sleep_for(std::chrono::milliseconds(200));

  // 1. Baseline request with since = 0 returns current checkpoint
  fission_daemon::RequestChangesSince base_req;
  base_req.mount_points = {temp.dir.string()};
  base_req.since = 0;
  fission_daemon::ChangesSinceResponse base_resp;
  fission_daemon::Status status = call_rpc(socket, base_req, base_resp);
  BOOST_REQUIRE(status.ok());
  BOOST_CHECK(
      base_resp.header.error_code ==
      fission_daemon::ChangesSinceHeader::ErrorCode::Ok);
  BOOST_CHECK_GT(base_resp.footer.last_change_id, 0u);
  BOOST_CHECK(base_resp.changes.empty());

  // 2. Querying with since = last_change_id when nothing changed returns empty
  // changes
  fission_daemon::RequestChangesSince no_change_req;
  no_change_req.mount_points = {temp.dir.string()};
  no_change_req.since = base_resp.footer.last_change_id;
  fission_daemon::ChangesSinceResponse no_change_resp;
  status = call_rpc(socket, no_change_req, no_change_resp);
  BOOST_REQUIRE(status.ok());
  BOOST_CHECK(
      no_change_resp.header.error_code ==
      fission_daemon::ChangesSinceHeader::ErrorCode::Ok);
  BOOST_CHECK(no_change_resp.changes.empty());

  // 3. Create a new file, query changes since
  // no_change_resp.footer.last_change_id
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  auto const new_file = temp.dir / "created_file.txt";
  {
    std::ofstream ofs(new_file.string());
    ofs << "hello change tracking";
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(200));

  fission_daemon::RequestChangesSince update_req;
  update_req.mount_points = {temp.dir.string()};
  update_req.since = no_change_resp.footer.last_change_id;
  update_req.include_file_size = true;
  fission_daemon::ChangesSinceResponse update_resp;
  status = call_rpc(socket, update_req, update_resp);
  BOOST_REQUIRE(status.ok());
  BOOST_CHECK(
      update_resp.header.error_code ==
      fission_daemon::ChangesSinceHeader::ErrorCode::Ok);
  BOOST_CHECK_GT(
      update_resp.footer.last_change_id,
      no_change_resp.footer.last_change_id);
  BOOST_REQUIRE_GE(update_resp.changes.size(), 1u);
  bool found_created_file = false;
  for(auto const& ch : update_resp.changes) {
    if(ch.path == new_file.string()) {
      found_created_file = true;
      BOOST_CHECK(!ch.is_directory);
      BOOST_CHECK(
          ch.change_type == fission_daemon::ChangeRecord::RecordChangeType::Create ||
          ch.change_type == fission_daemon::ChangeRecord::RecordChangeType::Modify);
      BOOST_CHECK_GT(ch.size, 0u);
    }
  }
  BOOST_CHECK(found_created_file);

  server.stop();
}

namespace {

fsdb::Directory ensure_test_dir(fsdb::Database& db, fsdb::PathView path) {
  fsdb::Path clean_path = path.generic_string();
  while(clean_path.size() > clean_path.root_path().size() &&
        fsdb::PathView::is_separator(clean_path.string().back())) {
    clean_path.remove_trailing_separator();
  }
  if(clean_path.empty()) {
    return db.root();
  }

  fsdb::PathView ancestor_path = clean_path;
  fsdb::Directory ancestor = db.find_directory(ancestor_path);
  while(ancestor == fsdb::Directory() &&
        ancestor_path != ancestor_path.root_path()) {
    ancestor_path.remove_filename();
    ancestor = db.find_directory(ancestor_path);
  }
  if(ancestor == fsdb::Directory()) {
    ancestor = db.root();
    ancestor_path = fsdb::PathView();
  }
  if(ancestor != db.root() && ancestor_path == clean_path) {
    return ancestor;
  }

  auto const diff = std::ranges::mismatch(clean_path, ancestor_path);
  for(auto i = diff.in1; i != clean_path.end(); ++i) {
    ancestor = db.add_directory(ancestor, fsdb::RecordProperties(i->string_view()));
  }
  return ancestor;
}

void scan_test_dir(fsdb::Database& db, fsdb::PathView path) {
  boost::system::error_code ec;
  if(!boost::filesystem::is_directory(path.string(), ec)) {
    return;
  }
  fsdb::BulkRecordAdder adder = db.begin_bulk_add();
  fsdb::RecordCollector collector(adder);
  collector.collect_path(path);
  collector.commit();
}

// Mirrors DatabaseUpdater::apply_change so daemon tests can verify that a
// sequence of ChangeRecords transforms a scanned fsdb::Database into the exact
// same state a fresh scan produces.
void apply_change_for_test(fsdb::Database& db, fission_daemon::ChangeRecord const& change) {
  using Type = fission_daemon::ChangeRecord::RecordChangeType;
  switch(change.change_type) {
    case Type::Create: {
      if(change.is_directory) {
        bool const known = db.find_directory(change.path) != fsdb::Directory();
        ensure_test_dir(db, change.path);
        if(!known) {
          scan_test_dir(db, change.path);
        }
      }
      else {
        fsdb::Path const file_path(change.path);
        fsdb::Directory const parent = ensure_test_dir(db, file_path.parent_path());
        fsdb::File const existing = db.find_file(change.path);
        if(existing == fsdb::File()) {
          fsdb::RecordProperties props(file_path.filename().string_view());
          props.size(change.size.value_or(0));
          db.add_file(parent, props);
        }
        else if(change.size) {
          db.set_size(existing, *change.size);
        }
      }
      break;
    }
    case Type::Delete: {
      if(change.is_directory) {
        fsdb::Directory const dir = db.find_directory(change.path);
        if(dir != fsdb::Directory() && dir != db.root()) {
          db.remove_tree(dir);
        }
      }
      else {
        fsdb::File const file = db.find_file(change.path);
        if(file != fsdb::File()) {
          db.remove(file);
        }
      }
      break;
    }
    case Type::Modify: {
      if(!change.is_directory && change.size) {
        fsdb::File const file = db.find_file(change.path);
        if(file != fsdb::File()) {
          db.set_size(file, *change.size);
        }
      }
      break;
    }
    case Type::Rename: {
      if(change.is_directory) {
        fsdb::Directory const dir = db.find_directory(change.old_path);
        if(dir != fsdb::Directory()) {
          fsdb::Path const new_path(change.path);
          fsdb::Directory const new_parent = ensure_test_dir(
              db,
              new_path.parent_path());
          if(new_parent != dir.parent(db)) {
            db.move(dir, new_parent);
          }
          if(new_path.filename().string_view() != dir.name(db)) {
            db.rename(dir, new_path.filename().string_view());
          }
        }
        else {
          bool const known = db.find_directory(change.path) != fsdb::Directory();
          ensure_test_dir(db, change.path);
          if(!known) {
            scan_test_dir(db, change.path);
          }
        }
      }
      else {
        fsdb::File const file = db.find_file(change.old_path);
        if(file != fsdb::File()) {
          fsdb::Path const new_path(change.path);
          fsdb::Directory const new_parent = ensure_test_dir(
              db,
              new_path.parent_path());
          if(new_parent != file.parent(db)) {
            db.move(file, new_parent);
          }
          if(new_path.filename().string_view() != file.name(db)) {
            db.rename(file, new_path.filename().string_view());
          }
        }
        else {
          fsdb::Path const new_path(change.path);
          fsdb::Directory const parent = ensure_test_dir(db, new_path.parent_path());
          fsdb::RecordProperties props(new_path.filename().string_view());
          props.size(change.size.value_or(0));
          db.add_file(parent, props);
        }
      }
      break;
    }
  }
}

struct DbSnapshot {
  std::vector<std::string> dirs;
  std::vector<std::pair<std::string, std::uint64_t>> files;
};

DbSnapshot snapshot_subtree(fsdb::Database const& db, boost::filesystem::path const& root) {
  std::string const prefix = root.generic_string();
  DbSnapshot snap;
  for(fsdb::Directory const d : db.directories()) {
    std::string const p = d.path(db).string();
    if(p.starts_with(prefix)) {
      snap.dirs.push_back(p);
    }
  }
  for(fsdb::File const f : db.files()) {
    std::string const p = f.path(db).string();
    if(p.starts_with(prefix)) {
      snap.files.emplace_back(p, f.size(db));
    }
  }
  std::ranges::sort(snap.dirs);
  std::ranges::sort(snap.files);
  return snap;
}

fsdb::Database fresh_scan_db(boost::filesystem::path const& root) {
  fsdb::Database db(
      fsdb::DatabaseCreationInfo().include_file_size(true).include_directory_size(
          true));
  scan_test_dir(db, root.string());
  return db;
}

void write_bytes(boost::filesystem::path const& p, std::string_view content) {
  std::ofstream ofs(p.string(), std::ios::binary | std::ios::trunc);
  ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
}

} // namespace

BOOST_AUTO_TEST_CASE(
    get_changes_since_orders_deletes_and_parent_renames,
    *boost::unit_test::precondition(require_change_history)) {
  ScopedTempDir const temp;
  boost::filesystem::create_directories(temp.dir / "a" / "nested");
  boost::filesystem::create_directories(temp.dir / "c");
  write_bytes(temp.dir / "a" / "victim.txt", "gone1");
  write_bytes(temp.dir / "a" / "nested" / "deep_victim.txt", "gone_deep");
  write_bytes(temp.dir / "a" / "nested" / "survivor.txt", "stay123");
  write_bytes(temp.dir / "c" / "later_victim.txt", "gone2");
  write_bytes(temp.dir / "c" / "keep.txt", "keep45");

  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  fsdb::Database db = fresh_scan_db(temp.dir);

  fission_daemon::FsChangeReader reader;
  fission_daemon::RequestChangesSince req;
  req.mount_points = {temp.dir.string()};
  req.include_file_size = true;
  fission_daemon::ChangesSinceResponse base_resp;
  BOOST_REQUIRE(reader.get_changes_since(req, base_resp).ok());

  // 1. Delete files inside 'a' (including an untouched nested subdir), THEN
  // rename 'a' -> 'b'.
  boost::filesystem::remove(temp.dir / "a" / "victim.txt");
  boost::filesystem::remove(temp.dir / "a" / "nested" / "deep_victim.txt");
  boost::filesystem::rename(temp.dir / "a", temp.dir / "b");

  // 2. Rename 'c' -> 'd' FIRST, THEN delete a file inside 'd'.
  boost::filesystem::rename(temp.dir / "c", temp.dir / "d");
  boost::filesystem::remove(temp.dir / "d" / "later_victim.txt");

  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  req.since = base_resp.footer.last_change_id;
  fission_daemon::ChangesSinceResponse resp;
  BOOST_REQUIRE(reader.get_changes_since(req, resp).ok());
  BOOST_REQUIRE(
      resp.header.error_code == fission_daemon::ChangesSinceHeader::ErrorCode::Ok);

  for(auto const& ch : resp.changes) {
    apply_change_for_test(db, ch);
  }

  fsdb::Database const expected = fresh_scan_db(temp.dir);
  DbSnapshot const actual_snap = snapshot_subtree(db, temp.dir);
  DbSnapshot const expected_snap = snapshot_subtree(expected, temp.dir);
  BOOST_CHECK(actual_snap.dirs == expected_snap.dirs);
  BOOST_CHECK(actual_snap.files == expected_snap.files);
}

#ifdef _WIN32
// NTFS USN records carry per-file IDs and separate RenameOldName/RenameNewName
// steps, allowing exact ordering across directory replacements, file swaps,
// log-rotation chains, transient temp files, and delayed delete-on-close.
BOOST_AUTO_TEST_CASE(
    get_changes_since_orders_rescue_delete_and_dir_replacement,
    *boost::unit_test::precondition(require_change_history)) {
  ScopedTempDir const temp;
  boost::filesystem::create_directories(temp.dir / "a");
  boost::filesystem::create_directories(temp.dir / "b" / "rescued_dir");
  write_bytes(temp.dir / "a" / "from_a.txt", "from_a_payload");
  write_bytes(temp.dir / "b" / "rescued.txt", "saved_file");
  write_bytes(temp.dir / "b" / "rescued_dir" / "inner.txt", "saved_inner");
  write_bytes(temp.dir / "b" / "doomed.txt", " bye ");

  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  fsdb::Database db = fresh_scan_db(temp.dir);

  fission_daemon::FsChangeReader reader;
  fission_daemon::RequestChangesSince req;
  req.mount_points = {temp.dir.string()};
  req.include_file_size = true;
  fission_daemon::ChangesSinceResponse base_resp;
  BOOST_REQUIRE(reader.get_changes_since(req, base_resp).ok());

  // Move children out of 'b', delete 'b', then rename 'a' into 'b'.
  boost::filesystem::rename(
      temp.dir / "b" / "rescued.txt",
      temp.dir / "rescued.txt");
  boost::filesystem::rename(
      temp.dir / "b" / "rescued_dir",
      temp.dir / "rescued_dir");
  boost::filesystem::remove_all(temp.dir / "b");
  boost::filesystem::rename(temp.dir / "a", temp.dir / "b");

  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  req.since = base_resp.footer.last_change_id;
  fission_daemon::ChangesSinceResponse resp;
  BOOST_REQUIRE(reader.get_changes_since(req, resp).ok());
  BOOST_REQUIRE(
      resp.header.error_code == fission_daemon::ChangesSinceHeader::ErrorCode::Ok);

  for(auto const& ch : resp.changes) {
    apply_change_for_test(db, ch);
  }

  fsdb::Database const expected = fresh_scan_db(temp.dir);
  DbSnapshot const actual_snap = snapshot_subtree(db, temp.dir);
  DbSnapshot const expected_snap = snapshot_subtree(expected, temp.dir);
  BOOST_CHECK(actual_snap.dirs == expected_snap.dirs);
  BOOST_CHECK(actual_snap.files == expected_snap.files);
}

BOOST_AUTO_TEST_CASE(
    get_changes_since_orders_swaps_chains_and_transients,
    *boost::unit_test::precondition(require_change_history)) {
  ScopedTempDir const temp;
  write_bytes(temp.dir / "swap_a.txt", "alpha");
  write_bytes(temp.dir / "swap_b.txt", "bravo_longer");
  write_bytes(temp.dir / "app.log", "log_v2_data");
  write_bytes(temp.dir / "app.log.1", "log_v1");
  write_bytes(temp.dir / "app.log.2", "v0");

  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  fsdb::Database db = fresh_scan_db(temp.dir);

  fission_daemon::FsChangeReader reader;
  fission_daemon::RequestChangesSince req;
  req.mount_points = {temp.dir.string()};
  req.include_file_size = true;
  fission_daemon::ChangesSinceResponse base_resp;
  BOOST_REQUIRE(reader.get_changes_since(req, base_resp).ok());

  // 1. Swap swap_a.txt <-> swap_b.txt via swap_tmp.txt.
  boost::filesystem::rename(temp.dir / "swap_a.txt", temp.dir / "swap_tmp.txt");
  boost::filesystem::rename(temp.dir / "swap_b.txt", temp.dir / "swap_a.txt");
  boost::filesystem::rename(temp.dir / "swap_tmp.txt", temp.dir / "swap_b.txt");

  // 2. Log rotation chain: del .2, .1 -> .2, log -> .1, create new log.
  boost::filesystem::remove(temp.dir / "app.log.2");
  boost::filesystem::rename(temp.dir / "app.log.1", temp.dir / "app.log.2");
  boost::filesystem::rename(temp.dir / "app.log", temp.dir / "app.log.1");
  write_bytes(temp.dir / "app.log", "brand_new_current_log_v3");

  // 3. Transient temp file created, renamed, and deleted within the batch.
  auto const transient1 = temp.dir / "transient_1.tmp";
  auto const transient2 = temp.dir / "transient_2.tmp";
  write_bytes(transient1, "ephemeral");
  boost::filesystem::rename(transient1, transient2);
  boost::filesystem::remove(transient2);

  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  req.since = base_resp.footer.last_change_id;
  fission_daemon::ChangesSinceResponse resp;
  BOOST_REQUIRE(reader.get_changes_since(req, resp).ok());
  BOOST_REQUIRE(
      resp.header.error_code == fission_daemon::ChangesSinceHeader::ErrorCode::Ok);

  // On NTFS USN, transient files created and deleted in the same batch emit
  // zero records.
  BOOST_CHECK(
      std::ranges::none_of(resp.changes, [&](fission_daemon::ChangeRecord const& c) {
        return c.path == transient1.string() || c.path == transient2.string() ||
               c.old_path == transient1.string() ||
               c.old_path == transient2.string();
      }));

  for(auto const& ch : resp.changes) {
    apply_change_for_test(db, ch);
  }

  fsdb::Database const expected = fresh_scan_db(temp.dir);
  DbSnapshot const actual_snap = snapshot_subtree(db, temp.dir);
  DbSnapshot const expected_snap = snapshot_subtree(expected, temp.dir);
  BOOST_CHECK(actual_snap.dirs == expected_snap.dirs);
  BOOST_CHECK(actual_snap.files == expected_snap.files);
}

BOOST_AUTO_TEST_CASE(
    get_changes_since_handles_delayed_delete_and_new_dir_reparenting,
    *boost::unit_test::precondition(require_change_history)) {
  ScopedTempDir const temp;
  auto const target = temp.dir / "target.txt";
  auto const source = temp.dir / "source.txt";
  auto const type_swap = temp.dir / "type_swap";
  auto const movable = temp.dir / "movable.txt";

  write_bytes(target, "old");
  write_bytes(source, "replacement_data");
  write_bytes(type_swap, "was_a_file");
  write_bytes(movable, "moves_into_new_dir");

  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  fsdb::Database db = fresh_scan_db(temp.dir);

  fission_daemon::FsChangeReader reader;
  fission_daemon::RequestChangesSince req;
  req.mount_points = {temp.dir.string()};
  req.include_file_size = true;
  fission_daemon::ChangesSinceResponse base_resp;
  BOOST_REQUIRE(reader.get_changes_since(req, base_resp).ok());

  // 1. Hold an open FILE_SHARE_DELETE handle on target.txt while unlinking it
  // and renaming source.txt onto target.txt, then close the old handle last so
  // NTFS writes FileDelete AFTER RenameNewName.
  HANDLE held = CreateFileW(
      target.wstring().c_str(),
      GENERIC_READ,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
      nullptr,
      OPEN_EXISTING,
      FILE_ATTRIBUTE_NORMAL,
      nullptr);
  BOOST_REQUIRE(held != INVALID_HANDLE_VALUE);
  BOOST_REQUIRE(DeleteFileW(target.wstring().c_str()) != 0);
  BOOST_REQUIRE(
      MoveFileExW(source.wstring().c_str(), target.wstring().c_str(), 0) != 0);
  CloseHandle(held);

  // 2. Replace a file with a directory of the same name, move an existing file
  // into that new directory, and then rename that new directory.
  boost::filesystem::remove(type_swap);
  boost::filesystem::create_directory(type_swap);
  boost::filesystem::rename(movable, type_swap / "movable.txt");
  boost::filesystem::rename(type_swap, temp.dir / "type_swap_final");

  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  req.since = base_resp.footer.last_change_id;
  fission_daemon::ChangesSinceResponse resp;
  BOOST_REQUIRE(reader.get_changes_since(req, resp).ok());
  BOOST_REQUIRE(
      resp.header.error_code == fission_daemon::ChangesSinceHeader::ErrorCode::Ok);

  for(auto const& ch : resp.changes) {
    apply_change_for_test(db, ch);
  }

  fsdb::Database const expected = fresh_scan_db(temp.dir);
  DbSnapshot const actual_snap = snapshot_subtree(db, temp.dir);
  DbSnapshot const expected_snap = snapshot_subtree(expected, temp.dir);
  BOOST_CHECK(actual_snap.dirs == expected_snap.dirs);
  BOOST_CHECK(actual_snap.files == expected_snap.files);
}
#endif
