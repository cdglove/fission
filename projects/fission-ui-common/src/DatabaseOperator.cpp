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
#include "fission/ui/DatabaseOperator.hpp"

#include <algorithm>
#include <chrono>
#include <exception>
#include <iomanip>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include <boost/algorithm/string.hpp>
#include <boost/thread/executors/basic_thread_pool.hpp>

#include "DaemonClient.hpp"
#include "absl/log/log.h"
#include "fission/ui/DatabaseUpdater.hpp"
#include "fission/ui/MemoryCategory.hpp"
#include "fission/ui/Utility.hpp"
#include "fission/ui/VolumeInformation.hpp"
#include "fsdb/Algorithm.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/RecordMatch.hpp"
#include "fsdb/SortRecords.hpp"
#include "fsdb/SynchronisedDatabase.hpp"

namespace {
template <typename T>
using Promise = boost::promise<T>;

// How long applying changes holds the writer lock before it lets threads
// waiting for it go first. About a frame, so the UI can draw.
constexpr std::chrono::milliseconds kTimeSlice{16};

// Seconds since start, for log messages.
std::string elapsed(std::chrono::steady_clock::time_point start) {
  std::chrono::duration<double> seconds = std::chrono::steady_clock::now() - start;
  std::ostringstream out;
  out << std::fixed << std::setprecision(3) << seconds.count() << "s";
  return out.str();
}

std::string join(std::vector<std::string> const& paths) {
  std::string joined;
  for(auto&& p : paths) {
    if(!joined.empty()) {
      joined += ", ";
    }
    joined += p;
  }
  return joined;
}

class DatabaseOperatorImpl : public DatabaseOperator {
 public:
  DatabaseOperatorImpl() = default;
  ~DatabaseOperatorImpl() override = default;

  std::vector<VolumeInformation> discover_volumes() {
    auto const start = std::chrono::steady_clock::now();
    try {
      auto volumes = load_volumes();
      LOG(INFO) << "Discovered " << volumes.size() << " volumes in "
                << elapsed(start);
      return volumes;
    }
    catch(std::exception const& ex) {
      LOG(ERROR) << "Failed to discover volumes (" << ex.what() << ")";
      throw;
    }
    catch(...) {
      LOG(ERROR) << "Failed to discover volumes for an unknown reason.";
      throw;
    }
  }

  fission_daemon::DatabaseFileHeader load_existing_database(
      fsdb::SynchronisedDatabase& database,
      std::string const& path_to_file) {
    fission::ui::MemoryCategoryScope const scope(fission::ui::MemoryCategory::Fsdb);
    auto start = std::chrono::steady_clock::now();
    auto writer = database.writer();
    auto header = fission_daemon::read_database_file(path_to_file, *writer);
    LOG(INFO) << "Loaded database " << path_to_file << " in " << elapsed(start);
    return header;
  }

  void save_database(
      fsdb::SynchronisedDatabase& database,
      std::string const& path_to_file,
      fission_daemon::DatabaseFileHeader const& header) {
    fission::ui::MemoryCategoryScope const scope(fission::ui::MemoryCategory::Fsdb);
    auto const start = std::chrono::steady_clock::now();
    auto const reader = database.reader();
    auto waited = elapsed(start);
    auto locked = std::chrono::steady_clock::now();
    fission_daemon::write_database_file(path_to_file, header, *reader);
    LOG(INFO) << "Saved database " << path_to_file << " in " << elapsed(locked)
              << " after waiting " << waited << " for the lock";
  }

  fission_daemon::DatabaseFileHeader add_paths(
      fsdb::SynchronisedDatabase& database,
      std::vector<std::string> const& paths,
      std::vector<std::string> const& excluded_paths,
      std::string const& database_file_path,
      fission_daemon::ProgressHandler const& on_progress) {
    fission::ui::MemoryCategoryScope const scope(fission::ui::MemoryCategory::Fsdb);
    auto const names = join(paths);
    LOG(INFO) << "Scanning " << names;
    auto const start = std::chrono::steady_clock::now();
    auto header = daemon_.append_mount_points(
        paths,
        excluded_paths,
        database,
        database_file_path,
        on_progress);
    LOG(INFO) << "Scanned " << names << " in " << elapsed(start);
    return header;
  }

  std::vector<fsdb::RecordProperties> get_stat_for_paths(
      std::vector<fsdb::Path> const& paths,
      fsdb::PathStatOptions const& options) const {
    fission::ui::MemoryCategoryScope const scope(
        fission::ui::MemoryCategory::RecordView);
    auto const start = std::chrono::steady_clock::now();
    std::vector<fsdb::RecordProperties> results;
    daemon_.get_stat_for_paths(paths, results, options);
    VLOG(1) << "Fetched stats for " << paths.size() << " paths in "
            << elapsed(start);
    return results;
  }

  fsdb::RecordProperties get_stat_for_path(
      fsdb::Path const& path,
      fsdb::PathStatOptions const& options) const {
    fission::ui::MemoryCategoryScope scope(fission::ui::MemoryCategory::RecordView);
    return daemon_.get_stat_for_path(path, options);
  }

  fission_daemon::ChangesSinceResponse get_changes_since(
      fission_daemon::RequestChangesSince const& request) const {
    fission::ui::MemoryCategoryScope scope(fission::ui::MemoryCategory::Fsdb);
    return daemon_.get_changes_since(request);
  }

  fission::ui::DatabaseChange apply_changes(
      fsdb::SynchronisedDatabase& database,
      std::vector<fission_daemon::ChangeRecord> const& changes) {
    fission::ui::MemoryCategoryScope const scope(fission::ui::MemoryCategory::Fsdb);
    // The changes are applied under one writer lock. Once it has been held
    // for kTimeSlice, it's let go and taken again as soon as a thread is
    // waiting for it, so that a large batch doesn't hold up readers, such as
    // the main thread, for much longer than that. The lock queues requests
    // in order, so the threads waiting go first. A directory
    // that has to be read is read without the lock, and applying the change
    // checks that it still needs it.
    auto const start = std::chrono::steady_clock::now();
    auto result = fission::ui::DatabaseChange::Unchanged;
    // Directories are read by the daemon, as this process may not have
    // permission to.
    fission::ui::DirectoryReader const reader =
        [this](fsdb::Path const& path, fsdb::Database& contents) {
          daemon_.scan_path(path.string(), {}, contents);
        };
    auto db = database.writer();
    auto slice_start = std::chrono::steady_clock::now();
    for(auto const& change : changes) {
      std::optional<fission::ui::DirectoryScan> scan =
          fission::ui::DirectoryScan::prepare(*db, change);
      if(scan) {
        db.unlock();
        scan->run(reader);
        db = database.writer();
      }

      auto const change_result =
          fission::ui::apply_change(*db, change, scan ? &*scan : nullptr, reader);
      if(change_result == fission::ui::DatabaseChange::Changed) {
        result = fission::ui::DatabaseChange::Changed;
      }

      auto const now = std::chrono::steady_clock::now();
      if(now - slice_start > kTimeSlice && database.has_waiters()) {
        db.unlock();
        db = database.writer();
        slice_start = std::chrono::steady_clock::now();
      }
    }
    // Changes arrive all the time, so this is only logged with --verbose.
    VLOG(1) << "Applied " << changes.size() << " filesystem changes in "
            << elapsed(start);
    return result;
  }

  // Compacting changes record ids, so any views of the database have to be
  // reset afterwards.
  void compact(fsdb::SynchronisedDatabase& database) {
    fission::ui::MemoryCategoryScope scope(fission::ui::MemoryCategory::Fsdb);
    auto db = database.writer();
    if(db->should_compact()) {
      db->compact();
    }
  }

  void update_index(
      fsdb::SynchronisedDatabase& database,
      fission::ui::IndexSettings const& settings) {
    fission::ui::MemoryCategoryScope const scope(fission::ui::MemoryCategory::Fsdb);
    auto db = database.writer();
    if(!settings.columns_match(*db)) {
      settings.remove_unwanted_columns(*db);
      LOG(INFO) << "Removed the columns the index settings don't store";
    }
    for(fsdb::RecordAttribute const a : fission::ui::kFastSortAttributes) {
      bool const active = db->ordinal(a).active();
      if(settings.fast_sorts(a) && !active) {
        auto const start = std::chrono::steady_clock::now();
        db->generate_ordinal(a, workers_);
        LOG(INFO) << "Generated the " << enum_to_string(a) << " ordinal in "
                  << elapsed(start);
      }
      else if(!settings.fast_sorts(a) && active) {
        db->untrack_ordinal(a);
        LOG(INFO) << "Removed the " << enum_to_string(a) << " ordinal";
      }
    }
  }

  fsdb::View make_view(
      fsdb::SynchronisedDatabase& database,
      fsdb::RecordAttribute sort,
      std::optional<fsdb::ViewFilter> filter) {
    fission::ui::MemoryCategoryScope const scope(
        fission::ui::MemoryCategory::RecordView);
    auto const start = std::chrono::steady_clock::now();
    fsdb::View view =
        database.make_view(database.upgrader(), sort, std::move(filter), workers_);
    // Changes to the database change the view, so it's read under a lock.
    auto db = database.reader();
    LOG(INFO) << "Made a view of " << view.size() << " records sorted by "
              << enum_to_string(sort) << " in " << elapsed(start);
    return view;
  }

  fsdb::View refine_view(
      fsdb::SynchronisedDatabase& database,
      fsdb::SynchronisedView const& from,
      fsdb::ViewFilter filter) {
    fission::ui::MemoryCategoryScope const scope(
        fission::ui::MemoryCategory::RecordView);
    auto const start = std::chrono::steady_clock::now();
    auto upgrader = database.upgrader();
    std::size_t const from_size = from.get(upgrader).size();
    fsdb::View view =
        database.make_refined_view(std::move(upgrader), from, std::move(filter));
    auto db = database.reader();
    LOG(INFO) << "Refined a view of " << from_size << " records to "
              << view.size() << " in " << elapsed(start);
    return view;
  }

  void release_view(fsdb::SynchronisedDatabase& database, fsdb::View view) {
    fission::ui::MemoryCategoryScope scope(fission::ui::MemoryCategory::RecordView);
    auto writer = database.writer();
    fsdb::View const released = std::move(view);
  }

  template <typename Fn, typename... Args>
  auto async(Fn&& fn, Args&&... args) {
    using ResultType = std::invoke_result_t<Fn, Args...>;
    Promise<ResultType> promise;
    Future<ResultType> future = promise.get_future();

    workers_.submit([fn = std::forward<Fn>(fn),
                     promise = std::move(promise),
                     ... args = std::forward<Args>(args)]() mutable {
      try {
        if constexpr(std::is_void_v<ResultType>) {
          fn(std::forward<Args>(args)...);
          promise.set_value();
        }
        else {
          promise.set_value(fn(std::forward<Args>(args)...));
        }
      }
      catch(...) {
        promise.set_exception(boost::current_exception());
      }
    });

    return future;
  }

 private:
  boost::executors::basic_thread_pool workers_{
      boost::thread::hardware_concurrency()};
  fission_daemon::FissionClient daemon_;
};

DatabaseOperatorImpl* impl(DatabaseOperator* that) {
  return static_cast<DatabaseOperatorImpl*>(that);
}

DatabaseOperatorImpl const* impl(DatabaseOperator const* that) {
  return static_cast<DatabaseOperatorImpl const*>(that);
}
} // namespace

template <typename Fn>
auto DatabaseOperator::async(Fn&& fn) {
  return impl(this)->async(std::forward<Fn>(fn));
}

std::unique_ptr<DatabaseOperator> DatabaseOperator::create() {
  return std::make_unique<DatabaseOperatorImpl>();
}

DatabaseOperator::DatabaseOperator() = default;
DatabaseOperator::~DatabaseOperator() = default;

Future<std::vector<VolumeInformation>> DatabaseOperator::async_discover_volumes() {
  return async([this] { return impl(this)->discover_volumes(); });
}

Future<fission_daemon::DatabaseFileHeader> DatabaseOperator::async_load_existing_database(
    fsdb::SynchronisedDatabase& database,
    std::string path_to_file) {
  return async([this, &database, path_to_file = std::move(path_to_file)] {
    return impl(this)->load_existing_database(database, path_to_file);
  });
}

Future<void> DatabaseOperator::async_save_database(
    fsdb::SynchronisedDatabase& database,
    std::string path_to_file,
    fission_daemon::DatabaseFileHeader header) {
  return async([this,
                &database,
                path_to_file = std::move(path_to_file),
                header = std::move(header)] {
    impl(this)->save_database(database, path_to_file, header);
  });
}

Future<fission_daemon::DatabaseFileHeader> DatabaseOperator::async_add_paths(
    fsdb::SynchronisedDatabase& database,
    std::vector<std::string> paths,
    std::vector<std::string> excluded_paths,
    std::string database_file_path,
    fission_daemon::ProgressHandler on_progress) {
  return async([this,
                &database,
                paths = std::move(paths),
                excluded_paths = std::move(excluded_paths),
                database_file_path = std::move(database_file_path),
                on_progress = std::move(on_progress)] {
    return impl(this)->add_paths(
        database,
        paths,
        excluded_paths,
        database_file_path,
        on_progress);
  });
}

Future<fission_daemon::DatabaseFileHeader> DatabaseOperator::async_add_path(
    fsdb::SynchronisedDatabase& database,
    std::string path,
    std::string database_file_path) {
  return async_add_paths(
      database,
      std::vector<std::string>{std::move(path)},
      {},
      std::move(database_file_path));
}

Future<void> DatabaseOperator::async_compact(fsdb::SynchronisedDatabase& database) {
  return async([this, &database] {
    impl(this)->compact(database);
    return;
  });
}

Future<void> DatabaseOperator::async_update_index(
    fsdb::SynchronisedDatabase& database,
    fission::ui::IndexSettings settings) {
  return async([this, &database, settings] {
    impl(this)->update_index(database, settings);
  });
}

Future<fsdb::View> DatabaseOperator::async_make_view(
    fsdb::SynchronisedDatabase& database,
    fsdb::RecordAttribute sort,
    std::optional<fsdb::ViewFilter> filter) {
  return async([this, &database, sort, filter = std::move(filter)]() mutable {
    return impl(this)->make_view(database, sort, std::move(filter));
  });
}

Future<fsdb::View> DatabaseOperator::async_refine_view(
    fsdb::SynchronisedDatabase& database,
    fsdb::SynchronisedView const& from,
    fsdb::ViewFilter filter) {
  return async([this, &database, &from, filter = std::move(filter)]() mutable {
    return impl(this)->refine_view(database, from, std::move(filter));
  });
}

Future<void> DatabaseOperator::async_release_view(
    fsdb::SynchronisedDatabase& database,
    fsdb::View view) {
  return async([this, &database, view = std::move(view)]() mutable {
    impl(this)->release_view(database, std::move(view));
  });
}

Future<std::vector<fsdb::RecordProperties>> DatabaseOperator::async_get_stat_for_paths(
    std::vector<fsdb::Path> const& paths,
    fsdb::PathStatOptions const& options) {
  // An init-capture, so the copy of paths isn't const and moving the task
  // moves it.
  return async([this, paths = paths, options] {
    return impl(this)->get_stat_for_paths(paths, options);
  });
}

Future<fsdb::RecordProperties> DatabaseOperator::async_get_stat_for_path(
    fsdb::Path const& path,
    fsdb::PathStatOptions const& options) {
  // An init-capture, so the copy of path isn't const and moving the task
  // moves it.
  return async([this, path = path, options] {
    return impl(this)->get_stat_for_path(path, options);
  });
}

Future<fission_daemon::ChangesSinceResponse> DatabaseOperator::async_get_changes_since(
    fission_daemon::RequestChangesSince request) {
  return async([this, request = std::move(request)] {
    return impl(this)->get_changes_since(request);
  });
}

Future<fission::ui::DatabaseChange> DatabaseOperator::async_apply_changes(
    fsdb::SynchronisedDatabase& database,
    std::vector<fission_daemon::ChangeRecord> changes) {
  return async([this, &database, changes = std::move(changes)] {
    return impl(this)->apply_changes(database, changes);
  });
}
