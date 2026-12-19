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
#ifndef FISSION_UI_FISSIONSESSION_HPP
#define FISSION_UI_FISSIONSESSION_HPP
#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "fission/ui/DatabaseOperator.hpp"
#include "fission/ui/IndexSettings.hpp"
#include "fission/ui/PostExecutor.hpp"
#include "fission/ui/VolumeInformation.hpp"
#include "fsdb/RecordAttribute.hpp"
#include "fsdb/SynchronisedDatabase.hpp"
#include "fsdb/View.hpp"

// Integration point between FissionSession and the UI that presents it.
// These functions are intentionally not defined here; the application that
// uses FissionSession defines them, typically by casting this to its main
// window. They are not virtual.
class FissionSessionProvider {
 public:
  // Run f later on the thread that owns the session.
  void Post(std::function<void()> f);
  // Short description of what the session is currently doing.
  void SetStatus(std::string_view status);
  // An operation failed in a way the user should know about.
  void ShowError(std::string_view message);
  // The session cannot continue.
  void FatalError(std::string_view message);
  // The session has a different view, or reads it in the other direction.
  // Read the new state from the session.
  void ViewUpdated();
  // The view's records changed as listed, in the order of the view, which
  // doesn't take the direction into account. Read the view from the session.
  void ViewChanged(fsdb::ViewChanges const& changes);
  // Schedule a one-shot callback on the UI event loop after delay.
  void ScheduleTimer(std::chrono::milliseconds delay, std::function<void()> callback);
  // Cancel any pending timer.
  void CancelTimer();

 protected:
  FissionSessionProvider() = default;
  ~FissionSessionProvider() = default;
};

// Owns the database and the view of it that the UI displays, and sequences
// the asynchronous operations that load it, track changes to it, and build
// views of it.
class FissionSession {
 public:
  FissionSession(
      FissionSessionProvider* provider,
      DatabaseOperator* db_operator,
      std::string database_file);
  ~FissionSession();

  FissionSession(FissionSession const&) = delete;
  FissionSession& operator=(FissionSession const&) = delete;

  // Discover volumes, then load or create the database.
  void Start();
  void Shutdown();
  // Rebuilds the database from scratch for the currently selected volumes.
  // Ignored if a discovery, load, or scan is already in progress.
  void Rescan();
  // Blocks until any changes that haven't been saved are written to the
  // database file. For use when exiting, after Shutdown.
  void SaveChanges();

  void SetSearchTerm(std::string term);
  std::string const& GetSearchTerm() const;

  // The term in options is ignored; use SetSearchTerm.
  void SetFilterOptions(DatabaseOperator::FilterOptions const& options);
  DatabaseOperator::FilterOptions const& GetFilterOptions() const;

  // Sorting by the current column reverses the order.
  void SortBy(fsdb::RecordAttribute column);
  fsdb::RecordAttribute GetSortColumn() const;
  bool IsSortAscending() const;

  std::vector<VolumeInformation> const& GetSystemVolumes() const;
  std::vector<VolumeInformation> const& GetSelectedVolumes() const;
  std::vector<std::string> GetSelectedMountPoints() const;
  // Reloads the database if the selection changed.
  void SetSelectedVolumes(std::vector<VolumeInformation> volumes);
  // For restoring a saved selection before Start: once volumes are
  // discovered, those mounted at these paths are selected, rather than the
  // internal ones. Paths with no volume mounted are left out.
  void SetPreferredMountPoints(std::vector<std::string> mount_points);

  // What the database stores and keeps sorted. Removing stored attributes
  // and changing fast sorts is done in place. Storing a new attribute reads
  // the selected volumes again, as there's nowhere else to get its values
  // from. If the view is sorted by a removed attribute, it's sorted by path.
  // Settings set before Start apply to the database once it's loaded.
  void SetIndexSettings(fission::ui::IndexSettings const& settings);
  fission::ui::IndexSettings const& GetIndexSettings() const;

  void SetPollInterval(std::chrono::milliseconds interval);
  std::chrono::milliseconds GetPollInterval() const;

  // Each save rewrites the whole database, so they're spaced out to limit
  // how much is written to the drive. Changes made since the last save are
  // read again from the filesystem's change history the next time the
  // database is loaded, so these only bound how many. New changes are saved
  // once there are at least the threshold of them, or once the maximum
  // interval has passed, but never sooner than the minimum interval after
  // the last save.
  void SetMinSaveInterval(std::chrono::milliseconds interval);
  std::chrono::milliseconds GetMinSaveInterval() const;
  void SetMaxSaveInterval(std::chrono::milliseconds interval);
  std::chrono::milliseconds GetMaxSaveInterval() const;
  void SetSaveChangeThreshold(std::uint64_t changes);
  std::uint64_t GetSaveChangeThreshold() const;

  fsdb::SynchronisedDatabase const& GetDatabase() const;
  fsdb::SynchronisedView const& GetView() const;

  std::optional<std::chrono::microseconds> GetLastSearchDuration() const;

 private:
  struct SortOrder {
    fsdb::RecordAttribute column = fsdb::RecordAttribute::Path;
    bool ascending = true;
  };

  // What the view should be sorted by, and which records it keeps.
  struct ViewSpec {
    fsdb::RecordAttribute sort = fsdb::RecordAttribute::Path;
    std::optional<fsdb::ViewFilter> filter;
    // The filter options keep no records, so there's nothing to build.
    bool keeps_nothing = false;
    // Why no filter could be made for the search, such as an expression
    // that isn't valid, in which case there's nothing to build.
    std::string invalid_search;

    friend bool operator==(ViewSpec const& a, ViewSpec const& b) = default;
  };

  // Runs the next operation once nothing else is, see RunNext.
  void RunNext();
  void BeginApply();
  // Whether the database stores and sorts what index_settings_ asks for, or
  // failed to.
  bool HasWantedIndex() const;
  void BeginIndexChange();
  ViewSpec WantedView() const;
  // Whether the view is the wanted one, or failed to build.
  bool HasWantedView() const;
  // Whether the base is a view of every record sorted by sort.
  bool HasBaseFor(fsdb::RecordAttribute sort) const;
  // The view a search for spec can filter rather than sort, if there is one:
  // the view shown if spec narrows it, or the base.
  fsdb::SynchronisedView const* RefineSource(ViewSpec const& spec) const;
  void BeginViewBuild();
  // Replaces the view, keeping the old one as the base or releasing it.
  void InstallView(ViewSpec spec, fsdb::View view);
  void ReleaseBase();
  // Tells the UI what changes to the database did to the view.
  void TakeViewChanges();
  // The database was loaded, created or scanned, which emptied the view.
  void DatabaseReplaced();

  void DiscoverVolumes();
  void LoadDatabase();
  void CreateDatabase();
  void ScanSelectedVolumes();
  void ShowScanProgress(fission_daemon::ProgressReport const& report);

  void StartMonitoring();
  void SchedulePoll();
  void PollFsChanges();

  // Saves the database if it has changed and it's time to.
  void MaybeSave();
  fission_daemon::DatabaseFileHeader CurrentFileHeader() const;
  std::vector<std::string> SelectedMountPoints() const;
  // The cloud storage folders below the selected locations, selected or not,
  // which their scans leave out. Those selected are scanned as roots of
  // their own.
  std::vector<std::string> ExcludedPaths() const;

  void NotifyViewUpdated();

  void SetDbOperation(std::string op);
  void SetViewOperation(std::string op);
  void UpdateProviderStatus();

  FissionSessionProvider* provider_ = nullptr;
  DatabaseOperator* db_operator_ = nullptr;
  PostExecutor<FissionSessionProvider> executor_;
  std::string database_file_;

  fsdb::SynchronisedDatabase db_;
  // Declared after the database, which it's destroyed before.
  fsdb::SynchronisedView view_;
  // What view_ was built for. Nothing is shown until a view is built.
  ViewSpec view_spec_{.keeps_nothing = true};
  // While a search is shown, the view of every record that was shown before
  // it, in the same order. A search that doesn't narrow the last one filters
  // it rather than sorting again, and clearing the search shows it.
  fsdb::SynchronisedView base_view_;
  // What base_view_ is sorted by, if it holds a view. It may have been
  // emptied since, by replacing the database, and still need releasing.
  std::optional<fsdb::RecordAttribute> base_sort_;
  // A view that failed to build, which isn't tried again until a different
  // one is wanted. view_ is still the one before it.
  std::optional<ViewSpec> failed_spec_;
  // Whether the database has been loaded, created or scanned, so that a view
  // of it is worth building.
  bool database_ready_ = false;

  std::string search_term_;
  DatabaseOperator::FilterOptions filter_options_;
  // How the view is sorted. Path by default because there's always a path
  // ordinal to read.
  SortOrder sort_order_;
  // How it's been asked to be sorted, which it will be once a view is built.
  SortOrder wanted_order_;

  // True while a view build or apply is running. The pending requests below
  // wait for it to finish; in priority order they are rescanning, applying
  // changes and building the wanted view.
  bool busy_ = false;
  bool pending_rescan_ = false;
  std::vector<fission_daemon::ChangeRecord> pending_changes_;

  std::vector<VolumeInformation> selected_volumes_;
  std::vector<VolumeInformation> system_volumes_;
  std::optional<std::vector<std::string>> preferred_mount_points_;

  fission::ui::IndexSettings index_settings_;
  // Settings whose fast sorts failed to apply, which aren't tried again until
  // different ones are set.
  std::optional<fission::ui::IndexSettings> failed_index_;

  std::chrono::milliseconds poll_interval_{1000};
  // Where the next poll for changes starts from.
  std::uint64_t last_change_id_ = 0;
  // The daemon had more changes than fit in its last response, so the next
  // poll comes as soon as these are applied.
  bool more_changes_ = false;
  bool is_monitoring_ = false;

  // The database reflects every change up to this id. Behind last_change_id_
  // while received changes wait to be applied.
  std::uint64_t applied_change_id_ = 0;
  // The change histories the ids are in, see DatabaseFileHeader.
  std::vector<std::string> history_ids_;
  // A save reads the database alongside applied_change_id_, so it and
  // applying changes wait for each other, see MaybeSave.
  bool applying_ = false;
  bool saving_ = false;
  bool has_unsaved_changes_ = false;
  // The changes received in batches that changed the database since it was
  // last saved.
  std::uint64_t unsaved_change_count_ = 0;
  std::chrono::milliseconds min_save_interval_{std::chrono::minutes(10)};
  std::chrono::milliseconds max_save_interval_{std::chrono::hours(2)};
  std::uint64_t save_change_threshold_ = 100'000;
  std::chrono::steady_clock::time_point last_save_time_;

  std::optional<std::chrono::microseconds> last_search_duration_;
  std::chrono::steady_clock::time_point search_start_time_;

  std::string db_operation_;
  std::string view_operation_;
  std::string current_status_;
};

#endif // FISSION_UI_FISSIONSESSION_HPP
