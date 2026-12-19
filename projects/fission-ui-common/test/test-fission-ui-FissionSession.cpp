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
#include <algorithm>
#include <boost/test/unit_test.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "FakeDatabaseOperator.hpp"
#include "TestDatabase.hpp"
#include "TestLogSink.hpp"
#include "TestPrinters.hpp"
#include "fission/ui/FissionSession.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/SynchronisedDatabase.hpp"
#include "fsdb/View.hpp"

namespace {

struct FakeSessionProvider : FissionSessionProvider {
  std::deque<std::function<void()>> posted;
  std::vector<std::string> statuses;
  std::vector<std::string> errors;
  std::vector<std::string> fatal_errors;
  int view_updates = 0;
  std::vector<fsdb::ViewChanges> view_changes;
  std::chrono::milliseconds timer_delay{0};
  std::function<void()> timer_callback;

  bool has_timer() const {
    return static_cast<bool>(timer_callback);
  }

  void fire_timer() {
    if(timer_callback) {
      auto cb = std::move(timer_callback);
      timer_callback = nullptr;
      cb();
    }
  }

  // Runs posted work, including anything posted while running.
  void run_posted() {
    while(!posted.empty()) {
      auto f = std::move(posted.front());
      posted.pop_front();
      f();
    }
  }
};

} // namespace

// FissionSessionProvider integration for the test executable.
namespace {
FakeSessionProvider* fake(FissionSessionProvider* that) {
  return static_cast<FakeSessionProvider*>(that);
}
} // namespace

void FissionSessionProvider::Post(std::function<void()> f) {
  fake(this)->posted.push_back(std::move(f));
}

void FissionSessionProvider::SetStatus(std::string_view status) {
  fake(this)->statuses.emplace_back(status);
}

void FissionSessionProvider::ShowError(std::string_view message) {
  fake(this)->errors.emplace_back(message);
}

void FissionSessionProvider::FatalError(std::string_view message) {
  fake(this)->fatal_errors.emplace_back(message);
}

void FissionSessionProvider::ViewUpdated() {
  ++fake(this)->view_updates;
}

void FissionSessionProvider::ViewChanged(fsdb::ViewChanges const& changes) {
  fake(this)->view_changes.push_back(changes);
}

void FissionSessionProvider::ScheduleTimer(
    std::chrono::milliseconds delay,
    std::function<void()> callback) {
  fake(this)->timer_delay = delay;
  fake(this)->timer_callback = std::move(callback);
}

void FissionSessionProvider::CancelTimer() {
  fake(this)->timer_callback = nullptr;
}

namespace {

// NOLINTBEGIN(bugprone-throwing-static-initialization): an allocation failure
// here can't be handled anyway.
VolumeInformation const
    kInternal("Internal", "/", VolumeKind::Internal, FileSystemKind::AppleFs, 1, 0);
VolumeInformation const kRemovable(
    "Removable",
    "/Volumes/Removable",
    VolumeKind::External,
    FileSystemKind::Fat32,
    2,
    VolumeFlags::Removable);
VolumeInformation const kCloud(
    "iCloud Drive",
    "/Users/someone/Library/Mobile Documents",
    VolumeKind::CloudStorage,
    FileSystemKind::AppleFs,
    3,
    0);
// NOLINTEND(bugprone-throwing-static-initialization)

// Index settings that match db, so loading it doesn't change it.
fission::ui::IndexSettings settings_of(fsdb::Database const& db) {
  fission::ui::IndexSettings s;
  s.file_size = db.file_columns().has_size();
  s.directory_size = db.directory_columns().has_size();
  s.modified_date = db.file_columns().has_modified();
  s.created_date = db.file_columns().has_created();
  s.accessed_date = db.file_columns().has_accessed();
  for(fsdb::RecordAttribute const a : fission::ui::kFastSortAttributes) {
    s.set_fast_sort(a, db.ordinal(a).active());
  }
  return s;
}

struct SessionFixture {
  TestLogSink log;
  FakeSessionProvider provider;
  FissionSession session{&provider, &op, "test.db"};
  // Destroyed before the session so abandoned requests are cancelled while
  // the session's executor is still alive.
  FakeDatabaseOperator op;

  // Views held by requests, or by results nobody has read, have to be
  // destroyed under the writer lock before the session destroys its database.
  // The session destroys its own view.
  // A throw while shutting down ends the program.
  // NOLINTNEXTLINE(bugprone-exception-escape)
  ~SessionFixture() {
    auto const writer = mutable_db().writer();
    op.make_view.clear();
    op.refine_view.clear();
    op.release_view.clear();
    // Cancelling the requests above posts their continuations, and ones that
    // were completed but not run may hold a view.
    provider.posted.clear();
  }

  template <typename Request, typename... Args>
  void complete(std::deque<Request>& requests, Args&&... args) {
    BOOST_REQUIRE(!requests.empty());
    auto request = std::move(requests.front());
    requests.pop_front();
    request.complete(std::forward<Args>(args)...);
    provider.run_posted();
  }

  // Completes a make or refine request with a view built from the database.
  template <typename Request>
  void build(std::deque<Request>& requests) {
    BOOST_REQUIRE(!requests.empty());
    auto request = std::move(requests.front());
    requests.pop_front();
    request.complete_built();
    provider.run_posted();
  }

  template <typename Request>
  void fail(std::deque<Request>& requests) {
    BOOST_REQUIRE(!requests.empty());
    auto request = std::move(requests.front());
    requests.pop_front();
    request.fail();
    provider.run_posted();
  }

  void discover(std::vector<VolumeInformation> volumes = {kInternal, kRemovable}) {
    session.Start();
    complete(op.discover_volumes, std::move(volumes));
  }

  // Starts the session and successfully loads db, which leaves a request to
  // build the first view. Without a change id in the header, the session asks
  // for a baseline before polling.
  void start_unbuilt(
      fsdb::Database db,
      fission_daemon::DatabaseFileHeader header = file_header(0)) {
    session.SetIndexSettings(settings_of(db));
    discover();
    BOOST_REQUIRE(op.load_database.size() == 1u);
    {
      auto writer = op.load_database.front().database->writer();
      *writer = std::move(db);
    }
    complete(op.load_database, std::move(header));
  }

  // As above, and builds the first view, so no view requests are left.
  void start(
      fsdb::Database db,
      fission_daemon::DatabaseFileHeader header = file_header(0)) {
    start_unbuilt(std::move(db), std::move(header));
    BOOST_REQUIRE(op.make_view.size() == 1u);
    build(op.make_view);
  }

  // A header for the volumes discover() selects.
  static fission_daemon::DatabaseFileHeader file_header(std::uint64_t last_change_id) {
    fission_daemon::DatabaseFileHeader header;
    header.last_change_id = last_change_id;
    header.mount_points = {"/"};
    return header;
  }

  // Polls once and returns one change that's then applied.
  void poll_and_apply_change(
      std::uint64_t last_change_id,
      fission::ui::DatabaseChange result) {
    BOOST_REQUIRE(provider.has_timer());
    provider.fire_timer();
    fission_daemon::ChangesSinceResponse update;
    update.footer.last_change_id = last_change_id;
    fission_daemon::ChangeRecord change;
    change.path = "/new_file.txt";
    update.changes.push_back(change);
    complete(op.get_changes_since, update);
    complete(op.apply_changes, result);
  }

  fsdb::SynchronisedDatabase const& db() const {
    return session.GetDatabase();
  }

  // The session only gives out the database to read, and tests change it as
  // the worker would.
  fsdb::SynchronisedDatabase& mutable_db() {
    return const_cast<fsdb::SynchronisedDatabase&>(session.GetDatabase());
  }

  std::vector<std::string> paths(std::vector<fsdb::Record> const& records) const {
    auto const reader = db().reader();
    std::vector<std::string> result;
    result.reserve(records.size());
    for(auto&& r : records) {
      result.push_back(r.path(*reader).string());
    }
    return result;
  }

  std::vector<std::string> view_paths() const {
    return paths(view_records(db(), session.GetView()));
  }

  std::vector<std::string> path_ordinal_paths() const {
    auto reader = db().reader();
    return paths(
        view_records(db(), reader->ordinal(fsdb::RecordAttribute::Path).records()));
  }

  // The paths of a view made now, without the session, to compare with.
  std::vector<std::string> reference_paths(
      fsdb::RecordAttribute sort,
      std::optional<fsdb::ViewFilter> filter = {}) {
    fsdb::View reference;
    {
      auto writer = mutable_db().writer();
      reference = writer->make_view(sort, std::move(filter));
    }
    auto result = paths(view_records(db(), reference));
    auto writer = mutable_db().writer();
    reference = fsdb::View();
    return result;
  }

  std::size_t view_size() const {
    auto reader = db().reader();
    return session.GetView().get(reader).size();
  }

  bool view_valid() const {
    auto reader = db().reader();
    return session.GetView().get(reader).valid();
  }

  bool view_is_alias() const {
    auto reader = db().reader();
    return session.GetView().get(reader).is_alias();
  }

  fsdb::RecordAttribute view_sort() const {
    auto reader = db().reader();
    return session.GetView().get(reader).sort_attribute();
  }

  std::optional<std::size_t> view_position(fsdb::Record rec) const {
    auto reader = db().reader();
    return session.GetView().get(reader).position(rec);
  }

  // Adds a file under d000 as a batch of changes would, under the writer lock.
  fsdb::Record add_file(std::string const& name, std::uint64_t size = 5) {
    auto d = mutable_db().writer();
    for(fsdb::Record const rec : d->ordinal(fsdb::RecordAttribute::Path).records()) {
      if(rec.is_directory() && std::string(rec.name(*d)) == "d000") {
        return d->add_file(
            rec.as_directory(),
            fsdb::RecordProperties(name).size(size).created(1).modified(2).accessed(
                3));
      }
    }
    BOOST_FAIL("d000 not found");
    return {};
  }

  // Completes every pending release, which destroys the views held.
  void release_all() {
    while(!op.release_view.empty()) {
      complete(op.release_view);
    }
  }

  // Completes the request for the next build, a refinement or a new view.
  void build_next() {
    BOOST_REQUIRE(op.make_view.size() + op.refine_view.size() == 1u);
    if(op.refine_view.empty()) {
      build(op.make_view);
    }
    else {
      build(op.refine_view);
    }
  }

  void take_baseline() {
    fission_daemon::ChangesSinceResponse baseline;
    baseline.footer.last_change_id = 100;
    complete(op.get_changes_since, baseline);
  }

  // Polls once, which returns a change that's waiting to be applied. Needs a
  // baseline.
  void poll_for_change() {
    provider.fire_timer();
    fission_daemon::ChangesSinceResponse update;
    update.footer.last_change_id = 105;
    fission_daemon::ChangeRecord change;
    change.change_type = fission_daemon::ChangeRecord::RecordChangeType::Create;
    change.path = "/new_file.txt";
    update.changes.push_back(change);
    complete(op.get_changes_since, update);
  }

  // Selects other volumes, which loads a database for them, and has the load
  // replace the database with db.
  void reload(fsdb::Database db) {
    session.SetSelectedVolumes({kInternal, kRemovable});
    BOOST_REQUIRE(op.load_database.size() == 1u);
    {
      auto writer = op.load_database.front().database->writer();
      *writer = std::move(db);
    }
    auto header = file_header(0);
    header.mount_points = {"/", "/Volumes/Removable"};
    complete(op.load_database, header);
  }

  // Polls, and the daemon's history is too old, so the database is saved
  // empty and scanned again, which leaves the scan to finish. Needs a
  // baseline.
  void begin_rescan() {
    provider.fire_timer();
    fission_daemon::ChangesSinceResponse too_old;
    too_old.header.error_code = fission_daemon::ChangesSinceHeader::ErrorCode::SinceTooOld;
    complete(op.get_changes_since, too_old);
    complete(op.save_database);
    BOOST_REQUIRE(op.add_paths.size() == 1u);
  }

  // Finishes the scan, which replaces the database with db.
  void finish_scan(fsdb::Database db) {
    {
      auto writer = op.add_paths[0].database->writer();
      *writer = std::move(db);
    }
    complete(op.add_paths, file_header(50));
  }

  // Searches for term and builds it, then sorts by Size, which releases the
  // view of every record kept for later searches.
  void search_without_base(std::string const& term) {
    session.SetSearchTerm(term);
    build_next();
    session.SortBy(fsdb::RecordAttribute::Size);
    build(op.make_view);
    release_all();
    BOOST_REQUIRE(op.total_requests() == 0u);
  }
};

// The filter the session searches with for terms, with the default options.
fsdb::ViewFilter search_filter(std::vector<std::string> const& terms) {
  return fsdb::ViewFilter::terms(terms).match_paths(true);
}

constexpr int kDirs = 4;
constexpr int kFiles = 5;

} // namespace

BOOST_AUTO_TEST_SUITE(search_session)

// Startup ---------------------------------------------------------------------

BOOST_FIXTURE_TEST_CASE(start_discovers_volumes, SessionFixture) {
  session.Start();
  BOOST_TEST(op.discover_volumes.size() == 1u);
  BOOST_TEST(op.total_requests() == 1u);
  BOOST_TEST(provider.statuses.back() == "Discovering volumes...");
}

BOOST_FIXTURE_TEST_CASE(discovery_selects_internal_volumes_then_loads, SessionFixture) {
  discover();
  BOOST_TEST(session.GetSystemVolumes().size() == 2u);
  BOOST_REQUIRE(session.GetSelectedVolumes().size() == 1u);
  BOOST_TEST(session.GetSelectedVolumes()[0].name() == kInternal.name());
  BOOST_REQUIRE(op.load_database.size() == 1u);
  BOOST_TEST(op.load_database[0].path == "test.db");
}

BOOST_FIXTURE_TEST_CASE(discovery_failure_is_fatal, SessionFixture) {
  session.Start();
  fail(op.discover_volumes);
  BOOST_TEST(provider.fatal_errors.size() == 1u);
  BOOST_TEST(op.total_requests() == 0u);
}

BOOST_FIXTURE_TEST_CASE(load_builds_path_view, SessionFixture) {
  start_unbuilt(make_test_database(kDirs, kFiles, true));
  BOOST_TEST(provider.view_updates == 1);
  // Nothing is shown until the view is built.
  BOOST_TEST(view_size() == 0u);
  BOOST_REQUIRE(op.make_view.size() == 1u);
  BOOST_TEST(op.refine_view.empty());
  BOOST_TEST(op.make_view[0].sort == fsdb::RecordAttribute::Path);
  BOOST_TEST(!op.make_view[0].filter);

  build(op.make_view);
  BOOST_TEST(provider.view_updates == 2);
  BOOST_TEST(view_size() > 0u);
  BOOST_TEST(view_paths() == path_ordinal_paths());
  BOOST_TEST(session.GetSortColumn() == fsdb::RecordAttribute::Path);
  BOOST_TEST(session.IsSortAscending());
  BOOST_TEST(view_is_alias());
  // Nothing was shown before, so nothing is released.
  BOOST_TEST(op.release_view.empty());
}

BOOST_FIXTURE_TEST_CASE(load_failure_creates_and_scans, SessionFixture) {
  // The scan below produces every column, as it would for these settings.
  session.SetIndexSettings(settings_of(make_test_database(kDirs, kFiles, true)));
  discover();
  fail(op.load_database);
  BOOST_TEST(log.logged("Rescanning"));

  BOOST_REQUIRE(op.save_database.size() == 1u);
  BOOST_TEST(op.save_database[0].path == "test.db");
  {
    // The daemon scans into the database it's given, with its columns.
    auto const created = db().reader();
    BOOST_TEST(created->file_columns().has_size());
    BOOST_TEST(created->directory_columns().has_size());
    BOOST_TEST(created->file_columns().has_modified());
    BOOST_TEST(created->directory_columns().has_accessed());
  }
  complete(op.save_database);

  BOOST_REQUIRE(op.add_paths.size() == 1u);
  BOOST_TEST(op.add_paths[0].paths == std::vector<std::string>{"/"});
  BOOST_TEST(op.add_paths[0].database_file_path == "test.db");
  {
    auto writer = op.add_paths[0].database->writer();
    *writer = make_test_database(kDirs, kFiles, true);
  }
  int const updates = provider.view_updates;
  complete(op.add_paths, file_header(50));
  BOOST_TEST(provider.view_updates == updates + 1);
  BOOST_REQUIRE(op.make_view.size() == 1u);
  build(op.make_view);
  BOOST_TEST(view_size() > 0u);
  BOOST_TEST(view_paths() == path_ordinal_paths());
}

BOOST_FIXTURE_TEST_CASE(load_failure_without_volumes_creates_empty, SessionFixture) {
  discover({kRemovable});
  BOOST_TEST(session.GetSelectedVolumes().empty());
  fail(op.load_database);
  BOOST_TEST(provider.view_updates >= 1);
  // The empty database still has a view to show.
  BOOST_TEST(op.refine_view.empty());
  BOOST_REQUIRE(op.make_view.size() == 1u);
  build(op.make_view);
  BOOST_TEST(view_valid());
  BOOST_TEST(view_size() == 0u);
}

BOOST_FIXTURE_TEST_CASE(scan_failure_is_logged, SessionFixture) {
  discover();
  fail(op.load_database);
  complete(op.save_database);
  fail(op.add_paths);
  BOOST_TEST(log.logged("Failed to scan volumes"));
}

BOOST_FIXTURE_TEST_CASE(selected_volumes_reload_only_when_changed, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SetSelectedVolumes({kInternal});
  BOOST_TEST(op.load_database.empty());
  session.SetSelectedVolumes({kInternal, kRemovable});
  BOOST_TEST(op.load_database.size() == 1u);
}

// Sorting ---------------------------------------------------------------------

BOOST_FIXTURE_TEST_CASE(sort_same_column_flips_direction, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  auto const before = view_paths();
  int const updates = provider.view_updates;
  session.SortBy(fsdb::RecordAttribute::Path);
  BOOST_TEST(!session.IsSortAscending());
  BOOST_TEST(provider.view_updates == updates + 1);
  session.SortBy(fsdb::RecordAttribute::Path);
  BOOST_TEST(session.IsSortAscending());
  BOOST_TEST(provider.view_updates == updates + 2);
  // Only the direction the view is read in changed.
  BOOST_TEST(op.total_requests() == 0u);
  BOOST_TEST(view_paths() == before);
}

BOOST_FIXTURE_TEST_CASE(sort_by_new_column_builds_view_and_installs_it, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true, true));
  int updates = provider.view_updates;
  session.SortBy(fsdb::RecordAttribute::Name);
  BOOST_REQUIRE(op.make_view.size() == 1u);
  BOOST_TEST(op.make_view[0].sort == fsdb::RecordAttribute::Name);
  BOOST_TEST(!op.make_view[0].filter);
  BOOST_TEST(op.make_view[0].database == &mutable_db());
  BOOST_TEST(op.refine_view.empty());
  // The indicator and the view don't change until the new view is installed.
  BOOST_TEST(session.GetSortColumn() == fsdb::RecordAttribute::Path);
  BOOST_TEST(view_sort() == fsdb::RecordAttribute::Path);
  BOOST_TEST(provider.view_updates == updates);

  build(op.make_view);
  BOOST_TEST(session.GetSortColumn() == fsdb::RecordAttribute::Name);
  BOOST_TEST(session.IsSortAscending());
  BOOST_TEST(provider.view_updates == updates + 1);
  BOOST_TEST(view_sort() == fsdb::RecordAttribute::Name);
  BOOST_TEST(view_paths() == reference_paths(fsdb::RecordAttribute::Name));
  BOOST_TEST(view_paths() != path_ordinal_paths());
}

BOOST_FIXTURE_TEST_CASE(sorting_a_new_column_is_ascending, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true, true));
  session.SortBy(fsdb::RecordAttribute::Path); // Descending
  BOOST_REQUIRE(!session.IsSortAscending());
  session.SortBy(fsdb::RecordAttribute::Name);
  BOOST_TEST(op.make_view.size() == 1u);
  build(op.make_view);
  BOOST_TEST(session.GetSortColumn() == fsdb::RecordAttribute::Name);
  BOOST_TEST(session.IsSortAscending());
}

BOOST_FIXTURE_TEST_CASE(sort_by_uncached_column_fails, SessionFixture) {
  start(make_test_database(kDirs, kFiles, false));
  session.SortBy(fsdb::RecordAttribute::Size);
  BOOST_TEST(log.logged("doesn't cache"));
  BOOST_TEST(op.total_requests() == 0u);
  BOOST_TEST(session.GetSortColumn() == fsdb::RecordAttribute::Path);
}

BOOST_FIXTURE_TEST_CASE(installing_a_view_releases_the_old_one, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SortBy(fsdb::RecordAttribute::Size);
  // The old view is in use until the new one replaces it.
  BOOST_TEST(op.release_view.empty());
  build(op.make_view);

  BOOST_REQUIRE(op.release_view.size() == 1u);
  BOOST_TEST(op.release_view[0].database == &mutable_db());
  BOOST_TEST(
      op.release_view[0].view.sort_attribute() == fsdb::RecordAttribute::Path);
  release_all();
  BOOST_TEST(view_valid());
}

BOOST_FIXTURE_TEST_CASE(sorts_while_building_run_latest, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SortBy(fsdb::RecordAttribute::Size);
  session.SortBy(fsdb::RecordAttribute::ModifiedDate);
  session.SortBy(fsdb::RecordAttribute::CreatedDate);
  // Only one build at a time.
  BOOST_REQUIRE(op.make_view.size() == 1u);
  BOOST_TEST(op.make_view[0].sort == fsdb::RecordAttribute::Size);

  // Then one for the latest.
  build(op.make_view);
  BOOST_REQUIRE(op.make_view.size() == 1u);
  BOOST_TEST(op.make_view[0].sort == fsdb::RecordAttribute::CreatedDate);
  BOOST_TEST(op.refine_view.empty());

  build(op.make_view);
  BOOST_TEST(op.make_view.empty());
  BOOST_TEST(session.GetSortColumn() == fsdb::RecordAttribute::CreatedDate);
  BOOST_TEST(view_sort() == fsdb::RecordAttribute::CreatedDate);
}

BOOST_FIXTURE_TEST_CASE(sort_back_to_the_building_column_builds_once, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SortBy(fsdb::RecordAttribute::Size);
  session.SortBy(fsdb::RecordAttribute::ModifiedDate);
  session.SortBy(fsdb::RecordAttribute::Size);
  build(op.make_view);
  // The view built is the wanted one.
  BOOST_TEST(op.make_view.empty());
  BOOST_TEST(session.GetSortColumn() == fsdb::RecordAttribute::Size);
}

BOOST_FIXTURE_TEST_CASE(sort_failure_shows_error_once, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SortBy(fsdb::RecordAttribute::Size);
  fail(op.make_view);
  BOOST_REQUIRE(provider.errors.size() == 1u);
  BOOST_TEST(provider.errors[0].contains("Failed to search"));
  BOOST_TEST(session.GetSortColumn() == fsdb::RecordAttribute::Path);

  // Not tried again until something asks for a different view.
  BOOST_TEST(op.make_view.empty());
  session.SetSearchTerm("");
  provider.run_posted();
  BOOST_TEST(op.make_view.empty());
  BOOST_TEST(provider.errors.size() == 1u);

  session.SortBy(fsdb::RecordAttribute::ModifiedDate);
  BOOST_TEST(op.make_view.size() == 1u);
}

// Searching -------------------------------------------------------------------

BOOST_FIXTURE_TEST_CASE(empty_term_keeps_view, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SetSearchTerm("");
  session.SetSearchTerm("  \t ");
  BOOST_TEST(op.total_requests() == 0u);
  BOOST_TEST(view_paths() == path_ordinal_paths());
  BOOST_TEST(view_is_alias());
}

BOOST_FIXTURE_TEST_CASE(search_refines_unfiltered_view_with_term_and_options, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  DatabaseOperator::FilterOptions options;
  options.files = false;
  options.case_sensitive = false;
  options.term = "ignored";
  session.SetFilterOptions(options);
  // Without a term there's nothing to filter.
  BOOST_TEST(op.total_requests() == 0u);

  session.SetSearchTerm("D001");
  // Every record is in the view, so the search is of it.
  BOOST_TEST(op.make_view.empty());
  BOOST_REQUIRE(op.refine_view.size() == 1u);
  auto const& request = op.refine_view[0];
  BOOST_TEST(request.from == &session.GetView());
  BOOST_TEST(request.database == &mutable_db());
  BOOST_TEST(request.filter.terms() == std::vector<std::string>{"D001"});
  BOOST_TEST((request.filter.kinds() == fsdb::RecordKinds::Directories));
  BOOST_TEST(!request.filter.case_sensitive());
  BOOST_TEST(request.filter.match_paths());

  build(op.refine_view);
  BOOST_TEST(view_size() == 1u);
  BOOST_TEST(
      view_paths() == reference_paths(
                          fsdb::RecordAttribute::Path,
                          fsdb::ViewFilter::terms({"D001"})
                              .kinds(fsdb::RecordKinds::Directories)
                              .case_sensitive(false)
                              .match_paths(true)));
}

BOOST_FIXTURE_TEST_CASE(search_options_map_to_filter, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  DatabaseOperator::FilterOptions options;
  options.directories = false;
  options.paths = false;
  session.SetFilterOptions(options);
  session.SetSearchTerm("f001");
  BOOST_REQUIRE(op.refine_view.size() == 1u);
  auto const& filter = op.refine_view[0].filter;
  BOOST_TEST((filter.kinds() == fsdb::RecordKinds::Files));
  BOOST_TEST(filter.case_sensitive());
  BOOST_TEST(!filter.match_paths());

  // Both together keep every kind, which isn't a narrowing of files, so it's
  // not a refinement of the results.
  options.directories = true;
  session.SetFilterOptions(options);
  build(op.refine_view);
  BOOST_REQUIRE(op.refine_view.size() == 1u);
  BOOST_TEST(op.refine_view[0].from != &session.GetView());
  BOOST_TEST((op.refine_view[0].filter.kinds() == fsdb::RecordKinds::All));
}

BOOST_FIXTURE_TEST_CASE(search_term_is_split_on_whitespace, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SetSearchTerm("  d001   f002\t");
  BOOST_REQUIRE(op.refine_view.size() == 1u);
  BOOST_TEST(
      (op.refine_view[0].filter.terms() ==
       std::vector<std::string>{"d001", "f002"}));
  build(op.refine_view);
  BOOST_TEST(view_size() == 1u);
}

BOOST_FIXTURE_TEST_CASE(regex_search_is_one_expression, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  DatabaseOperator::FilterOptions options;
  options.regex = true;
  session.SetFilterOptions(options);
  session.SetSearchTerm("  d00(1|2) x?\t");
  BOOST_REQUIRE(op.refine_view.size() == 1u);
  auto const& filter = op.refine_view[0].filter;
  BOOST_TEST(filter.regex() == "d00(1|2) x?");
  BOOST_TEST(filter.terms().empty());
}

BOOST_FIXTURE_TEST_CASE(invalid_regex_shows_status_and_keeps_view, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  DatabaseOperator::FilterOptions options;
  options.regex = true;
  session.SetFilterOptions(options);
  session.SetSearchTerm("d00(");
  BOOST_TEST(op.total_requests() == 0u);
  BOOST_TEST(provider.errors.empty());
  BOOST_REQUIRE(!provider.statuses.empty());
  BOOST_TEST(provider.statuses.back().contains("Invalid regular expression"));
  BOOST_TEST(view_paths() == path_ordinal_paths());

  // Back to the search shown, which clears the status without building.
  session.SetSearchTerm("");
  BOOST_TEST(op.total_requests() == 0u);
  BOOST_TEST(provider.statuses.back().empty());

  session.SetSearchTerm("d00(1)");
  BOOST_TEST(op.refine_view.size() == 1u);
}

BOOST_FIXTURE_TEST_CASE(terms_while_building_run_latest, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SetSearchTerm("d");
  session.SetSearchTerm("d0");
  session.SetSearchTerm("d00");
  BOOST_REQUIRE(op.refine_view.size() == 1u);
  BOOST_TEST(op.refine_view[0].filter.terms() == std::vector<std::string>{"d"});

  // One more build for the latest, which only narrows the view just built.
  build(op.refine_view);
  BOOST_TEST(op.make_view.empty());
  BOOST_REQUIRE(op.refine_view.size() == 1u);
  BOOST_TEST(op.refine_view[0].from == &session.GetView());
  BOOST_TEST(op.refine_view[0].filter.terms() == std::vector<std::string>{"d00"});
  build(op.refine_view);
  BOOST_TEST(op.refine_view.empty());
  BOOST_TEST(op.make_view.empty());
  BOOST_TEST(
      view_paths() ==
      reference_paths(fsdb::RecordAttribute::Path, search_filter({"d00"})));
}

BOOST_FIXTURE_TEST_CASE(adding_a_term_refines_the_view, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SetSearchTerm("foo");
  build_next();
  release_all();

  session.SetSearchTerm("foo bar");
  BOOST_TEST(op.make_view.empty());
  BOOST_REQUIRE(op.refine_view.size() == 1u);
  BOOST_TEST(op.refine_view[0].from == &session.GetView());
  BOOST_TEST(op.refine_view[0].database == &mutable_db());
  BOOST_TEST((op.refine_view[0].filter == search_filter({"foo", "bar"})));
  build(op.refine_view);
  release_all();
  BOOST_TEST(
      view_paths() == reference_paths(
                          fsdb::RecordAttribute::Path,
                          search_filter({"foo", "bar"})));
}

BOOST_FIXTURE_TEST_CASE(lengthening_a_term_refines_the_view, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SetSearchTerm("d00");
  build_next();
  release_all();

  session.SetSearchTerm("d001");
  BOOST_TEST(op.make_view.empty());
  BOOST_REQUIRE(op.refine_view.size() == 1u);
  BOOST_TEST(op.refine_view[0].from == &session.GetView());
  BOOST_TEST(op.refine_view[0].filter.terms() == std::vector<std::string>{"d001"});
  build(op.refine_view);
  BOOST_TEST(
      view_paths() ==
      reference_paths(fsdb::RecordAttribute::Path, search_filter({"d001"})));
}

BOOST_FIXTURE_TEST_CASE(first_term_refines_the_unfiltered_view, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SetSearchTerm("foo");
  BOOST_TEST(op.make_view.empty());
  BOOST_REQUIRE(op.refine_view.size() == 1u);
  BOOST_TEST(op.refine_view[0].from == &session.GetView());
  build(op.refine_view);
  // The unfiltered view is kept for later searches rather than released.
  BOOST_TEST(op.release_view.empty());
}

BOOST_FIXTURE_TEST_CASE(removing_a_term_without_a_base_makes_a_view, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  search_without_base("d00 f");

  session.SetSearchTerm("d00");
  BOOST_TEST(op.refine_view.empty());
  BOOST_REQUIRE(op.make_view.size() == 1u);
  BOOST_TEST(op.make_view[0].sort == fsdb::RecordAttribute::Size);
  BOOST_TEST(op.make_view[0].filter->terms() == std::vector<std::string>{"d00"});
  build(op.make_view);
  BOOST_TEST(
      view_paths() ==
      reference_paths(fsdb::RecordAttribute::Size, search_filter({"d00"})));
}

BOOST_FIXTURE_TEST_CASE(
    matching_case_insensitively_without_a_base_makes_a_view,
    SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  search_without_base("D001");
  BOOST_TEST(view_size() == 0u);

  DatabaseOperator::FilterOptions options;
  options.case_sensitive = false;
  session.SetFilterOptions(options);
  BOOST_TEST(op.refine_view.empty());
  BOOST_REQUIRE(op.make_view.size() == 1u);
  BOOST_TEST(!op.make_view[0].filter->case_sensitive());
  build(op.make_view);
  BOOST_TEST(view_size() > 0u);
}

BOOST_FIXTURE_TEST_CASE(removing_a_term_refines_the_base_view, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SetSearchTerm("d00 f");
  build_next();
  release_all();

  session.SetSearchTerm("d00");
  BOOST_TEST(op.make_view.empty());
  BOOST_REQUIRE(op.refine_view.size() == 1u);
  // Not the results of the last search, which don't have everything it needs.
  BOOST_TEST(op.refine_view[0].from != &session.GetView());
  BOOST_TEST(op.refine_view[0].filter.terms() == std::vector<std::string>{"d00"});
  build(op.refine_view);
  BOOST_TEST(
      view_paths() ==
      reference_paths(fsdb::RecordAttribute::Path, search_filter({"d00"})));
}

BOOST_FIXTURE_TEST_CASE(matching_case_insensitively_refines_the_base_view, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SetSearchTerm("D001");
  build_next();
  release_all();
  BOOST_TEST(view_size() == 0u);

  DatabaseOperator::FilterOptions options;
  options.case_sensitive = false;
  session.SetFilterOptions(options);
  BOOST_TEST(op.make_view.empty());
  BOOST_REQUIRE(op.refine_view.size() == 1u);
  BOOST_TEST(op.refine_view[0].from != &session.GetView());
  build(op.refine_view);
  BOOST_TEST(view_size() > 0u);
}

BOOST_FIXTURE_TEST_CASE(non_narrowing_search_by_name_refines_the_base_view, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true, true));
  session.SortBy(fsdb::RecordAttribute::Name);
  build(op.make_view);
  release_all();

  session.SetSearchTerm("foo bar");
  BOOST_REQUIRE(op.refine_view.size() == 1u);
  BOOST_TEST(op.refine_view[0].from == &session.GetView());
  build(op.refine_view);
  release_all();

  session.SetSearchTerm("foo");
  BOOST_TEST(op.make_view.empty());
  BOOST_REQUIRE(op.refine_view.size() == 1u);
  BOOST_TEST(op.refine_view[0].from != &session.GetView());
  BOOST_TEST(op.refine_view[0].filter.terms() == std::vector<std::string>{"foo"});
  build(op.refine_view);
  BOOST_TEST(session.GetSortColumn() == fsdb::RecordAttribute::Name);
  BOOST_TEST(
      view_paths() ==
      reference_paths(fsdb::RecordAttribute::Name, search_filter({"foo"})));

  // Again with results, which are in the order of the name.
  session.SetSearchTerm("d00 f0");
  build_next();
  session.SetSearchTerm("d00");
  BOOST_REQUIRE(op.refine_view.size() == 1u);
  BOOST_TEST(op.refine_view[0].from != &session.GetView());
  build(op.refine_view);
  BOOST_TEST(
      view_paths() ==
      reference_paths(fsdb::RecordAttribute::Name, search_filter({"d00"})));
  BOOST_TEST(view_sort() == fsdb::RecordAttribute::Name);
}

BOOST_FIXTURE_TEST_CASE(sorting_a_search_makes_a_view_and_releases_the_base, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SetSearchTerm("f");
  build_next();
  release_all();

  // The records are in another order, so they're not found in the views.
  session.SortBy(fsdb::RecordAttribute::Size);
  BOOST_TEST(op.refine_view.empty());
  BOOST_REQUIRE(op.make_view.size() == 1u);
  BOOST_TEST(op.make_view[0].sort == fsdb::RecordAttribute::Size);
  BOOST_REQUIRE(op.make_view[0].filter);
  BOOST_TEST(op.make_view[0].filter->terms() == std::vector<std::string>{"f"});
  // Nothing is released while it's in use.
  BOOST_TEST(op.release_view.empty());
  build(op.make_view);
  BOOST_TEST(session.GetSortColumn() == fsdb::RecordAttribute::Size);
  BOOST_TEST(session.IsSortAscending());

  // The search results shown before, and the unfiltered view in the old order.
  BOOST_REQUIRE(op.release_view.size() == 2u);
  for(auto const& release : op.release_view) {
    BOOST_TEST(release.view.sort_attribute() == fsdb::RecordAttribute::Path);
    BOOST_TEST(release.database == &mutable_db());
  }
  BOOST_TEST(op.release_view[0].view.filter() != nullptr);
  BOOST_TEST(op.release_view[1].view.filter() == nullptr);
  release_all();

  // A search that doesn't narrow this one has no base to search.
  session.SetSearchTerm("d00");
  BOOST_TEST(op.refine_view.empty());
  BOOST_REQUIRE(op.make_view.size() == 1u);
  BOOST_TEST(op.make_view[0].sort == fsdb::RecordAttribute::Size);
}

BOOST_FIXTURE_TEST_CASE(clearing_term_shows_the_base_view, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true, true));
  session.SortBy(fsdb::RecordAttribute::Name);
  build(op.make_view);
  release_all();
  session.SetSearchTerm("f");
  build_next();
  auto const filtered = view_size();
  BOOST_TEST(filtered < path_ordinal_paths().size());
  // The view of every record is kept rather than released.
  BOOST_TEST(op.release_view.empty());

  int const updates = provider.view_updates;
  session.SetSearchTerm("");
  // Nothing is built or searched, and the base is shown straight away.
  BOOST_TEST(op.make_view.empty());
  BOOST_TEST(op.refine_view.empty());
  BOOST_TEST(provider.view_updates == updates + 1);
  BOOST_TEST(view_size() == path_ordinal_paths().size());
  BOOST_TEST(view_sort() == fsdb::RecordAttribute::Name);
  BOOST_TEST(view_paths() == reference_paths(fsdb::RecordAttribute::Name));
  BOOST_TEST(session.GetSortColumn() == fsdb::RecordAttribute::Name);
  // The search results were released, and the base is the view now.
  BOOST_TEST(op.release_view.size() == 1u);
  release_all();

  // Searching again starts from it.
  session.SetSearchTerm("f");
  BOOST_REQUIRE(op.refine_view.size() == 1u);
  BOOST_TEST(op.refine_view[0].from == &session.GetView());
}

BOOST_FIXTURE_TEST_CASE(clearing_term_without_a_base_makes_a_view, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  search_without_base("f");

  auto const filtered = view_size();
  session.SetSearchTerm("");
  // The search results stay until the view is built.
  BOOST_TEST(view_size() == filtered);
  BOOST_REQUIRE(op.make_view.size() == 1u);
  BOOST_TEST(op.make_view[0].sort == fsdb::RecordAttribute::Size);
  BOOST_TEST(!op.make_view[0].filter);
  build(op.make_view);
  BOOST_TEST(view_size() == path_ordinal_paths().size());
  BOOST_TEST(view_sort() == fsdb::RecordAttribute::Size);
  BOOST_TEST(view_paths() == reference_paths(fsdb::RecordAttribute::Size));
}

BOOST_FIXTURE_TEST_CASE(clearing_term_shows_path_ordinal, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SetSearchTerm("f");
  build_next();
  session.SetSearchTerm("");
  BOOST_TEST(op.make_view.empty());
  BOOST_TEST(view_paths() == path_ordinal_paths());
  // Reads the path ordinal rather than copying it.
  BOOST_TEST(view_is_alias());
}

BOOST_FIXTURE_TEST_CASE(sort_while_searching_runs_after_the_search, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SetSearchTerm("f");
  BOOST_REQUIRE(op.refine_view.size() == 1u);

  session.SortBy(fsdb::RecordAttribute::ModifiedDate);
  BOOST_TEST(op.refine_view.size() == 1u);
  BOOST_TEST(op.make_view.empty());

  build(op.refine_view);
  BOOST_REQUIRE(op.make_view.size() == 1u);
  BOOST_TEST(op.make_view[0].sort == fsdb::RecordAttribute::ModifiedDate);
  BOOST_TEST(op.make_view[0].filter->terms() == std::vector<std::string>{"f"});
  build(op.make_view);
  BOOST_TEST(session.GetSortColumn() == fsdb::RecordAttribute::ModifiedDate);
  BOOST_TEST(session.IsSortAscending());
}

BOOST_FIXTURE_TEST_CASE(sort_during_search_is_not_lost, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true, true));
  session.SetSearchTerm("f");
  BOOST_REQUIRE(op.refine_view.size() == 1u);
  session.SortBy(fsdb::RecordAttribute::Name);
  BOOST_TEST(op.refine_view.size() == 1u);

  build(op.refine_view);
  BOOST_REQUIRE(op.make_view.size() == 1u);
  build(op.make_view);
  BOOST_TEST(session.GetSortColumn() == fsdb::RecordAttribute::Name);
  BOOST_TEST(
      view_paths() ==
      reference_paths(fsdb::RecordAttribute::Name, search_filter({"f"})));
}

BOOST_FIXTURE_TEST_CASE(sort_direction_applies_to_search_results, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SetSearchTerm("f");
  build_next();
  release_all();
  session.SortBy(fsdb::RecordAttribute::Path);
  BOOST_TEST(!session.IsSortAscending());
  BOOST_TEST(op.total_requests() == 0u);
}

BOOST_FIXTURE_TEST_CASE(search_failure_shows_error_once, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SetSearchTerm("x");
  fail(op.refine_view);
  BOOST_REQUIRE(provider.errors.size() == 1u);
  BOOST_TEST(provider.errors[0].contains("Failed to search"));

  // Not tried again.
  session.SetSearchTerm("x");
  session.SortBy(fsdb::RecordAttribute::Path);
  session.SortBy(fsdb::RecordAttribute::Path);
  BOOST_TEST(op.total_requests() == 0u);
  BOOST_TEST(provider.errors.size() == 1u);

  session.SetSearchTerm("y");
  BOOST_TEST(op.refine_view.size() == 1u);
}

// A failed build leaves the view shown, and what it was built for, as they
// were, so the next one is a refinement only if it's of that.
BOOST_FIXTURE_TEST_CASE(search_after_failed_search_refines_what_is_shown, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SetSearchTerm("d00");
  build_next();
  release_all();
  session.SetSearchTerm("f");
  fail(op.refine_view);
  BOOST_REQUIRE(provider.errors.size() == 1u);

  // Narrows the failed search, but not the view the session shows, so it
  // searches the base.
  session.SetSearchTerm("f f0");
  BOOST_TEST(op.make_view.empty());
  BOOST_REQUIRE(op.refine_view.size() == 1u);
  BOOST_TEST(op.refine_view[0].from != &session.GetView());
  build(op.refine_view);
  BOOST_TEST(provider.errors.size() == 1u);
  BOOST_TEST(
      view_paths() ==
      reference_paths(fsdb::RecordAttribute::Path, search_filter({"f", "f0"})));
}

BOOST_FIXTURE_TEST_CASE(files_and_directories_off_with_term_keeps_nothing, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  BOOST_TEST(view_size() > 0u);
  DatabaseOperator::FilterOptions options;
  options.files = false;
  options.directories = false;
  session.SetFilterOptions(options);
  // Without a term, every record is kept whatever the options.
  BOOST_TEST(op.total_requests() == 0u);
  BOOST_TEST(view_size() > 0u);

  int const updates = provider.view_updates;
  session.SetSearchTerm("f");
  BOOST_TEST(op.make_view.empty());
  BOOST_TEST(op.refine_view.empty());
  BOOST_TEST(view_size() == 0u);
  BOOST_TEST(provider.view_updates == updates + 1);
  // The view that was shown is released.
  BOOST_TEST(op.release_view.size() == 1u);
  release_all();
  BOOST_TEST(provider.statuses.back().empty());

  // Searching for something else is no different.
  session.SetSearchTerm("f001");
  BOOST_TEST(op.total_requests() == 0u);
  BOOST_TEST(view_size() == 0u);

  options.files = true;
  session.SetFilterOptions(options);
  BOOST_TEST(op.refine_view.empty());
  BOOST_REQUIRE(op.make_view.size() == 1u);
  BOOST_TEST((op.make_view[0].filter->kinds() == fsdb::RecordKinds::Files));
  build(op.make_view);
  BOOST_TEST(view_size() > 0u);
}

// Changes -----------------------------------------------------------------------

BOOST_FIXTURE_TEST_CASE(poll_applies_changes_and_updates_view, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true, true));
  BOOST_REQUIRE(op.get_changes_since.size() == 1u);
  BOOST_CHECK_EQUAL(op.get_changes_since.front().request.since, 0u);

  take_baseline();

  // Poll timer is scheduled on UI event loop
  BOOST_REQUIRE(provider.has_timer());
  BOOST_CHECK_EQUAL(provider.timer_delay.count(), 1000);
  provider.fire_timer();

  // Subsequent check for changes
  BOOST_REQUIRE(op.get_changes_since.size() == 1u);
  BOOST_CHECK_EQUAL(op.get_changes_since.front().request.since, 100u);

  fission_daemon::ChangesSinceResponse update_resp;
  update_resp.footer.last_change_id = 105;
  fission_daemon::ChangeRecord change;
  change.change_type = fission_daemon::ChangeRecord::RecordChangeType::Create;
  change.path = "/new_file.txt";
  update_resp.changes.push_back(change);
  complete(op.get_changes_since, update_resp);

  BOOST_REQUIRE(op.apply_changes.size() == 1u);
  BOOST_CHECK_EQUAL(op.apply_changes.front().changes.size(), 1u);
  BOOST_TEST(provider.view_changes.empty());

  // The worker changes the database, which keeps the view up to date.
  auto const size = view_size();
  auto const added = add_file("new_file.txt");
  complete(op.apply_changes, fission::ui::DatabaseChange::Changed);

  BOOST_TEST(view_size() == size + 1);
  BOOST_TEST(view_paths() == path_ordinal_paths());
  BOOST_REQUIRE(provider.view_changes.size() == 1u);
  auto const& changes = provider.view_changes[0];
  BOOST_TEST(!changes.reset);
  BOOST_REQUIRE(changes.edits.size() == 1u);
  BOOST_TEST((changes.edits[0].kind == fsdb::ViewEdit::Kind::Inserted));
  BOOST_REQUIRE(view_position(added));
  BOOST_TEST(changes.edits[0].position == *view_position(added));
  BOOST_CHECK(provider.has_timer());
  // The changes are taken once.
  BOOST_TEST(op.make_view.empty());
}

// Changes the daemon couldn't fit in one response are asked for again as soon
// as those it sent are applied, then polling goes back to its interval.
BOOST_FIXTURE_TEST_CASE(poll_asks_again_straight_away_for_more_changes, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true, true));
  take_baseline();
  BOOST_REQUIRE(provider.has_timer());
  provider.fire_timer();

  fission_daemon::ChangesSinceResponse page;
  page.footer.last_change_id = 105;
  page.footer.more = true;
  fission_daemon::ChangeRecord change;
  change.change_type = fission_daemon::ChangeRecord::RecordChangeType::Create;
  change.path = "/new_file.txt";
  page.changes.push_back(change);
  complete(op.get_changes_since, page);
  // Nothing more is asked for while the page is applied.
  BOOST_TEST(op.get_changes_since.empty());
  complete(op.apply_changes, fission::ui::DatabaseChange::Changed);

  BOOST_REQUIRE(provider.has_timer());
  BOOST_TEST(provider.timer_delay.count() < 1000);
  provider.fire_timer();
  BOOST_REQUIRE(op.get_changes_since.size() == 1u);
  BOOST_TEST(op.get_changes_since.front().request.since == 105u);

  // A page with nothing collected in it, but more after.
  fission_daemon::ChangesSinceResponse empty_page;
  empty_page.footer.last_change_id = 110;
  empty_page.footer.more = true;
  complete(op.get_changes_since, empty_page);
  BOOST_REQUIRE(provider.has_timer());
  BOOST_TEST(provider.timer_delay.count() < 1000);
  provider.fire_timer();
  BOOST_REQUIRE(op.get_changes_since.size() == 1u);
  BOOST_TEST(op.get_changes_since.front().request.since == 110u);

  fission_daemon::ChangesSinceResponse last;
  last.footer.last_change_id = 120;
  complete(op.get_changes_since, last);
  BOOST_REQUIRE(provider.has_timer());
  BOOST_TEST(provider.timer_delay.count() == 1000);
}

// A failed poll doesn't keep asking straight away.
BOOST_FIXTURE_TEST_CASE(poll_error_goes_back_to_interval, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true, true));
  take_baseline();
  provider.fire_timer();
  fission_daemon::ChangesSinceResponse empty_page;
  empty_page.footer.last_change_id = 105;
  empty_page.footer.more = true;
  complete(op.get_changes_since, empty_page);
  BOOST_TEST(provider.timer_delay.count() < 1000);

  provider.fire_timer();
  BOOST_REQUIRE(op.get_changes_since.size() == 1u);
  fail(op.get_changes_since);
  BOOST_REQUIRE(provider.has_timer());
  BOOST_TEST(provider.timer_delay.count() == 1000);
}

BOOST_FIXTURE_TEST_CASE(changes_to_a_searched_view_are_reported, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SetSearchTerm("f001");
  build_next();
  release_all();
  take_baseline();
  poll_for_change();

  auto const size = view_size();
  auto const added = add_file("f001x");
  complete(op.apply_changes, fission::ui::DatabaseChange::Changed);

  BOOST_TEST(view_size() == size + 1);
  BOOST_REQUIRE(provider.view_changes.size() == 1u);
  BOOST_REQUIRE(provider.view_changes[0].edits.size() == 1u);
  BOOST_TEST(
      (provider.view_changes[0].edits[0].kind == fsdb::ViewEdit::Kind::Inserted));
  BOOST_REQUIRE(view_position(added));
  BOOST_TEST(provider.view_changes[0].edits[0].position == *view_position(added));
}

BOOST_FIXTURE_TEST_CASE(changes_outside_the_view_are_not_reported, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SetSearchTerm("f001");
  build_next();
  release_all();
  int const updates = provider.view_updates;
  auto const before = view_paths();
  take_baseline();
  poll_for_change();

  add_file("unrelated.txt");
  complete(op.apply_changes, fission::ui::DatabaseChange::Changed);

  BOOST_TEST(provider.view_changes.empty());
  BOOST_TEST(provider.view_updates == updates);
  BOOST_TEST(view_paths() == before);
  BOOST_TEST(provider.has_timer());
}

BOOST_FIXTURE_TEST_CASE(changes_with_a_sorted_view_are_reported_in_its_order, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SortBy(fsdb::RecordAttribute::Size);
  build(op.make_view);
  release_all();
  session.SortBy(fsdb::RecordAttribute::Size); // Descending
  BOOST_REQUIRE(!session.IsSortAscending());
  take_baseline();
  poll_for_change();

  auto const added = add_file("big.bin", 1'000'000'000);
  complete(op.apply_changes, fission::ui::DatabaseChange::Changed);

  // Positions are in the view's order, which is ascending whatever the
  // direction it's read in. The view isn't built again.
  BOOST_TEST(op.make_view.empty());
  BOOST_TEST(session.GetSortColumn() == fsdb::RecordAttribute::Size);
  BOOST_TEST(!session.IsSortAscending());
  BOOST_REQUIRE(provider.view_changes.size() == 1u);
  BOOST_REQUIRE(provider.view_changes[0].edits.size() == 1u);
  BOOST_TEST(
      (provider.view_changes[0].edits[0].kind == fsdb::ViewEdit::Kind::Inserted));
  BOOST_REQUIRE(view_position(added));
  BOOST_TEST(provider.view_changes[0].edits[0].position == *view_position(added));
  BOOST_TEST(view_position(added) == view_size() - 1);
}

BOOST_FIXTURE_TEST_CASE(changes_wait_for_build, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  take_baseline();

  session.SortBy(fsdb::RecordAttribute::Size);
  BOOST_REQUIRE(op.make_view.size() == 1u);

  poll_for_change();

  // The view is installed before the database changes, so it keeps up.
  BOOST_TEST(op.apply_changes.empty());
  build(op.make_view);
  BOOST_TEST(op.apply_changes.size() == 1u);
}

BOOST_FIXTURE_TEST_CASE(build_waits_for_changes, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  take_baseline();
  poll_for_change();
  BOOST_REQUIRE(op.apply_changes.size() == 1u);

  session.SortBy(fsdb::RecordAttribute::Size);
  session.SetSearchTerm("f");
  BOOST_TEST(op.make_view.empty());
  BOOST_TEST(op.refine_view.empty());

  complete(op.apply_changes, fission::ui::DatabaseChange::Changed);
  BOOST_TEST(provider.has_timer());
  // One build, for the sort and the search together.
  BOOST_REQUIRE(op.make_view.size() == 1u);
  BOOST_TEST(op.make_view[0].sort == fsdb::RecordAttribute::Size);
  BOOST_REQUIRE(op.make_view[0].filter);
  BOOST_TEST(op.make_view[0].filter->terms() == std::vector<std::string>{"f"});
}

BOOST_FIXTURE_TEST_CASE(poll_without_database_changes_leaves_view, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SetSearchTerm("f");
  build_next();
  release_all();
  int const updates = provider.view_updates;

  take_baseline();
  poll_for_change();
  BOOST_REQUIRE(op.apply_changes.size() == 1u);
  complete(op.apply_changes, fission::ui::DatabaseChange::Unchanged);

  // Nothing to build or redraw, but polling carries on.
  BOOST_TEST(op.total_requests() == 0u);
  BOOST_TEST(provider.view_changes.empty());
  BOOST_TEST(provider.view_updates == updates);
  BOOST_TEST(provider.has_timer());
}

BOOST_FIXTURE_TEST_CASE(poll_keeps_sort, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true, true));
  session.SortBy(fsdb::RecordAttribute::Name);
  build(op.make_view);
  release_all();
  session.SortBy(fsdb::RecordAttribute::Name); // Descending
  BOOST_REQUIRE(!session.IsSortAscending());
  take_baseline();
  poll_for_change();

  add_file("new_file.txt");
  complete(op.apply_changes, fission::ui::DatabaseChange::Changed);

  BOOST_TEST(op.total_requests() == 0u);
  BOOST_TEST(session.GetSortColumn() == fsdb::RecordAttribute::Name);
  BOOST_TEST(!session.IsSortAscending());
  BOOST_TEST(view_paths() == reference_paths(fsdb::RecordAttribute::Name));
}

BOOST_FIXTURE_TEST_CASE(reloading_database_builds_a_new_view, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SetSearchTerm("f");
  build_next();
  release_all();
  int const updates = provider.view_updates;

  reload(make_test_database(2, 3, true));

  // Replacing the database emptied the view, so nothing is shown until a new
  // one is built, and it's built for the same search.
  BOOST_TEST(!view_valid());
  BOOST_TEST(view_size() == 0u);
  BOOST_TEST(provider.view_updates > updates);
  BOOST_REQUIRE(op.make_view.size() == 1u);
  BOOST_TEST(op.refine_view.empty());
  BOOST_REQUIRE(op.make_view[0].filter);
  BOOST_TEST(op.make_view[0].filter->terms() == std::vector<std::string>{"f"});

  build(op.make_view);
  BOOST_TEST(view_valid());
  BOOST_TEST(view_size() == 6u);
  BOOST_TEST(
      view_paths() ==
      reference_paths(fsdb::RecordAttribute::Path, search_filter({"f"})));
}

BOOST_FIXTURE_TEST_CASE(reloading_database_releases_the_base_view, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SetSearchTerm("d00");
  build_next();
  release_all();

  reload(make_test_database(2, 3, true));

  // The base, and the view, were emptied with the old database, and the base
  // isn't searched for the new one. It's released once the new view is
  // installed, as a build could still have been refining from it.
  BOOST_TEST(op.release_view.empty());
  BOOST_REQUIRE(op.make_view.size() == 1u);
  BOOST_TEST(op.refine_view.empty());
  build(op.make_view);
  BOOST_REQUIRE(op.release_view.size() == 1u);
  BOOST_TEST(!op.release_view[0].view.valid());
  release_all();

  // The new view is of the search, so another one that doesn't narrow it has
  // no base to refine.
  session.SetSearchTerm("f");
  BOOST_TEST(op.refine_view.empty());
  BOOST_REQUIRE(op.make_view.size() == 1u);
  BOOST_TEST(op.make_view[0].filter->terms() == std::vector<std::string>{"f"});
  build(op.make_view);
  BOOST_TEST(
      view_paths() ==
      reference_paths(fsdb::RecordAttribute::Path, search_filter({"f"})));
}

BOOST_FIXTURE_TEST_CASE(rescan_releases_the_base_view, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true, true));
  session.SetSearchTerm("d00");
  build_next();
  release_all();
  take_baseline();
  begin_rescan();
  finish_scan(make_test_database(2, 3, true, true));

  // The base was emptied with the old database. A build could still have
  // been refining from it, so it's released once the new view is installed.
  BOOST_TEST(op.release_view.empty());
  BOOST_REQUIRE(op.make_view.size() == 1u);
  build(op.make_view);
  BOOST_TEST(view_valid());
  BOOST_REQUIRE(op.release_view.size() == 1u);
  BOOST_TEST(!op.release_view[0].view.valid());
  release_all();

  session.SetSearchTerm("f");
  BOOST_TEST(op.refine_view.empty());
  BOOST_TEST(op.make_view.size() == 1u);
}

BOOST_FIXTURE_TEST_CASE(
    refining_the_base_when_database_is_replaced_shows_no_error,
    SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SetSearchTerm("d00");
  build_next();
  release_all();

  // Not narrowing, so it refines the base.
  session.SetSearchTerm("f");
  BOOST_REQUIRE(op.refine_view.size() == 1u);
  BOOST_TEST(op.refine_view[0].from != &session.GetView());

  reload(make_test_database(2, 3, true));
  // The refine still reads the base, so it isn't released yet.
  BOOST_TEST(op.release_view.empty());

  // The search fails because what it was reading was emptied.
  fail(op.refine_view);
  BOOST_TEST(provider.errors.empty());
  // A view of the new database is built for the latest search.
  release_all();
  BOOST_REQUIRE(op.make_view.size() == 1u);
  BOOST_TEST(op.make_view[0].filter->terms() == std::vector<std::string>{"f"});
  build(op.make_view);
  BOOST_TEST(provider.errors.empty());
  BOOST_TEST(view_valid());
}

BOOST_FIXTURE_TEST_CASE(refining_while_database_loads_shows_no_error, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SetSearchTerm("d00");
  build_next();
  release_all();
  session.SetSearchTerm("f");
  BOOST_REQUIRE(op.refine_view.size() == 1u);

  session.SetSelectedVolumes({kInternal, kRemovable});
  // The database hasn't been replaced yet, so the failure is put down to it
  // being about to be.
  fail(op.refine_view);
  BOOST_TEST(provider.errors.empty());
  BOOST_TEST(op.make_view.empty());
}

BOOST_FIXTURE_TEST_CASE(loading_database_waits_for_database_to_build_view, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SetSelectedVolumes({kInternal, kRemovable});
  BOOST_REQUIRE(op.load_database.size() == 1u);
  // The new database isn't ready, so searching it waits.
  session.SetSearchTerm("f");
  session.SortBy(fsdb::RecordAttribute::Path);
  BOOST_TEST(op.make_view.empty());
  BOOST_TEST(op.refine_view.empty());
}

BOOST_FIXTURE_TEST_CASE(rescan_builds_a_new_view, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true, true));
  take_baseline();
  begin_rescan();
  // Nothing is built while the scan changes the database.
  BOOST_TEST(op.make_view.empty());
  finish_scan(make_test_database(2, 3, true, true));

  BOOST_TEST(view_size() == 0u);
  BOOST_REQUIRE(op.make_view.size() == 1u);
  build(op.make_view);
  BOOST_TEST(view_size() == 9u);
  BOOST_TEST(view_paths() == path_ordinal_paths());
}

BOOST_FIXTURE_TEST_CASE(scan_failure_builds_a_view_of_what_there_is, SessionFixture) {
  discover();
  fail(op.load_database);
  complete(op.save_database);
  fail(op.add_paths);
  BOOST_REQUIRE(op.make_view.size() == 1u);
  build(op.make_view);
  BOOST_TEST(view_valid());
}

BOOST_FIXTURE_TEST_CASE(poll_triggers_rescan_when_since_too_old, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true, true));
  BOOST_REQUIRE(op.get_changes_since.size() == 1u);

  fission_daemon::ChangesSinceResponse baseline;
  baseline.footer.last_change_id = 100;
  complete(op.get_changes_since, baseline);

  BOOST_REQUIRE(provider.has_timer());
  provider.fire_timer();

  BOOST_REQUIRE(op.get_changes_since.size() == 1u);

  fission_daemon::ChangesSinceResponse too_old;
  too_old.header.error_code = fission_daemon::ChangesSinceHeader::ErrorCode::SinceTooOld;
  too_old.footer.last_change_id = 500;
  complete(op.get_changes_since, too_old);

  // The database is recreated rather than appended to.
  BOOST_TEST(view_size() == 0u);
  BOOST_REQUIRE(op.save_database.size() == 1u);
  BOOST_TEST(op.save_database[0].header.mount_points.empty());
  complete(op.save_database);
  BOOST_CHECK(op.add_paths.size() == 1u);
}

BOOST_FIXTURE_TEST_CASE(rescan_waits_for_build, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  fission_daemon::ChangesSinceResponse baseline;
  baseline.footer.last_change_id = 100;
  complete(op.get_changes_since, baseline);

  session.SortBy(fsdb::RecordAttribute::Size);
  BOOST_REQUIRE(op.make_view.size() == 1u);

  provider.fire_timer();
  fission_daemon::ChangesSinceResponse too_old;
  too_old.header.error_code = fission_daemon::ChangesSinceHeader::ErrorCode::SinceTooOld;
  complete(op.get_changes_since, too_old);
  BOOST_TEST(op.save_database.empty());

  build(op.make_view);
  BOOST_TEST(op.save_database.size() == 1u);
}

// Saving ----------------------------------------------------------------------

BOOST_FIXTURE_TEST_CASE(load_resumes_from_saved_change_id, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true), file_header(42));
  // Polls straight away to catch up, rather than taking a baseline.
  BOOST_REQUIRE(op.get_changes_since.size() == 1u);
  BOOST_TEST(op.get_changes_since[0].request.since == 42u);
}

BOOST_FIXTURE_TEST_CASE(cloud_storage_is_excluded_unless_selected, SessionFixture) {
  discover({kInternal, kRemovable, kCloud});
  // Only internal volumes are selected at first.
  BOOST_TEST(
      session.GetSelectedVolumes() == std::vector<VolumeInformation>{kInternal});
  fail(op.load_database);
  complete(op.save_database);
  BOOST_REQUIRE(op.add_paths.size() == 1u);
  BOOST_TEST(op.add_paths[0].paths == std::vector<std::string>{"/"});
  // Other volumes aren't listed, as scans don't cross into them.
  BOOST_TEST(
      op.add_paths[0].excluded_paths ==
      std::vector<std::string>{kCloud.mount_point().string()});
  op.add_paths.clear();

  // Selected, it's a root of its own. It's still left out of the scan of /,
  // so it isn't scanned twice, but a root is never excluded.
  session.SetSelectedVolumes({kInternal, kCloud});
  fail(op.load_database);
  complete(op.save_database);
  BOOST_REQUIRE(op.add_paths.size() == 1u);
  BOOST_TEST(
      op.add_paths[0].paths ==
      (std::vector<std::string>{"/", kCloud.mount_point().string()}));
  BOOST_TEST(
      op.add_paths[0].excluded_paths ==
      std::vector<std::string>{kCloud.mount_point().string()});
}

BOOST_FIXTURE_TEST_CASE(load_with_different_exclusions_rescans, SessionFixture) {
  session.Start();
  complete(op.discover_volumes, std::vector<VolumeInformation>{kInternal, kCloud});
  // Saved before the cloud storage folder was excluded.
  complete(op.load_database, file_header(42));
  BOOST_TEST(log.logged("different volumes"));
  BOOST_TEST(op.get_changes_since.empty());
}

BOOST_FIXTURE_TEST_CASE(polls_leave_out_exclusions, SessionFixture) {
  session.SetIndexSettings(settings_of(make_test_database(kDirs, kFiles, true)));
  session.Start();
  complete(op.discover_volumes, std::vector<VolumeInformation>{kInternal, kCloud});
  fission_daemon::DatabaseFileHeader header = file_header(42);
  header.excluded_paths = {kCloud.mount_point().string()};
  BOOST_REQUIRE(op.load_database.size() == 1u);
  {
    auto writer = op.load_database.front().database->writer();
    *writer = make_test_database(kDirs, kFiles, true);
  }
  complete(op.load_database, header);
  BOOST_TEST(!log.logged("different volumes"));
  BOOST_REQUIRE(op.get_changes_since.size() == 1u);
  BOOST_TEST(
      op.get_changes_since[0].request.excluded_paths == header.excluded_paths);
}

BOOST_FIXTURE_TEST_CASE(load_for_different_volumes_rescans, SessionFixture) {
  fission_daemon::DatabaseFileHeader header = file_header(42);
  header.mount_points = {"/", "/Volumes/Removable"};
  start_unbuilt(make_test_database(kDirs, kFiles, true), header);
  BOOST_TEST(log.logged("different volumes"));
  BOOST_TEST(op.get_changes_since.empty());
  BOOST_REQUIRE(op.save_database.size() == 1u);
  complete(op.save_database);
  BOOST_TEST(op.add_paths.size() == 1u);
}

BOOST_FIXTURE_TEST_CASE(scan_resumes_from_daemon_change_id, SessionFixture) {
  discover();
  fail(op.load_database);
  complete(op.save_database);
  complete(op.add_paths, file_header(50));
  BOOST_REQUIRE(op.get_changes_since.size() == 1u);
  BOOST_TEST(op.get_changes_since[0].request.since == 50u);
}

BOOST_FIXTURE_TEST_CASE(scan_resumes_in_daemon_history, SessionFixture) {
  discover();
  fail(op.load_database);
  complete(op.save_database);
  auto header = file_header(50);
  header.history_ids = {"history"};
  complete(op.add_paths, header);
  BOOST_REQUIRE(op.get_changes_since.size() == 1u);
  BOOST_TEST(
      op.get_changes_since[0].request.history_ids ==
      std::vector<std::string>{"history"});
}

BOOST_FIXTURE_TEST_CASE(history_ids_are_sent_and_saved, SessionFixture) {
  session.SetMinSaveInterval(std::chrono::milliseconds(0));
  session.SetMaxSaveInterval(std::chrono::milliseconds(0));
  auto header = file_header(100);
  header.history_ids = {"history"};
  start(make_test_database(kDirs, kFiles, true), header);
  BOOST_REQUIRE(op.get_changes_since.size() == 1u);
  BOOST_TEST(
      op.get_changes_since[0].request.history_ids ==
      std::vector<std::string>{"history"});
  fission_daemon::ChangesSinceResponse nothing;
  nothing.footer.last_change_id = 100;
  nothing.footer.history_ids = {"history"};
  complete(op.get_changes_since, nothing);

  provider.fire_timer();
  fission_daemon::ChangesSinceResponse update;
  update.footer.last_change_id = 105;
  update.footer.history_ids = {"history"};
  fission_daemon::ChangeRecord change;
  change.path = "/new_file.txt";
  update.changes.push_back(change);
  complete(op.get_changes_since, update);
  complete(op.apply_changes, fission::ui::DatabaseChange::Changed);

  provider.fire_timer();
  BOOST_REQUIRE(op.save_database.size() == 1u);
  BOOST_TEST(
      op.save_database[0].header.history_ids ==
      std::vector<std::string>{"history"});
}

BOOST_FIXTURE_TEST_CASE(history_ids_are_filled_in_for_older_databases, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true), file_header(100));
  BOOST_REQUIRE(op.get_changes_since.size() == 1u);
  BOOST_TEST(op.get_changes_since[0].request.history_ids.empty());
  fission_daemon::ChangesSinceResponse nothing;
  nothing.footer.last_change_id = 100;
  nothing.footer.history_ids = {"history"};
  complete(op.get_changes_since, nothing);

  provider.fire_timer();
  BOOST_REQUIRE(op.get_changes_since.size() == 1u);
  BOOST_TEST(
      op.get_changes_since[0].request.history_ids ==
      std::vector<std::string>{"history"});
}

BOOST_FIXTURE_TEST_CASE(changes_are_saved_with_applied_change_id, SessionFixture) {
  session.SetMinSaveInterval(std::chrono::milliseconds(0));
  session.SetMaxSaveInterval(std::chrono::milliseconds(0));
  start(make_test_database(kDirs, kFiles, true));
  fission_daemon::ChangesSinceResponse baseline;
  baseline.footer.last_change_id = 100;
  complete(op.get_changes_since, baseline);

  poll_and_apply_change(105, fission::ui::DatabaseChange::Changed);
  BOOST_TEST(op.save_database.empty());

  // The next poll saves.
  provider.fire_timer();
  BOOST_REQUIRE(op.save_database.size() == 1u);
  BOOST_TEST(op.save_database[0].path == "test.db");
  BOOST_TEST(op.save_database[0].header.last_change_id == 105u);
  BOOST_TEST(
      op.save_database[0].header.mount_points == std::vector<std::string>{"/"});
  complete(op.save_database);

  // And only once.
  fission_daemon::ChangesSinceResponse nothing;
  nothing.footer.last_change_id = 110;
  complete(op.get_changes_since, nothing);
  provider.fire_timer();
  BOOST_TEST(op.save_database.empty());
}

BOOST_FIXTURE_TEST_CASE(unchanged_database_is_not_saved, SessionFixture) {
  session.SetMinSaveInterval(std::chrono::milliseconds(0));
  session.SetMaxSaveInterval(std::chrono::milliseconds(0));
  start(make_test_database(kDirs, kFiles, true));
  fission_daemon::ChangesSinceResponse baseline;
  baseline.footer.last_change_id = 100;
  complete(op.get_changes_since, baseline);

  poll_and_apply_change(105, fission::ui::DatabaseChange::Unchanged);
  provider.fire_timer();
  BOOST_TEST(op.save_database.empty());
}

BOOST_FIXTURE_TEST_CASE(save_waits_for_max_interval, SessionFixture) {
  session.SetMinSaveInterval(std::chrono::milliseconds(0));
  session.SetMaxSaveInterval(std::chrono::hours(1));
  start(make_test_database(kDirs, kFiles, true));
  fission_daemon::ChangesSinceResponse baseline;
  baseline.footer.last_change_id = 100;
  complete(op.get_changes_since, baseline);

  poll_and_apply_change(105, fission::ui::DatabaseChange::Changed);
  provider.fire_timer();
  BOOST_TEST(op.save_database.empty());
}

BOOST_FIXTURE_TEST_CASE(save_waits_for_change_threshold, SessionFixture) {
  session.SetMinSaveInterval(std::chrono::milliseconds(0));
  session.SetMaxSaveInterval(std::chrono::hours(1));
  session.SetSaveChangeThreshold(2);
  start(make_test_database(kDirs, kFiles, true));
  fission_daemon::ChangesSinceResponse baseline;
  baseline.footer.last_change_id = 100;
  complete(op.get_changes_since, baseline);

  // Batches that change nothing don't count.
  poll_and_apply_change(105, fission::ui::DatabaseChange::Unchanged);
  poll_and_apply_change(110, fission::ui::DatabaseChange::Changed);
  BOOST_TEST(op.save_database.empty());

  poll_and_apply_change(115, fission::ui::DatabaseChange::Changed);
  provider.fire_timer();
  BOOST_REQUIRE(op.save_database.size() == 1u);
  BOOST_TEST(op.save_database[0].header.last_change_id == 115u);
}

BOOST_FIXTURE_TEST_CASE(change_threshold_waits_for_min_interval, SessionFixture) {
  session.SetMinSaveInterval(std::chrono::hours(1));
  session.SetMaxSaveInterval(std::chrono::hours(2));
  session.SetSaveChangeThreshold(1);
  start(make_test_database(kDirs, kFiles, true));
  fission_daemon::ChangesSinceResponse baseline;
  baseline.footer.last_change_id = 100;
  complete(op.get_changes_since, baseline);

  poll_and_apply_change(105, fission::ui::DatabaseChange::Changed);
  provider.fire_timer();
  BOOST_TEST(op.save_database.empty());
}

BOOST_FIXTURE_TEST_CASE(changes_wait_for_save, SessionFixture) {
  session.SetMinSaveInterval(std::chrono::milliseconds(0));
  session.SetMaxSaveInterval(std::chrono::milliseconds(0));
  start(make_test_database(kDirs, kFiles, true));
  fission_daemon::ChangesSinceResponse baseline;
  baseline.footer.last_change_id = 100;
  complete(op.get_changes_since, baseline);
  poll_and_apply_change(105, fission::ui::DatabaseChange::Changed);

  provider.fire_timer();
  BOOST_REQUIRE(op.save_database.size() == 1u);
  fission_daemon::ChangesSinceResponse update;
  update.footer.last_change_id = 110;
  fission_daemon::ChangeRecord change;
  change.path = "/another_file.txt";
  update.changes.push_back(change);
  complete(op.get_changes_since, update);

  // Applying them now would make the database newer than the saved id.
  BOOST_TEST(op.apply_changes.empty());
  complete(op.save_database);
  BOOST_TEST(op.apply_changes.size() == 1u);
}

BOOST_FIXTURE_TEST_CASE(failed_save_is_retried, SessionFixture) {
  session.SetMinSaveInterval(std::chrono::milliseconds(0));
  session.SetMaxSaveInterval(std::chrono::milliseconds(0));
  start(make_test_database(kDirs, kFiles, true));
  fission_daemon::ChangesSinceResponse baseline;
  baseline.footer.last_change_id = 100;
  complete(op.get_changes_since, baseline);
  poll_and_apply_change(105, fission::ui::DatabaseChange::Changed);

  provider.fire_timer();
  fail(op.save_database);
  BOOST_TEST(log.logged("Failed to save database"));

  fission_daemon::ChangesSinceResponse nothing;
  nothing.footer.last_change_id = 110;
  complete(op.get_changes_since, nothing);
  provider.fire_timer();
  BOOST_REQUIRE(op.save_database.size() == 1u);
  // Nothing was applied in between, so the database is up to date.
  BOOST_TEST(op.save_database[0].header.last_change_id == 110u);
}

BOOST_FIXTURE_TEST_CASE(save_changes_does_nothing_without_changes, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SaveChanges();
  BOOST_TEST(op.save_database.empty());
}

BOOST_FIXTURE_TEST_CASE(status_cleared_when_operations_complete, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  BOOST_TEST(provider.statuses.back().empty());

  session.SetSearchTerm("f001");
  BOOST_TEST(provider.statuses.back() == "Searching...");
  BOOST_REQUIRE(op.refine_view.size() == 1u);
  build(op.refine_view);
  BOOST_TEST(provider.statuses.back().empty());
  BOOST_TEST(session.GetLastSearchDuration().has_value());
}

BOOST_FIXTURE_TEST_CASE(background_updates_do_not_change_status, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true, true));
  BOOST_TEST(provider.statuses.back().empty());

  size_t const statuses_before = provider.statuses.size();

  fission_daemon::ChangesSinceResponse baseline;
  baseline.footer.last_change_id = 100;
  complete(op.get_changes_since, baseline);

  provider.fire_timer();
  fission_daemon::ChangesSinceResponse update;
  update.footer.last_change_id = 105;
  fission_daemon::ChangeRecord change;
  change.change_type = fission_daemon::ChangeRecord::RecordChangeType::Create;
  change.path = "/new_file.txt";
  update.changes.push_back(change);
  complete(op.get_changes_since, update);

  BOOST_REQUIRE(op.apply_changes.size() == 1u);
  complete(op.apply_changes, fission::ui::DatabaseChange::Changed);

  BOOST_TEST(provider.statuses.size() == statuses_before);
}

BOOST_FIXTURE_TEST_CASE(search_during_scan_waits_for_database, SessionFixture) {
  discover();
  fail(op.load_database);
  complete(op.save_database);

  BOOST_REQUIRE(op.add_paths.size() == 1u);
  BOOST_TEST(provider.statuses.back() == "Scanning volumes...");

  // The scan replaces the database, so there's nothing to search yet.
  session.SetSearchTerm("foo");
  BOOST_TEST(op.make_view.empty());
  BOOST_TEST(provider.statuses.back() == "Scanning volumes...");

  complete(op.add_paths, file_header(50));
  BOOST_REQUIRE(op.make_view.size() == 1u);
  BOOST_TEST(op.make_view[0].filter->terms() == std::vector<std::string>{"foo"});
  BOOST_TEST(provider.statuses.back() == "Searching...");

  build(op.make_view);
  BOOST_TEST(provider.statuses.back().empty());
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(index_settings)

namespace {
// Does what the real operator does for a UpdateIndex request.
void apply_update_index(FakeDatabaseOperator::UpdateIndex const& request) {
  auto db = request.database->writer();
  request.settings.remove_unwanted_columns(*db);
  for(fsdb::RecordAttribute const a : fission::ui::kFastSortAttributes) {
    bool const active = db->ordinal(a).active();
    if(request.settings.fast_sorts(a) && !active) {
      db->generate_ordinal(a);
    }
    else if(!request.settings.fast_sorts(a) && active) {
      db->untrack_ordinal(a);
    }
  }
}
} // namespace

BOOST_FIXTURE_TEST_CASE(changing_fast_sorts_updates_ordinals_in_place, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  auto settings = session.GetIndexSettings();
  settings.fast_name_sort = true;
  settings.fast_modified_sort = true;
  session.SetIndexSettings(settings);

  BOOST_REQUIRE(op.update_index.size() == 1u);
  BOOST_TEST(op.update_index[0].settings == settings);
  BOOST_TEST(op.add_paths.empty());
  BOOST_TEST(op.save_database.empty());
  apply_update_index(op.update_index[0]);
  complete(op.update_index);

  BOOST_TEST(db().reader()->ordinal(fsdb::RecordAttribute::Name).active());
  BOOST_TEST(db().reader()->ordinal(fsdb::RecordAttribute::ModifiedDate).active());
  BOOST_TEST(op.update_index.empty());
  BOOST_TEST(op.add_paths.empty());

  // Turning one off again removes it.
  settings.fast_name_sort = false;
  session.SetIndexSettings(settings);
  BOOST_REQUIRE(op.update_index.size() == 1u);
  apply_update_index(op.update_index[0]);
  complete(op.update_index);
  BOOST_TEST(!db().reader()->ordinal(fsdb::RecordAttribute::Name).active());
  BOOST_TEST(op.update_index.empty());
}

BOOST_FIXTURE_TEST_CASE(changed_fast_sorts_are_saved, SessionFixture) {
  session.SetMinSaveInterval(std::chrono::milliseconds(0));
  session.SetMaxSaveInterval(std::chrono::milliseconds(0));
  start(make_test_database(kDirs, kFiles, true), file_header(100));
  fission_daemon::ChangesSinceResponse nothing;
  nothing.footer.last_change_id = 100;
  complete(op.get_changes_since, nothing);

  auto settings = session.GetIndexSettings();
  settings.fast_size_sort = true;
  session.SetIndexSettings(settings);
  BOOST_REQUIRE(op.update_index.size() == 1u);
  apply_update_index(op.update_index[0]);
  complete(op.update_index);
  BOOST_TEST(op.save_database.empty());

  // The next poll saves them.
  provider.fire_timer();
  BOOST_TEST(op.save_database.size() == 1u);
}

BOOST_FIXTURE_TEST_CASE(failed_fast_sorts_are_not_retried, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  auto settings = session.GetIndexSettings();
  settings.fast_name_sort = true;
  session.SetIndexSettings(settings);
  fail(op.update_index);
  BOOST_TEST(log.logged("Failed to update index"));

  // Other work carries on.
  session.SetSearchTerm("f001");
  BOOST_TEST(op.update_index.empty());
  BOOST_TEST(op.make_view.size() + op.refine_view.size() == 1u);
}

BOOST_FIXTURE_TEST_CASE(adding_columns_rescans, SessionFixture) {
  start(make_test_database(kDirs, kFiles, false));
  fission::ui::IndexSettings settings;
  settings.file_size = false;
  settings.modified_date = true;
  session.SetIndexSettings(settings);

  BOOST_TEST(log.logged("Rescanning"));
  BOOST_TEST(op.update_index.empty());
  BOOST_REQUIRE(op.save_database.size() == 1u);
  {
    auto const created = db().reader();
    BOOST_TEST(created->record_count() == 0u);
    BOOST_TEST(!created->file_columns().has_size());
    BOOST_TEST(created->file_columns().has_modified());
    BOOST_TEST(created->directory_columns().has_modified());
  }
  complete(op.save_database);
  BOOST_TEST(op.add_paths.size() == 1u);
  BOOST_TEST(!provider.has_timer());
}

BOOST_FIXTURE_TEST_CASE(removing_columns_updates_in_place, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SortBy(fsdb::RecordAttribute::ModifiedDate);
  BOOST_REQUIRE(op.make_view.size() == 1u);
  build(op.make_view);
  BOOST_REQUIRE(session.GetSortColumn() == fsdb::RecordAttribute::ModifiedDate);
  std::size_t const records = db().reader()->record_count();

  auto settings = session.GetIndexSettings();
  settings.modified_date = false;
  settings.directory_size = false;
  session.SetIndexSettings(settings);

  BOOST_TEST(!log.logged("Rescanning"));
  BOOST_TEST(op.save_database.empty());
  BOOST_TEST(op.add_paths.empty());
  BOOST_REQUIRE(op.update_index.size() == 1u);
  BOOST_TEST(provider.statuses.back() == "Updating index...");
  int const updates = provider.view_updates;
  apply_update_index(op.update_index[0]);
  complete(op.update_index);

  {
    auto const reader = db().reader();
    BOOST_TEST(reader->record_count() == records);
    BOOST_TEST(!reader->file_columns().has_modified());
    BOOST_TEST(!reader->directory_columns().has_modified());
    BOOST_TEST(!reader->directory_columns().has_size());
    BOOST_TEST(reader->file_columns().has_size());
    BOOST_TEST(reader->file_columns().has_created());
  }
  // The view was sorted by a column that's gone, so it's sorted by path.
  BOOST_TEST(provider.view_updates > updates);
  BOOST_TEST(session.GetSortColumn() == fsdb::RecordAttribute::Path);
  BOOST_TEST(session.IsSortAscending());
  BOOST_REQUIRE(op.make_view.size() == 1u);
  BOOST_TEST(op.make_view[0].sort == fsdb::RecordAttribute::Path);
  build(op.make_view);
  BOOST_TEST(view_size() == records);
}

BOOST_FIXTURE_TEST_CASE(removing_columns_keeps_a_sort_that_is_still_stored, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SortBy(fsdb::RecordAttribute::Size);
  build(op.make_view);

  auto settings = session.GetIndexSettings();
  settings.accessed_date = false;
  session.SetIndexSettings(settings);
  apply_update_index(op.update_index[0]);
  complete(op.update_index);

  BOOST_TEST(session.GetSortColumn() == fsdb::RecordAttribute::Size);
  // The view didn't depend on the column, so nothing is rebuilt.
  BOOST_TEST(op.make_view.empty());
  BOOST_TEST(view_size() == db().reader()->record_count());
}

BOOST_FIXTURE_TEST_CASE(removing_directory_sizes_rebuilds_a_size_sorted_view, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.SortBy(fsdb::RecordAttribute::Size);
  build(op.make_view);

  auto settings = session.GetIndexSettings();
  settings.directory_size = false;
  settings.fast_size_sort = true;
  session.SetIndexSettings(settings);
  apply_update_index(op.update_index[0]);
  complete(op.update_index);

  BOOST_TEST(db().reader()->ordinal(fsdb::RecordAttribute::Size).active());
  // Still sorted by size, but in the new order, so the view is made again.
  BOOST_TEST(session.GetSortColumn() == fsdb::RecordAttribute::Size);
  BOOST_REQUIRE(op.make_view.size() == 1u);
  BOOST_TEST(op.make_view[0].sort == fsdb::RecordAttribute::Size);
  build(op.make_view);
  BOOST_TEST(view_size() == db().reader()->record_count());
}

BOOST_FIXTURE_TEST_CASE(removing_and_adding_columns_rescans, SessionFixture) {
  start(make_test_database(kDirs, kFiles, false));
  fission::ui::IndexSettings settings;
  settings.file_size = false;
  settings.created_date = true;
  session.SetIndexSettings(settings);
  BOOST_TEST(log.logged("Rescanning"));
  BOOST_TEST(op.update_index.empty());
}

BOOST_FIXTURE_TEST_CASE(loading_database_with_extra_columns_removes_them, SessionFixture) {
  // The defaults store file sizes only.
  session.SetIndexSettings(fission::ui::IndexSettings());
  discover();
  {
    auto writer = op.load_database.front().database->writer();
    *writer = make_test_database(kDirs, kFiles, true);
  }
  complete(op.load_database, file_header(0));

  BOOST_TEST(!log.logged("Rescanning"));
  BOOST_TEST(op.save_database.empty());
  BOOST_REQUIRE(op.update_index.size() == 1u);
  apply_update_index(op.update_index[0]);
  complete(op.update_index);
  {
    auto const reader = db().reader();
    BOOST_TEST(reader->file_columns().has_size());
    BOOST_TEST(!reader->directory_columns().has_size());
    BOOST_TEST(!reader->file_columns().has_modified());
  }
  BOOST_TEST(op.make_view.size() == 1u);
}

BOOST_FIXTURE_TEST_CASE(loading_database_without_wanted_columns_rescans, SessionFixture) {
  fission::ui::IndexSettings settings;
  settings.accessed_date = true;
  session.SetIndexSettings(settings);
  discover();
  {
    auto writer = op.load_database.front().database->writer();
    *writer = make_test_database(kDirs, kFiles, false);
  }
  complete(op.load_database, file_header(0));

  BOOST_TEST(log.logged("Rescanning"));
  BOOST_REQUIRE(op.save_database.size() == 1u);
  BOOST_TEST(db().reader()->file_columns().has_accessed());
  BOOST_TEST(op.make_view.empty());
}

BOOST_FIXTURE_TEST_CASE(loading_database_with_other_fast_sorts_updates_them, SessionFixture) {
  auto const loaded = make_test_database(kDirs, kFiles, true);
  auto settings = settings_of(loaded);
  settings.fast_created_sort = true;
  session.SetIndexSettings(settings);
  discover();
  {
    auto writer = op.load_database.front().database->writer();
    *writer = make_test_database(kDirs, kFiles, true);
  }
  complete(op.load_database, file_header(0));

  BOOST_TEST(op.save_database.empty());
  BOOST_TEST(op.add_paths.empty());
  BOOST_REQUIRE(op.update_index.size() == 1u);
  BOOST_TEST(op.update_index[0].settings.fast_created_sort);
  apply_update_index(op.update_index[0]);
  complete(op.update_index);
  // The first view is built once the index is right.
  BOOST_TEST(op.make_view.size() == 1u);
}

BOOST_FIXTURE_TEST_CASE(settings_are_normalised, SessionFixture) {
  fission::ui::IndexSettings settings;
  settings.file_size = false;
  settings.fast_modified_sort = true;
  settings.directory_size = true;
  session.SetIndexSettings(settings);
  auto const& got = session.GetIndexSettings();
  BOOST_TEST(got.modified_date);
  BOOST_TEST(got.file_size);
  BOOST_TEST(got.directory_size);
}

BOOST_FIXTURE_TEST_CASE(preferred_mount_points_select_discovered_volumes, SessionFixture) {
  session.SetPreferredMountPoints({"/Volumes/Removable", "/Volumes/Gone"});
  discover();
  BOOST_REQUIRE(session.GetSelectedVolumes().size() == 1u);
  BOOST_TEST(session.GetSelectedVolumes()[0].name().string() == "Removable");
  BOOST_TEST(
      session.GetSelectedMountPoints() ==
      std::vector<std::string>{"/Volumes/Removable"});
}

BOOST_FIXTURE_TEST_CASE(empty_preferred_mount_points_select_nothing, SessionFixture) {
  session.SetPreferredMountPoints({});
  discover();
  BOOST_TEST(session.GetSelectedVolumes().empty());
}

BOOST_FIXTURE_TEST_CASE(rescan_rebuilds_database, SessionFixture) {
  start(make_test_database(kDirs, kFiles, true));
  session.Rescan();

  BOOST_TEST(log.logged("Rescanning"));
  BOOST_REQUIRE(op.save_database.size() == 1u);
  complete(op.save_database);
  BOOST_REQUIRE(op.add_paths.size() == 1u);
}

BOOST_FIXTURE_TEST_CASE(rescan_ignored_while_scan_in_progress, SessionFixture) {
  discover();
  // Still loading; a manual rescan should not kick off a second concurrent scan.
  session.Rescan();
  BOOST_TEST(op.save_database.empty());
  BOOST_TEST(op.add_paths.empty());
}

BOOST_AUTO_TEST_SUITE_END()
