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
#include "FsReaderServiceImpl.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <ctime>
#include <exception>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#ifndef _WIN32
#  include <unistd.h>
#endif

#include <boost/filesystem/operations.hpp>

#include "absl/flags/flag.h"
#include "absl/log/log.h"
#include "fission_daemon/DatabaseFile.hpp"
#include "fsdb/BulkRecordAdder.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Path.hpp"
#include "fsdb/PathStat.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/RecordCollector.hpp"

ABSL_FLAG(bool, dump_csv, false, "Output databases to csv files after reading");

namespace {
// Often enough for the client to show the scan moving, and to know the
// daemon is still making progress.
constexpr auto kProgressInterval = std::chrono::milliseconds(250);

void dump_csv(fsdb::Database const& db) {
  std::stringstream filename;
  auto const now = std::chrono::system_clock::now();
  std::time_t const t_c = std::chrono::system_clock::to_time_t(now);
  std::tm local_tm{};
#ifdef _WIN32
  localtime_s(&local_tm, &t_c);
#else
  localtime_r(&t_c, &local_tm);
#endif
  filename << "db-" << std::put_time(&local_tm, "%F_%T") << ".csv";
  LOG(INFO) << "Dumping database to " << filename.str();
  std::ofstream fout(filename.str());
  if(!fout.is_open()) {
    LOG(ERROR) << "Failed to open " << filename.str() << " for writing.";
  }

  for(fsdb::Record r : db.records()) {
    fout << r.path(db).native_string() << '\n';
  }
}
} // namespace

namespace fission_daemon {

FsReaderServiceImpl::WorkerPoolLease::~WorkerPoolLease() {
  {
    std::scoped_lock const lock(owner_->workers_mutex_);
    if(--owner_->active_scans_ == 0) {
      owner_->workers_idle_since_ = std::chrono::steady_clock::now();
    }
  }
  pool_.reset();
}

FsReaderServiceImpl::WorkerPoolLease FsReaderServiceImpl::acquire_workers() {
  std::scoped_lock const lock(workers_mutex_);
  ++active_scans_;
  if(!workers_) {
    workers_ = std::make_shared<boost::executors::basic_thread_pool>(
        std::max(1u, std::thread::hardware_concurrency()));
  }
  return {*this, workers_};
}

bool FsReaderServiceImpl::has_workers() {
  std::scoped_lock const lock(workers_mutex_);
  return workers_ != nullptr;
}

std::optional<std::chrono::steady_clock::duration>
FsReaderServiceImpl::reap_idle_workers(
    std::chrono::steady_clock::duration max_idle) {
  std::shared_ptr<boost::executors::basic_thread_pool> to_destroy;
  std::optional<std::chrono::steady_clock::duration> next_check;
  {
    std::scoped_lock const lock(workers_mutex_);
    if(!workers_) {
      return std::nullopt;
    }
    if(active_scans_ > 0) {
      next_check = max_idle;
    }
    else {
      auto const elapsed = std::chrono::steady_clock::now() - workers_idle_since_;
      if(elapsed >= max_idle) {
        to_destroy = std::move(workers_);
      }
      else {
        next_check = max_idle - elapsed;
      }
    }
  }
  // Destroy outside the lock so joining worker threads does not block
  // acquire_workers().
  to_destroy.reset();
  return next_check;
}

Status FsReaderServiceImpl::append_to_database(
    AppendToDatabaseRequest const& request,
    AppendToDatabaseResponse& response,
    ProgressHandler const& progress) {
  if(request.database_path.empty()) {
    return {StatusCode::InvalidArgument, "database_path must be specified"};
  }

  std::string const& db_path = request.database_path;

  auto const start_time = std::chrono::steady_clock::now();

  if(!boost::filesystem::exists(db_path)) {
    return {StatusCode::NotFound, "Database file does not exist: " + db_path};
  }

  fsdb::Database db;
  auto report = [&](ProgressReport::Phase phase) {
    ProgressReport r;
    r.phase = phase;
    r.records = db.record_count();
    progress(r);
  };

  DatabaseFileHeader header;
  LOG(INFO) << "Loading database to append to: " << db_path;
  report(ProgressReport::Phase::Loading);
  try {
    header = read_database_file(db_path, db);
    LOG(INFO) << "Loaded database with " << db.file_count() << " files and "
              << db.directory_count() << " directories.";
  }
  catch(std::exception const& ex) {
    LOG(ERROR) << "Failed to deserialize database from " << db_path << " ("
               << ex.what() << ")";
    return {StatusCode::Internal, ex.what()};
  }

  uint64_t const baseline_change_id = change_reader_.get_current_change_id(
      request.mount_points);
  auto const history_ids = change_reader_.history_ids(request.mount_points);
  std::vector<std::string> existing_history_ids;
  if(!header.mount_points.empty()) {
    existing_history_ids =
        header.mount_points == request.mount_points
            ? history_ids
            : change_reader_.history_ids(header.mount_points);
  }

  fsdb::BulkRecordAdder adder = db.begin_bulk_add();
  fsdb::RecordCollector collector(adder);
  auto last_report = std::chrono::steady_clock::now();
  collector.on_progress([&] {
    auto const now = std::chrono::steady_clock::now();
    if(now - last_report >= kProgressInterval) {
      last_report = now;
      report(ProgressReport::Phase::Scanning);
    }
  });

  std::vector<fsdb::Path> const excluded(
      request.excluded_paths.begin(),
      request.excluded_paths.end());
  auto const workers_lease = acquire_workers();
  for(auto&& root : request.mount_points) {
    LOG(INFO) << "Reading " << root;
    report(ProgressReport::Phase::Scanning);
    try {
      collector.collect_path(root, excluded, workers_lease.get());
    }
    catch(std::exception& ex) {
      LOG(ERROR) << "Failed to populate database (" << ex.what() << ")";
      collector.abort();
      return {StatusCode::Unknown, ex.what()};
    }
    LOG(INFO) << "Read " << db.file_count() << " files and "
              << db.directory_count() << " directories.";
    collector.commit();
  }

  LOG(INFO) << "Serializing database directly to file: " << db_path;
  report(ProgressReport::Phase::Saving);

  // Changes since the baseline cover the paths just read. Paths already in
  // the database are only covered since the id they were saved with.
  header.last_change_id = header.last_change_id == 0
                              ? baseline_change_id
                              : std::min(header.last_change_id, baseline_change_id);
  for(auto&& root : request.mount_points) {
    if(std::ranges::find(header.mount_points, root) == header.mount_points.end()) {
      header.mount_points.push_back(root);
    }
  }
  for(auto&& path : request.excluded_paths) {
    if(std::ranges::find(header.excluded_paths, path) ==
       header.excluded_paths.end()) {
      header.excluded_paths.push_back(path);
    }
  }
  // Unknown histories are taken to be the current ones, as when polling.
  if(header.history_ids.empty()) {
    header.history_ids = existing_history_ids;
  }
  auto const has_history = [&](std::string const& id) {
    return std::ranges::find(header.history_ids, id) != header.history_ids.end();
  };
  // If an existing mount point's history was replaced, the database is
  // missing its changes. Recording the current histories would hide that, so
  // they're left for the next request for changes to find.
  if(std::ranges::all_of(existing_history_ids, has_history)) {
    for(auto&& id : history_ids) {
      if(!has_history(id)) {
        header.history_ids.push_back(id);
      }
    }
  }
  else {
    LOG(WARNING) << "The change history of a volume in " << db_path
                 << " was replaced, so its changes need to be read again.";
  }

  try {
    write_database_file(db_path, header, db);

#ifndef _WIN32
    if(request.owner_uid != 0 || request.owner_gid != 0) {
      if(::chown(db_path.c_str(), request.owner_uid, request.owner_gid) != 0) {
        LOG(WARNING) << "Failed to chown " << db_path << " to "
                     << request.owner_uid << ":" << request.owner_gid << " ("
                     << std::error_code(errno, std::generic_category()).message()
                     << ")";
      }
    }
#endif
  }
  catch(std::exception const& ex) {
    LOG(ERROR) << "Exception while serializing database to file: " << ex.what();
    return {StatusCode::Internal, ex.what()};
  }

  boost::system::error_code ec;
  auto file_size = boost::filesystem::file_size(db_path, ec);

  auto const elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now() - start_time);

  response.total_records = db.record_count();
  response.file_size_bytes = ec ? 0 : file_size;
  response.duration_ms = elapsed.count();
  response.last_change_id = baseline_change_id;

  LOG(INFO) << "Successfully wrote " << db.record_count() << " records ("
            << (ec ? 0 : file_size) << " bytes) to " << db_path << " in "
            << elapsed.count() << " ms.";

  if(absl::GetFlag(FLAGS_dump_csv)) {
    dump_csv(db);
  }

  return Status::ok_status();
}

Status FsReaderServiceImpl::get_changes_since(
    RequestChangesSince const& request,
    ChangesSinceResponse& response) {
  return change_reader_.get_changes_since(request, response);
}

Status FsReaderServiceImpl::get_stat_for_paths(
    StatPaths const& request,
    StatPathsResponse& response) {
  fsdb::PathStat const stat(
      fsdb::PathStatOptions()
          .size(request.include_size)
          .accessed_date(request.include_accessed_date)
          .created_date(request.include_created_date)
          .modified_date(request.include_modified_date));
  response.results.clear();
  response.results.reserve(request.paths.size());
  for(auto&& path : request.paths) {
    fsdb::RecordProperties const props = stat.stat(path);
    StatPathResult ret;
    ret.path = path;
    // Anything the stat couldn't read stays missing.
    ret.size = props.size();
    ret.created_date = props.created();
    ret.accessed_date = props.accessed();
    ret.modified_date = props.modified();
    response.results.push_back(std::move(ret));
  }
  return Status::ok_status();
}

} // namespace fission_daemon
