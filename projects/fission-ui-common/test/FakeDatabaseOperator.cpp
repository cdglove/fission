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
#include "FakeDatabaseOperator.hpp"

#include <memory>
#include <type_traits>
#include <utility>

#include "fsdb/SynchronisedDatabase.hpp"

// DatabaseOperator integration for the test executable. These replace the
// definitions in fission-ui-backend, which tests do not link.
namespace {
FakeDatabaseOperator* fake(DatabaseOperator* that) {
  return static_cast<FakeDatabaseOperator*>(that);
}

template <typename Request>
auto push(std::deque<Request>& requests, std::type_identity_t<Request>&& request) {
  requests.push_back(std::move(request));
  return requests.back().promise.get_future();
}
} // namespace

std::unique_ptr<DatabaseOperator> DatabaseOperator::create() {
  return std::make_unique<FakeDatabaseOperator>();
}

DatabaseOperator::DatabaseOperator() = default;
DatabaseOperator::~DatabaseOperator() = default;

Future<std::vector<VolumeInformation>> DatabaseOperator::async_discover_volumes() {
  return push(fake(this)->discover_volumes, FakeDatabaseOperator::DiscoverVolumes{});
}

Future<fission_daemon::DatabaseFileHeader> DatabaseOperator::async_load_existing_database(
    fsdb::SynchronisedDatabase& database,
    std::string path_to_file) {
  FakeDatabaseOperator::LoadDatabase request;
  request.database = &database;
  request.path = std::move(path_to_file);
  return push(fake(this)->load_database, std::move(request));
}

Future<void> DatabaseOperator::async_save_database(
    fsdb::SynchronisedDatabase& database,
    std::string path_to_file,
    fission_daemon::DatabaseFileHeader header) {
  FakeDatabaseOperator::SaveDatabase request;
  request.database = &database;
  request.path = std::move(path_to_file);
  request.header = std::move(header);
  return push(fake(this)->save_database, std::move(request));
}

Future<fission_daemon::DatabaseFileHeader> DatabaseOperator::async_add_paths(
    fsdb::SynchronisedDatabase& database,
    std::vector<std::string> paths,
    std::vector<std::string> excluded_paths,
    std::string database_file_path,
    fission_daemon::ProgressHandler on_progress) {
  FakeDatabaseOperator::AddPaths request;
  request.database = &database;
  request.paths = std::move(paths);
  request.excluded_paths = std::move(excluded_paths);
  request.database_file_path = std::move(database_file_path);
  request.on_progress = std::move(on_progress);
  return push(fake(this)->add_paths, std::move(request));
}

Future<fission_daemon::DatabaseFileHeader> DatabaseOperator::async_add_path(
    fsdb::SynchronisedDatabase& database,
    std::string path,
    std::string database_file_path) {
  return async_add_paths(database, {std::move(path)}, {}, std::move(database_file_path));
}

Future<void> DatabaseOperator::async_compact(fsdb::SynchronisedDatabase& database) {
  FakeDatabaseOperator::Compact request;
  request.database = &database;
  return push(fake(this)->compact, std::move(request));
}

Future<void> DatabaseOperator::async_update_index(
    fsdb::SynchronisedDatabase& database,
    fission::ui::IndexSettings settings) {
  FakeDatabaseOperator::UpdateIndex request;
  request.database = &database;
  request.settings = settings;
  return push(fake(this)->update_index, std::move(request));
}

Future<fsdb::View> DatabaseOperator::async_make_view(
    fsdb::SynchronisedDatabase& database,
    fsdb::RecordAttribute sort,
    std::optional<fsdb::ViewFilter> filter) {
  FakeDatabaseOperator::MakeView request;
  request.database = &database;
  request.sort = sort;
  request.filter = std::move(filter);
  return push(fake(this)->make_view, std::move(request));
}

Future<fsdb::View> DatabaseOperator::async_refine_view(
    fsdb::SynchronisedDatabase& database,
    fsdb::SynchronisedView const& from,
    fsdb::ViewFilter filter) {
  FakeDatabaseOperator::RefineView request;
  request.database = &database;
  request.from = &from;
  request.filter = std::move(filter);
  return push(fake(this)->refine_view, std::move(request));
}

Future<void> DatabaseOperator::async_release_view(
    fsdb::SynchronisedDatabase& database,
    fsdb::View view) {
  FakeDatabaseOperator::ReleaseView request;
  request.database = &database;
  request.view = std::move(view);
  return push(fake(this)->release_view, std::move(request));
}

Future<std::vector<fsdb::RecordProperties>> DatabaseOperator::async_get_stat_for_paths(
    std::vector<fsdb::Path> const& paths,
    fsdb::PathStatOptions const& options) {
  FakeDatabaseOperator::StatPaths request;
  request.paths = paths;
  request.options = options;
  return push(fake(this)->stat_paths, std::move(request));
}

Future<fsdb::RecordProperties> DatabaseOperator::async_get_stat_for_path(
    fsdb::Path const& path,
    fsdb::PathStatOptions const& options) {
  FakeDatabaseOperator::StatPath request;
  request.path = path;
  request.options = options;
  return push(fake(this)->stat_path, std::move(request));
}

Future<fission_daemon::ChangesSinceResponse> DatabaseOperator::async_get_changes_since(
    fission_daemon::RequestChangesSince request) {
  FakeDatabaseOperator::GetChangesSince req;
  req.request = std::move(request);
  return push(fake(this)->get_changes_since, std::move(req));
}

Future<fission::ui::DatabaseChange> DatabaseOperator::async_apply_changes(
    fsdb::SynchronisedDatabase& database,
    std::vector<fission_daemon::ChangeRecord> changes) {
  FakeDatabaseOperator::ApplyChanges req;
  req.database = &database;
  req.changes = std::move(changes);
  return push(fake(this)->apply_changes, std::move(req));
}
