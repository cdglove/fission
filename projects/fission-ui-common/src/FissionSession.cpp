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
#include "fission/ui/FissionSession.hpp"

#include <algorithm>
#include <boost/algorithm/string.hpp>
#include <chrono>
#include <exception>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <iterator>
#include <optional>

#include <boost/filesystem/path.hpp>

#include "absl/log/log.h"
#include "fission/ui/DatabaseOperator.hpp"
#include "fission/ui/MemoryCategory.hpp"
#include "fission/ui/Utility.hpp"
#include "fission_daemon/Protocol.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/SynchronisedDatabase.hpp"
#include "fsdb/View.hpp"

namespace {

bool database_caches_attribute(fsdb::RecordAttribute attribute, fsdb::Database const& db) {
  // Attributes without a column, such as names, are always stored.
  fsdb::Columns const column = fsdb::Columns::of(attribute);
  return (db.file_columns() | db.directory_columns()).contains(column);
}

// Whether two lists hold the same paths, in any order.
bool same_paths(std::vector<std::string> a, std::vector<std::string> b) {
  std::ranges::sort(a);
  std::ranges::sort(b);
  return a == b;
}

// Whether path is below root, and isn't root itself.
bool is_strictly_below(
    boost::filesystem::path const& path,
    boost::filesystem::path const& root) {
  auto const [path_end, root_end] = std::ranges::mismatch(path, root);
  if(root_end != root.end() || path_end == path.end()) {
    return false;
  }
  // A trailing separator on root leaves an empty element, or "." in older
  // versions of Boost.Filesystem, that path has nothing for.
  return std::any_of(path_end, path.end(), [](boost::filesystem::path const& element) {
    return !element.empty() && element != ".";
  });
}

// The kinds of record the options search.
fsdb::RecordKinds record_kinds(DatabaseOperator::FilterOptions const& options) {
  fsdb::RecordKinds kinds = fsdb::RecordKinds::None;
  daily::set(kinds, fsdb::RecordKinds::Files, options.files);
  daily::set(kinds, fsdb::RecordKinds::Directories, options.directories);
  return kinds;
}

// The view filter for a search, which keeps every record if the term is
// empty, as the filter options alone don't filter. Throws
// std::invalid_argument for a regular expression that isn't valid.
std::optional<fsdb::ViewFilter> view_filter(
    std::string const& term,
    DatabaseOperator::FilterOptions const& options) {
  std::optional<fsdb::ViewFilter> filter;
  if(options.regex) {
    // The whole term is the expression, spaces inside it included.
    std::string pattern = boost::trim_copy(term);
    if(pattern.empty()) {
      return std::nullopt;
    }
    filter = fsdb::ViewFilter::regex(std::move(pattern));
  }
  else {
    std::vector<std::string> terms;
    boost::split(terms, term, boost::algorithm::is_space(), boost::token_compress_on);
    std::erase_if(terms, [](std::string const& t) { return t.empty(); });
    if(terms.empty()) {
      return std::nullopt;
    }
    if(terms.size() > fsdb::ViewFilter::kMaxTerms) {
      LOG(WARNING) << "Searching for the first " << fsdb::ViewFilter::kMaxTerms
                   << " of " << terms.size() << " terms.";
      terms.resize(fsdb::ViewFilter::kMaxTerms);
    }
    filter = fsdb::ViewFilter::terms(std::move(terms));
  }
  filter->match_paths(options.paths)
      .case_sensitive(options.case_sensitive)
      .kinds(record_kinds(options));
  return filter;
}

// The database's memory reservations are charged to the category current
// when it's constructed.
fsdb::Database make_database() {
  fission::ui::MemoryCategoryScope scope(fission::ui::MemoryCategory::Fsdb);
  return {};
}

std::string failure_message(char const* what_failed, std::exception const& e) {
  std::string msg = what_failed;
  msg += ":\n    \"";
  msg += e.what();
  msg += "\"\n";
  return msg;
}

} // namespace

FissionSession::FissionSession(
    FissionSessionProvider* provider,
    DatabaseOperator* db_operator,
    std::string database_file)
    : provider_(provider)
    , db_operator_(db_operator)
    , executor_(provider)
    , database_file_(std::move(database_file))
    , db_(make_database()) {
}

// A throw while shutting down ends the program.
// NOLINTNEXTLINE(bugprone-exception-escape)
FissionSession::~FissionSession() {
  Shutdown();
  // Destroying the view changes the database, and work may still be running
  // on it.
  auto writer = db_.writer();
  view_.reset(writer);
  base_view_.reset(writer);
}

void FissionSession::Start() {
  DiscoverVolumes();
}

void FissionSession::Shutdown() {
  is_monitoring_ = false;
  if(provider_) {
    provider_->CancelTimer();
  }
  provider_ = nullptr;
  executor_.set_owner(nullptr);
}

void FissionSession::SaveChanges() {
  if(!has_unsaved_changes_ || !db_operator_) {
    return;
  }
  // If changes are being applied, the database may be saved with some that
  // are newer than the header says. They're read again on the next load, and
  // applying a change twice is harmless.
  try {
    db_operator_->async_save_database(db_, database_file_, CurrentFileHeader()).get();
    has_unsaved_changes_ = false;
    unsaved_change_count_ = 0;
  }
  catch(std::exception const& e) {
    LOG(ERROR) << "Failed to save database: " << e.what();
  }
}

void FissionSession::SetSearchTerm(std::string term) {
  search_term_ = std::move(term);
  RunNext();
}

std::string const& FissionSession::GetSearchTerm() const {
  return search_term_;
}

void FissionSession::SetFilterOptions(DatabaseOperator::FilterOptions const& options) {
  filter_options_ = options;
  filter_options_.term.clear();
  RunNext();
}

DatabaseOperator::FilterOptions const& FissionSession::GetFilterOptions() const {
  return filter_options_;
}

void FissionSession::SortBy(fsdb::RecordAttribute column) {
  if(column == wanted_order_.column) {
    wanted_order_.ascending = !wanted_order_.ascending;
    // The direction is only how the view is read, so a view of the column
    // shows it straight away.
    if(HasWantedView()) {
      sort_order_ = wanted_order_;
      NotifyViewUpdated();
      return;
    }
  }
  else {
    {
      auto const reader = db_.reader();
      if(!database_caches_attribute(column, *reader)) {
        LOG(WARNING) << "Sorting failed because the database doesn't cache the "
                     << enum_to_string(column) << " column.";
        return;
      }
    }
    wanted_order_ = {.column = column, .ascending = true};
  }
  RunNext();
}

fsdb::RecordAttribute FissionSession::GetSortColumn() const {
  return sort_order_.column;
}

bool FissionSession::IsSortAscending() const {
  return sort_order_.ascending;
}

std::vector<VolumeInformation> const& FissionSession::GetSystemVolumes() const {
  return system_volumes_;
}

std::vector<VolumeInformation> const& FissionSession::GetSelectedVolumes() const {
  return selected_volumes_;
}

std::vector<std::string> FissionSession::GetSelectedMountPoints() const {
  return SelectedMountPoints();
}

void FissionSession::SetPreferredMountPoints(std::vector<std::string> mount_points) {
  preferred_mount_points_ = std::move(mount_points);
}

void FissionSession::SetIndexSettings(fission::ui::IndexSettings const& settings) {
  auto const normalised = settings.normalised();
  if(normalised == index_settings_) {
    return;
  }
  index_settings_ = normalised;
  failed_index_.reset();
  RunNext();
}

fission::ui::IndexSettings const& FissionSession::GetIndexSettings() const {
  return index_settings_;
}

void FissionSession::Rescan() {
  if(!database_ready_ && !selected_volumes_.empty()) {
    return;
  }
  LOG(INFO) << "Rescanning filesystem.";
  is_monitoring_ = false;
  if(provider_) {
    provider_->CancelTimer();
  }
  failed_index_.reset();
  pending_rescan_ = true;
  RunNext();
}

void FissionSession::SetSelectedVolumes(std::vector<VolumeInformation> volumes) {
  if(volumes != selected_volumes_) {
    selected_volumes_ = std::move(volumes);
    is_monitoring_ = false;
    if(provider_) {
      provider_->CancelTimer();
    }
    LoadDatabase();
  }
}

void FissionSession::SetPollInterval(std::chrono::milliseconds interval) {
  poll_interval_ = interval;
}

std::chrono::milliseconds FissionSession::GetPollInterval() const {
  return poll_interval_;
}

void FissionSession::SetMinSaveInterval(std::chrono::milliseconds interval) {
  min_save_interval_ = interval;
}

std::chrono::milliseconds FissionSession::GetMinSaveInterval() const {
  return min_save_interval_;
}

void FissionSession::SetMaxSaveInterval(std::chrono::milliseconds interval) {
  max_save_interval_ = interval;
}

std::chrono::milliseconds FissionSession::GetMaxSaveInterval() const {
  return max_save_interval_;
}

void FissionSession::SetSaveChangeThreshold(std::uint64_t changes) {
  save_change_threshold_ = changes;
}

std::uint64_t FissionSession::GetSaveChangeThreshold() const {
  return save_change_threshold_;
}

fsdb::SynchronisedDatabase const& FissionSession::GetDatabase() const {
  return db_;
}

fsdb::SynchronisedView const& FissionSession::GetView() const {
  return view_;
}

std::optional<std::chrono::microseconds> FissionSession::GetLastSearchDuration() const {
  return last_search_duration_;
}

// Applying changes, building views and replacing the database all wait for
// each other, so only one runs at a time, and the rest wait here. Requests of
// the same kind are coalesced, since only the latest matters.
void FissionSession::RunNext() {
  while(!busy_) {
    if(pending_rescan_ && !saving_) {
      // Waits for running operations because they refer to the database
      // being replaced.
      pending_rescan_ = false;
      pending_changes_.clear();
      CreateDatabase();
    }
    else if(!pending_changes_.empty() && !saving_) {
      BeginApply();
    }
    else if(database_ready_ && !saving_ && !HasWantedIndex()) {
      BeginIndexChange();
    }
    else if(database_ready_ && !HasWantedView()) {
      BeginViewBuild();
    }
    else {
      // A search that couldn't be made says why until it changes.
      bool const invalid = failed_spec_ && *failed_spec_ == WantedView();
      SetViewOperation(invalid ? failed_spec_->invalid_search : std::string());
      return;
    }
  }
}

bool FissionSession::HasWantedIndex() const {
  if(failed_index_ && *failed_index_ == index_settings_) {
    return true;
  }
  auto const db = db_.reader();
  return index_settings_.columns_match(*db) &&
         index_settings_.fast_sorts_match(*db);
}

void FissionSession::BeginIndexChange() {
  bool columns_within = false;
  {
    auto const db = db_.reader();
    columns_within = index_settings_.columns_within(*db);
  }
  if(!columns_within) {
    // The values of a new column have to be read from the filesystem, which
    // the scan does for every record at once.
    LOG(INFO) << "The database doesn't store the columns the index settings "
                 "ask for. Rescanning filesystem.";
    is_monitoring_ = false;
    if(provider_) {
      provider_->CancelTimer();
    }
    pending_changes_.clear();
    CreateDatabase();
    return;
  }

  // Columns that are no longer wanted, and ordinals, are removed or added in
  // place.
  busy_ = true;
  SetDbOperation("Updating index...");
  auto const settings = index_settings_;
  db_operator_->async_update_index(db_, settings)
      .then(executor_, [this, settings](Future<void> r) {
        try {
          r.get();
          // The columns and ordinals are saved with the database.
          has_unsaved_changes_ = true;
        }
        catch(std::exception const& e) {
          LOG(ERROR) << "Failed to update index: " << e.what();
          failed_index_ = settings;
        }
        // Removing a column empties views sorted by it, and they can't be
        // sorted by it again.
        SortOrder const path_order;
        if(!index_settings_.stores(wanted_order_.column)) {
          wanted_order_ = path_order;
        }
        if(!index_settings_.stores(sort_order_.column)) {
          sort_order_ = path_order;
        }
        failed_spec_.reset();
        busy_ = false;
        SetDbOperation("");
        NotifyViewUpdated();
        RunNext();
      });
}

FissionSession::ViewSpec FissionSession::WantedView() const {
  ViewSpec spec;
  spec.sort = wanted_order_.column;
  try {
    spec.filter = view_filter(search_term_, filter_options_);
  }
  catch(std::invalid_argument const& e) {
    // Shown until the search changes, without building anything.
    spec.invalid_search = e.what();
    return spec;
  }
  spec.keeps_nothing = spec.filter && daily::empty(spec.filter->kinds());
  if(spec.keeps_nothing) {
    spec.filter.reset();
  }
  return spec;
}

bool FissionSession::HasWantedView() const {
  ViewSpec const wanted = WantedView();
  if(failed_spec_ && *failed_spec_ == wanted) {
    return true;
  }
  if(view_spec_ != wanted) {
    return false;
  }
  if(view_spec_.keeps_nothing) {
    return true;
  }
  // Replacing the database empties the view.
  auto reader = db_.reader();
  return view_.get(reader).valid();
}

bool FissionSession::HasBaseFor(fsdb::RecordAttribute sort) const {
  if(base_sort_ != sort) {
    return false;
  }
  // Replacing the database empties it.
  auto reader = db_.reader();
  return base_view_.get(reader).valid();
}

fsdb::SynchronisedView const* FissionSession::RefineSource(ViewSpec const& spec) const {
  if(!spec.filter || view_spec_.keeps_nothing || view_spec_.sort != spec.sort) {
    return nullptr;
  }
  if(!view_spec_.filter || spec.filter->narrows(*view_spec_.filter)) {
    auto reader = db_.reader();
    if(view_.get(reader).valid()) {
      return &view_;
    }
  }
  return HasBaseFor(spec.sort) ? &base_view_ : nullptr;
}

void FissionSession::BeginViewBuild() {
  ViewSpec spec = WantedView();
  if(!spec.invalid_search.empty()) {
    // An expression being typed is often invalid until it's finished, so
    // this is shown in the status rather than as an error, and the view
    // stays as it was.
    failed_spec_ = std::move(spec);
    return;
  }
  if(spec.keeps_nothing) {
    InstallView(std::move(spec), fsdb::View());
    return;
  }
  // Clearing a search shows every record again, which the base is.
  if(!spec.filter && HasBaseFor(spec.sort)) {
    base_sort_.reset();
    InstallView(std::move(spec), base_view_.exchange(fsdb::View()));
    return;
  }

  busy_ = true;
  SetViewOperation(spec.filter ? "Searching..." : "Sorting...");
  search_start_time_ = std::chrono::steady_clock::now();
  fsdb::SynchronisedView const* from = RefineSource(spec);
  Future<fsdb::View> built =
      from ? db_operator_->async_refine_view(db_, *from, *spec.filter)
           : db_operator_->async_make_view(db_, spec.sort, spec.filter);
  built.then(executor_, [this, spec, from](Future<fsdb::View> r) {
    last_search_duration_ = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - search_start_time_);
    try {
      InstallView(spec, r.get());
    }
    catch(std::exception const& e) {
      // Replacing the database empties the views, and refining one then
      // fails. Another is built for the new database, see DatabaseReplaced.
      bool replaced = !database_ready_;
      if(from && !replaced) {
        auto reader = db_.reader();
        replaced = !from->get(reader).valid();
      }
      if(!replaced) {
        // Not tried again until something asks for a different view. The
        // view shown, and what it was built for, stay as they were.
        failed_spec_ = spec;
        if(provider_) {
          provider_->ShowError(failure_message("Failed to search", e));
        }
      }
    }
    busy_ = false;
    RunNext();
  });
}

void FissionSession::InstallView(ViewSpec spec, fsdb::View view) {
  // No build is running, so nothing else reads the views.
  ViewSpec const old_spec = std::exchange(view_spec_, std::move(spec));
  fsdb::View old = view_.exchange(std::move(view));
  failed_spec_.reset();
  sort_order_ = wanted_order_.column == view_spec_.sort
                    ? wanted_order_
                    : SortOrder{.column = view_spec_.sort, .ascending = true};
  {
    // The UI reads the whole view, so what changed since it was made doesn't
    // matter.
    auto reader = db_.reader();
    view_.take_changes(reader);
  }
  // Every record, replaced by a search in the same order, is kept so that
  // later searches filter it rather than sort again.
  bool const old_is_every_record = !old_spec.filter && !old_spec.keeps_nothing;
  if(old_is_every_record && view_spec_.filter && old_spec.sort == view_spec_.sort) {
    ReleaseBase();
    base_view_.exchange(std::move(old));
    base_sort_ = old_spec.sort;
  }
  else if(!old_spec.keeps_nothing) {
    db_operator_->async_release_view(db_, std::move(old));
  }
  // It's only of use in the order shown.
  if(base_sort_ && *base_sort_ != view_spec_.sort) {
    ReleaseBase();
  }
  NotifyViewUpdated();
}

void FissionSession::ReleaseBase() {
  if(base_sort_) {
    base_sort_.reset();
    db_operator_->async_release_view(db_, base_view_.exchange(fsdb::View()));
  }
}

void FissionSession::DatabaseReplaced() {
  // The views were emptied when the database was replaced, so a new one is
  // built, and until then the UI shows nothing. A build may still be refining
  // from the base, so it's released by the next InstallView.
  database_ready_ = true;
  failed_spec_.reset();
  NotifyViewUpdated();
  RunNext();
}

void FissionSession::TakeViewChanges() {
  fsdb::ViewChanges changes;
  {
    auto reader = db_.reader();
    changes = view_.take_changes(reader);
  }
  if(!changes.empty() && provider_) {
    provider_->ViewChanged(changes);
  }
}

void FissionSession::BeginApply() {
  auto changes = std::exchange(pending_changes_, {});
  // Every change received so far is in this batch.
  auto applied_change_id = last_change_id_;
  std::uint64_t const change_count = changes.size();
  busy_ = true;
  applying_ = true;

  db_operator_->async_apply_changes(db_, std::move(changes))
      .then(
          executor_,
          [this, applied_change_id, change_count](
              Future<fission::ui::DatabaseChange> r) {
            // Part of the batch may have been applied.
            auto result = fission::ui::DatabaseChange::Changed;
            try {
              result = r.get();
            }
            catch(std::exception const& e) {
              LOG(ERROR) << "Failed to apply filesystem changes: " << e.what();
            }

            applying_ = false;
            applied_change_id_ = applied_change_id;
            if(result == fission::ui::DatabaseChange::Changed) {
              has_unsaved_changes_ = true;
              unsaved_change_count_ += change_count;
            }

            // The database kept the view up to date. Most batches don't touch
            // it, and then there's nothing to tell the UI.
            TakeViewChanges();

            busy_ = false;
            SchedulePoll();
            RunNext();
          });
}

void FissionSession::DiscoverVolumes() {
  db_operator_->async_discover_volumes().then(
      executor_,
      [this](Future<std::vector<VolumeInformation>> r) {
        try {
          system_volumes_ = r.get();
          if(preferred_mount_points_) {
            selected_volumes_.clear();
            std::ranges::copy_if(
                system_volumes_,
                std::back_inserter(selected_volumes_),
                [this](VolumeInformation const& v) {
                  return std::ranges::find(
                             *preferred_mount_points_,
                             v.mount_point().string()) !=
                         preferred_mount_points_->end();
                });
            preferred_mount_points_.reset();
          }
          else if(selected_volumes_.empty()) {
            std::ranges::copy_if(
                system_volumes_,
                std::back_inserter(selected_volumes_),
                [](VolumeInformation const& v) {
                  return v.kind() == VolumeKind::Internal;
                });
          }
        }
        catch(std::exception const& /*e*/) {
          if(provider_) {
            provider_->FatalError("FATAL: Failed to discover volumes.");
          }
          return;
        }

        LoadDatabase();
      });

  SetDbOperation("Discovering volumes...");
}

void FissionSession::LoadDatabase() {
  // Loading replaces the database, which leaves the view empty.
  database_ready_ = false;
  db_operator_->async_load_existing_database(db_, database_file_)
      .then(executor_, [this](Future<fission_daemon::DatabaseFileHeader> r) {
        try {
          auto const header = r.get();
          if(!same_paths(header.mount_points, SelectedMountPoints()) ||
             !same_paths(header.excluded_paths, ExcludedPaths())) {
            LOG(INFO) << "Existing database is for different volumes. "
                         "Rescanning filesystem.";
            CreateDatabase();
            return;
          }

          last_change_id_ = header.last_change_id;
          applied_change_id_ = header.last_change_id;
          more_changes_ = false;
          history_ids_ = header.history_ids;
          has_unsaved_changes_ = false;
          unsaved_change_count_ = 0;
          last_save_time_ = std::chrono::steady_clock::now();
          DatabaseReplaced();
          StartMonitoring();
          SetDbOperation("");
        }
        catch(std::exception const& e) {
          LOG(INFO) << "Couldn't load existing database (" << e.what()
                    << "). Rescanning filesystem.";
          CreateDatabase();
        }
      });

  SetDbOperation("Loading " + database_file_);
}

void FissionSession::CreateDatabase() {
  last_change_id_ = 0;
  more_changes_ = false;
  applied_change_id_ = 0;
  history_ids_.clear();
  has_unsaved_changes_ = false;
  unsaved_change_count_ = 0;

  if(selected_volumes_.empty()) {
    {
      auto db = db_.writer();
      fission::ui::MemoryCategoryScope scope(fission::ui::MemoryCategory::Fsdb);
      *db = fsdb::Database(index_settings_.creation_info());
    }
    DatabaseReplaced();
    SetDbOperation("");
    return;
  }

  LOG(INFO) << "Creating database";
  {
    auto writer = db_.writer();
    fission::ui::MemoryCategoryScope scope(fission::ui::MemoryCategory::Fsdb);
    *writer = fsdb::Database(index_settings_.creation_info());
  }
  // The scan replaces the database again, so there's nothing to show until
  // it finishes.
  database_ready_ = false;
  NotifyViewUpdated();

  SetDbOperation("Initializing database...");
  // Save the empty database so the daemon has an existing file to append to.
  db_operator_->async_save_database(db_, database_file_, {})
      .then(executor_, [this](Future<void> r) {
        try {
          r.get();
          ScanSelectedVolumes();
        }
        catch(std::exception const& e) {
          LOG(ERROR) << "Failed to initialize database: " << e.what();
          SetDbOperation("");
        }
      });
}

void FissionSession::ScanSelectedVolumes() {
  SetDbOperation("Scanning volumes...");
  auto const on_progress = [this](fission_daemon::ProgressReport const& report) {
    executor_.submit([this, report] { ShowScanProgress(report); });
  };
  db_operator_
      ->async_add_paths(db_, SelectedMountPoints(), ExcludedPaths(), database_file_, on_progress)
      .then(executor_, [this](Future<fission_daemon::DatabaseFileHeader> r) {
        try {
          auto const header = r.get();
          // The daemon saved the database, with the id the scan started at.
          last_change_id_ = header.last_change_id;
          applied_change_id_ = header.last_change_id;
          more_changes_ = false;
          history_ids_ = header.history_ids;
          has_unsaved_changes_ = false;
          unsaved_change_count_ = 0;
          last_save_time_ = std::chrono::steady_clock::now();
          DatabaseReplaced();
          StartMonitoring();
          SetDbOperation("");
        }
        catch(std::exception const& e) {
          LOG(ERROR) << "Failed to scan volumes: " << e.what();
          DatabaseReplaced();
          SetDbOperation("");
        }
      });
}

void FissionSession::ShowScanProgress(fission_daemon::ProgressReport const& report) {
  std::string const records = std::to_string(report.records) + " records";
  switch(report.phase) {
    case fission_daemon::ProgressReport::Phase::Loading:
      SetDbOperation("Loading database...");
      break;
    case fission_daemon::ProgressReport::Phase::Scanning:
      SetDbOperation("Scanning volumes... " + records);
      break;
    case fission_daemon::ProgressReport::Phase::Saving:
      SetDbOperation("Saving database... " + records);
      break;
  }
}

void FissionSession::StartMonitoring() {
  if(selected_volumes_.empty() || !db_operator_ || !provider_) {
    return;
  }
  is_monitoring_ = true;
  if(last_change_id_ != 0) {
    // Catch up on what changed since the database was saved.
    PollFsChanges();
    return;
  }

  // Without a saved id, changes are tracked from now on.
  fission_daemon::RequestChangesSince request;
  request.mount_points = SelectedMountPoints();
  request.excluded_paths = ExcludedPaths();
  request.since = 0; // Baseline request
  db_operator_->async_get_changes_since(std::move(request))
      .then(executor_, [this](Future<fission_daemon::ChangesSinceResponse> r) {
        try {
          auto resp = r.get();
          last_change_id_ = resp.footer.last_change_id;
          applied_change_id_ = last_change_id_;
          more_changes_ = false;
          history_ids_ = std::move(resp.footer.history_ids);
          SchedulePoll();
        }
        catch(std::exception const& e) {
          LOG(WARNING) << "Failed to initialize change tracking: " << e.what();
          if(is_monitoring_) {
            SchedulePoll();
          }
        }
      });
}

void FissionSession::SchedulePoll() {
  if(!is_monitoring_ || !provider_ || !db_operator_) {
    return;
  }
  // Not zero, which some timers reject.
  auto const delay = more_changes_ ? std::chrono::milliseconds(1) : poll_interval_;
  provider_->ScheduleTimer(delay, [this] {
    if(is_monitoring_) {
      PollFsChanges();
    }
  });
}

void FissionSession::PollFsChanges() {
  if(!is_monitoring_ || !provider_ || !db_operator_ || selected_volumes_.empty()) {
    return;
  }
  MaybeSave();

  fission_daemon::RequestChangesSince request;
  request.mount_points = SelectedMountPoints();
  request.excluded_paths = ExcludedPaths();
  request.since = last_change_id_;
  request.history_ids = history_ids_;
  {
    // Only ask for what the database tracks.
    auto const db = db_.reader();
    request.include_file_size = db->file_columns().has_size();
    request.include_file_created_date = db->file_columns().has_created();
    request.include_file_modified_date = db->file_columns().has_modified();
    request.include_file_accessed_date = db->file_columns().has_accessed();
    request.include_directory_size = db->directory_columns().has_size();
    request.include_directory_created_date = db->directory_columns().has_created();
    request.include_directory_modified_date = db->directory_columns().has_modified();
    request.include_directory_accessed_date = db->directory_columns().has_accessed();
  }

  db_operator_->async_get_changes_since(std::move(request))
      .then(executor_, [this](Future<fission_daemon::ChangesSinceResponse> r) {
        // Also after an error, so that polling slows down again.
        more_changes_ = false;
        try {
          auto resp = r.get();
          if(resp.header.error_code ==
             fission_daemon::ChangesSinceHeader::ErrorCode::SinceTooOld) {
            LOG(WARNING) << "Filesystem change history too old. Rescanning.";
            is_monitoring_ = false;
            pending_rescan_ = true;
            RunNext();
            return;
          }

          last_change_id_ = resp.footer.last_change_id;
          more_changes_ = resp.footer.more;
          // Fills them in for databases saved before they were recorded.
          history_ids_ = std::move(resp.footer.history_ids);
          if(resp.changes.empty() && pending_changes_.empty() && !applying_) {
            // Nothing in between, so the database is up to date.
            applied_change_id_ = last_change_id_;
          }
          if(!resp.changes.empty()) {
            VLOG(1) << "Received " << resp.changes.size()
                    << " filesystem changes up to id " << last_change_id_
                    << (more_changes_ ? ", with more to come" : "");
            // The next poll is scheduled once these are applied.
            {
              fission::ui::MemoryCategoryScope const scope(
                  fission::ui::MemoryCategory::Fsdb);
              pending_changes_.insert(
                  pending_changes_.end(),
                  std::make_move_iterator(resp.changes.begin()),
                  std::make_move_iterator(resp.changes.end()));
            }
            RunNext();
            return;
          }
        }
        catch(std::exception const& e) {
          LOG(WARNING) << "Error querying filesystem changes: " << e.what();
        }
        SchedulePoll();
      });
}

void FissionSession::MaybeSave() {
  // Applying changes would make the database disagree with
  // applied_change_id_, so saving waits for an apply to finish and applies
  // wait for the save, see RunNext.
  if(!has_unsaved_changes_ || saving_ || applying_ || !db_operator_) {
    return;
  }
  auto const since_save = std::chrono::steady_clock::now() - last_save_time_;
  if(since_save < min_save_interval_ ||
     (unsaved_change_count_ < save_change_threshold_ &&
      since_save < max_save_interval_)) {
    return;
  }

  saving_ = true;
  has_unsaved_changes_ = false;
  auto const change_count = std::exchange(unsaved_change_count_, 0);
  db_operator_->async_save_database(db_, database_file_, CurrentFileHeader())
      .then(executor_, [this, change_count](Future<void> r) {
        try {
          r.get();
        }
        catch(std::exception const& e) {
          LOG(ERROR) << "Failed to save database: " << e.what();
          has_unsaved_changes_ = true;
          unsaved_change_count_ += change_count;
        }
        // Also after a failure, so it isn't retried on every poll.
        last_save_time_ = std::chrono::steady_clock::now();
        saving_ = false;
        RunNext();
      });
}

fission_daemon::DatabaseFileHeader FissionSession::CurrentFileHeader() const {
  fission_daemon::DatabaseFileHeader header;
  header.last_change_id = applied_change_id_;
  header.history_ids = history_ids_;
  header.mount_points = SelectedMountPoints();
  header.excluded_paths = ExcludedPaths();
  return header;
}

std::vector<std::string> FissionSession::SelectedMountPoints() const {
  std::vector<std::string> mount_points;
  mount_points.reserve(selected_volumes_.size());
  for(auto&& v : selected_volumes_) {
    mount_points.push_back(v.mount_point().string());
  }
  return mount_points;
}

std::vector<std::string> FissionSession::ExcludedPaths() const {
  // Cloud storage folders are on the volumes they're in, so a scan of the
  // volume would otherwise take them in whether or not they're selected. A
  // selected one is still left out of the volume's scan, so that it isn't
  // scanned twice, and scanned as a root of its own, which its exclusion
  // doesn't affect, as a scan's root is never excluded. Other volumes aren't
  // listed, as scans don't cross into them anyway, and a database is scanned
  // again when what it excludes changes, which would otherwise happen
  // whenever a drive was plugged in.
  std::vector<std::string> excluded;
  for(auto&& location : system_volumes_) {
    if(location.kind() != VolumeKind::CloudStorage) {
      continue;
    }
    bool const below_selected = std::ranges::any_of(
        selected_volumes_,
        [&](VolumeInformation const& root) {
          return is_strictly_below(location.mount_point(), root.mount_point());
        });
    if(below_selected) {
      excluded.push_back(location.mount_point().string());
    }
  }
  return excluded;
}

void FissionSession::NotifyViewUpdated() {
  if(provider_) {
    provider_->ViewUpdated();
  }
}

void FissionSession::SetDbOperation(std::string op) {
  db_operation_ = std::move(op);
  UpdateProviderStatus();
}

void FissionSession::SetViewOperation(std::string op) {
  view_operation_ = std::move(op);
  UpdateProviderStatus();
}

void FissionSession::UpdateProviderStatus() {
  if(!provider_) {
    return;
  }
  std::string_view target;
  if(!view_operation_.empty()) {
    target = view_operation_;
  }
  else if(!db_operation_.empty()) {
    target = db_operation_;
  }
  if(target != current_status_) {
    current_status_ = std::string(target);
    provider_->SetStatus(current_status_);
  }
}
