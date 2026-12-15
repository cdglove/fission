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
#ifndef FSDB_COLLECTOR_HPP
#define FSDB_COLLECTOR_HPP
#pragma once

#include "fsdb/Config.hpp" // IWYU pragma: keep

#include <concepts>
#include <cstdint>
#include <functional>
#include <span>
#include <utility>

#include <boost/core/noncopyable.hpp>

#include "fsdb/BulkRecordAdder.hpp"
#include "fsdb/Path.hpp"
#include "fsdb/detail/Executor.hpp"

namespace fsdb {
class Directory;

// Scans directory trees into a BulkRecordAdder. The records it adds are put
// in order when it's committed, along with the directories' sizes if the
// database stores them, and taken out again if it's aborted or destroyed
// first. The way it reads directories is chosen when fsdb is configured
// (FSDB_COLLECTOR_IMPLEMENTATION): getattrlistbulk on macOS by default, for
// example.
class RecordCollector : public boost::noncopyable {
 public:
  explicit RecordCollector(BulkRecordAdder& target);
  RecordCollector(RecordCollector&& other) noexcept
      : target_(other.target_)
      , start_(other.start_)
      , committed_(other.committed_)
      , progress_(std::move(other.progress_))
      , unreported_(other.unreported_) {
    other.target_ = nullptr;
    other.committed_ = true;
  };

  RecordCollector& operator=(RecordCollector&& other) noexcept {
    target_ = other.target_;
    start_ = other.start_;
    committed_ = other.committed_;
    progress_ = std::move(other.progress_);
    unreported_ = other.unreported_;
    other.target_ = nullptr;
    other.committed_ = true;
    return *this;
  }

  ~RecordCollector();

  // These scan on the calling thread, or split the scan into tasks for an
  // executor, which is anything with submit(std::function<void()>). The
  // calling thread takes part, and the scan is done when this returns.
  //
  // excluded is directories below path that the scan leaves out along with
  // everything in them: they're neither recorded nor read. They're in the
  // same form as path. Paths that aren't below path are ignored, and path
  // itself is never excluded.
  void collect_path(PathView path) {
    collect_path(path, std::span<Path const>());
  }
  void collect_path(PathView path, std::span<Path const> excluded);
  // Not for exclusions, which this would otherwise take if they were in a
  // vector, as that's an exact match.
  template <typename Executor>
    requires(!std::convertible_to<Executor&, std::span<Path const>>)
  void collect_path(PathView path, Executor& executor) {
    collect_path(path, std::span<Path const>(), executor);
  }
  template <typename Executor>
  void collect_path(PathView path, std::span<Path const> excluded, Executor& executor) {
    detail::ExecutorAdapter<Executor> adapter(executor);
    collect_path_with(path, excluded, adapter);
  }
  // Puts what collect_path added in order, so it can be found. Another
  // collect_path can follow.
  void commit();
  // Takes out what collect_path added since the last commit.
  void abort();

  // Called as collect_path goes, after every kDirectoriesPerProgress
  // directories it adds, so a scan that stops reporting has stopped making
  // progress. Called on the thread running collect_path, which can read the
  // target's counts.
  static constexpr std::uint32_t kDirectoriesPerProgress = 256;
  void on_progress(std::function<void()> callback) {
    progress_ = std::move(callback);
  }

  // Whether collect_path(root) adds the record at path, which is reached
  // from root. Following changes to what was collected, such as filesystem
  // events, uses this to keep to exactly the records a scan would have.
  // Reads the filesystem, so path has to exist to be collected.
  // A path in excluded, or below one, isn't collected.
  static bool collects(PathView root, PathView path) {
    return collects(root, path, std::span<Path const>());
  }
  static bool collects(PathView root, PathView path, std::span<Path const> excluded);

 private:
  // Named differently from the public template, which would otherwise be a
  // better match for an ExecutorAdapter and call itself.
  void collect_path_with(
      PathView path,
      std::span<Path const> excluded,
      detail::Executor& executor);
  void collect_path_impl(
      PathView path,
      Directory path_id,
      std::span<Path const> excluded,
      detail::Executor& executor);

  // Called by the scan loops after each directory, so all it does most of
  // the time is count.
  void report_progress() {
    if(++unreported_ < kDirectoriesPerProgress) {
      return;
    }
    unreported_ = 0;
    if(progress_) {
      progress_();
    }
  }

  BulkRecordAdder* target_;
  // Where the adder was before this collected anything, so that aborting can
  // remove what it added.
  BulkRecordAdder::Mark start_;
  // By default we've nothing to commmit.
  bool committed_ = true;
  std::function<void()> progress_;
  std::uint32_t unreported_ = 0;
};
} // namespace fsdb

#endif // FSDB_COLLECTOR_HPP