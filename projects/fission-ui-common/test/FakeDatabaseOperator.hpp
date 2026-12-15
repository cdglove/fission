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
#ifndef FISSION_UI_TEST_FAKEDATABASEOPERATOR_HPP
#define FISSION_UI_TEST_FAKEDATABASEOPERATOR_HPP
#pragma once

#include <boost/thread/future.hpp>
#include <deque>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "fission/ui/DatabaseOperator.hpp"
#include "fission/ui/VolumeInformation.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/SynchronisedDatabase.hpp"
#include "fsdb/View.hpp"

// A pending call into the fake operator. The test completes it, which makes
// the returned future ready and runs any continuations attached to it.
template <typename T>
struct FakeRequest {
  boost::promise<T> promise;

  void complete(T value) {
    promise.set_value(std::move(value));
  }

  void fail(std::string const& what = "fake failure") {
    promise.set_exception(std::runtime_error(what));
  }
};

template <>
struct FakeRequest<void> {
  boost::promise<void> promise;

  void complete() {
    promise.set_value();
  }

  void fail(std::string const& what = "fake failure") {
    promise.set_exception(std::runtime_error(what));
  }
};

// Stands in for the real DatabaseOperator (fission-ui-backend) in tests. The
// DatabaseOperator member functions are defined in FakeDatabaseOperator.cpp
// and record each call here instead of doing any work.
class FakeDatabaseOperator : public DatabaseOperator {
 public:
  FakeDatabaseOperator() = default;

  struct DiscoverVolumes : FakeRequest<std::vector<VolumeInformation>> {};

  struct LoadDatabase : FakeRequest<fission_daemon::DatabaseFileHeader> {
    fsdb::SynchronisedDatabase* database = nullptr;
    std::string path;
  };

  struct SaveDatabase : FakeRequest<void> {
    fsdb::SynchronisedDatabase* database = nullptr;
    std::string path;
    fission_daemon::DatabaseFileHeader header;
  };

  struct AddPaths : FakeRequest<fission_daemon::DatabaseFileHeader> {
    fsdb::SynchronisedDatabase* database = nullptr;
    std::vector<std::string> paths;
    std::vector<std::string> excluded_paths;
    std::string database_file_path;
    fission_daemon::ProgressHandler on_progress;
  };

  struct Compact : FakeRequest<void> {
    fsdb::SynchronisedDatabase* database = nullptr;
  };

  struct UpdateIndex : FakeRequest<void> {
    fsdb::SynchronisedDatabase* database = nullptr;
    fission::ui::IndexSettings settings;
  };

  // Views are move-only and must be destroyed under the writer lock before
  // the database, so tests complete these requests, which hands the view to
  // the session, and complete or clear the release requests under the lock.
  struct MakeView : FakeRequest<fsdb::View> {
    fsdb::SynchronisedDatabase* database = nullptr;
    fsdb::RecordAttribute sort = fsdb::RecordAttribute::None;
    std::optional<fsdb::ViewFilter> filter;

    // Completes with a view built from the database as it is now.
    void complete_built() {
      fsdb::View view;
      {
        auto writer = database->writer();
        view = writer->make_view(sort, filter);
      }
      complete(std::move(view));
    }
  };

  struct RefineView : FakeRequest<fsdb::View> {
    fsdb::SynchronisedDatabase* database = nullptr;
    // The view being refined, which the session keeps until this completes.
    fsdb::SynchronisedView const* from = nullptr;
    fsdb::ViewFilter filter;

    void complete_built() {
      fsdb::View view;
      {
        auto db = database->writer();
        view = db->make_view(db->prepare_refined_view(from->get(db), filter));
      }
      complete(std::move(view));
    }
  };

  struct ReleaseView : FakeRequest<void> {
    fsdb::SynchronisedDatabase* database = nullptr;
    fsdb::View view;

    // Destroys the view, as the real operator does under the writer lock.
    // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): wraps it
    void complete() {
      {
        auto writer = database->writer();
        view = fsdb::View();
      }
      FakeRequest<void>::complete();
    }
  };

  struct StatPaths : FakeRequest<std::vector<fsdb::RecordProperties>> {
    std::vector<fsdb::Path> paths;
    fsdb::PathStatOptions options;
  };

  struct StatPath : FakeRequest<fsdb::RecordProperties> {
    fsdb::Path path;
    fsdb::PathStatOptions options;
  };

  struct GetChangesSince : FakeRequest<fission_daemon::ChangesSinceResponse> {
    fission_daemon::RequestChangesSince request;
  };

  struct ApplyChanges : FakeRequest<fission::ui::DatabaseChange> {
    fsdb::SynchronisedDatabase* database = nullptr;
    std::vector<fission_daemon::ChangeRecord> changes;
  };

  // Each call appends here. Note async_add_path is recorded as an AddPaths
  // with a single path.
  std::deque<DiscoverVolumes> discover_volumes;
  std::deque<LoadDatabase> load_database;
  std::deque<SaveDatabase> save_database;
  std::deque<AddPaths> add_paths;
  std::deque<Compact> compact;
  std::deque<UpdateIndex> update_index;
  std::deque<MakeView> make_view;
  std::deque<RefineView> refine_view;
  std::deque<ReleaseView> release_view;
  std::deque<StatPaths> stat_paths;
  std::deque<StatPath> stat_path;
  std::deque<GetChangesSince> get_changes_since;
  std::deque<ApplyChanges> apply_changes;

  std::size_t total_requests() const {
    return discover_volumes.size() + load_database.size() +
           save_database.size() + add_paths.size() + compact.size() +
           update_index.size() + make_view.size() + refine_view.size() +
           release_view.size() + stat_paths.size() + stat_path.size();
  }
};

#endif // FISSION_UI_TEST_FAKEDATABASEOPERATOR_HPP
