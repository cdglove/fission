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

#include "fsdb/RecordCollector.hpp"

#include <algorithm>
#include <boost/operators.hpp>
#include <iterator>
#include <utility>

#include "fsdb/Algorithm.hpp"
#include "fsdb/BulkRecordAdder.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Path.hpp"
#include "fsdb/PathStat.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/detail/Executor.hpp"

#ifdef __APPLE__
#  include "darwin/DatalessMaterialization.hpp"
#endif

namespace fsdb {

namespace {
Directory find_leaf(fsdb::Database const& db, fsdb::PathView p) {
  if(p.empty()) {
    return {};
  }

  StringView target_name = (p == p.root_path()) ? p.root_path().string_view()
                                                : p.filename().string_view();

  auto&& directories = db.directories();
  auto matched_name = directories.begin();
  while(matched_name != directories.end()) {
    // Find any entry that matches.
    matched_name = std::find_if(matched_name, directories.end(), [&](Directory d) {
      return d.name(db) == target_name;
    });

    // For each matching entry, check the full path.
    if(matched_name != directories.end()) {
      // The rest of the path, from the bottom up, must be the names of the
      // directory's ancestors, with nothing left over on either side.
      auto const range = ancestors(db, *matched_name);
      auto [dir, segment] = std::mismatch(
          range.begin(),
          range.end(),
          std::next(p.rbegin()),
          p.rend(),
          [&](Directory d, PathView name) {
            return d.name(db) == name.string_view();
          });
      if(dir == range.end() && segment == p.rend()) {
        return *matched_name;
      }

      ++matched_name;
    }
  }

  return {};
}

Directory find_nearest_existing_path(
    Database const& db,
    fsdb::PathView path,
    PathView* ancestor_path) {
  Directory ancestor = find_leaf(db, path);
  while(!ancestor && path != path.root_path()) {
    path.remove_filename();
    ancestor = find_leaf(db, path);
  }

  if(!ancestor) {
    ancestor = db.root();
    if(ancestor_path) {
      *ancestor_path = PathView();
    }
  }
  else if(ancestor_path) {
    *ancestor_path = path;
  }

  return ancestor;
}

Directory add_directory_by_path(BulkRecordAdder& adder, fsdb::PathView path) {
  // In fsdb's format, so a Windows drive's root is stored as C:/.
  Path clean_path = path.generic_string();
  while(clean_path.size() > clean_path.root_path().size() &&
        PathView::is_separator(clean_path.string().back())) {
    clean_path.remove_trailing_separator();
  }
  if(clean_path.empty()) {
    return adder.target().root();
  }

  PathView ancestor_path;
  Directory ancestor =
      find_nearest_existing_path(adder.target(), clean_path, &ancestor_path);

  if(ancestor != adder.target().root() && ancestor_path == clean_path) {
    return ancestor;
  }

  auto const diff = std::ranges::mismatch(clean_path, ancestor_path);
  Path current_path = ancestor_path;

  auto&& db = adder.target();
  PathStat const stater(
      PathStatOptions()
          .created_date(db.directory_columns().has_created())
          .accessed_date(db.directory_columns().has_accessed())
          .modified_date(db.directory_columns().has_modified()));
  for(auto i = diff.in1; i != clean_path.end(); ++i) {
    current_path /= *i;
    RecordProperties const props = stater.stat(PathView(current_path));
    // The database needs a value for each column it tracks. Directory sizes
    // are computed from their contents later, and a date the stat couldn't
    // read is stood in for by zero.
    ancestor = adder.add_directory_unordered(
        ancestor,
        RecordProperties(i->string_view())
            .accessed(props.accessed().value_or(0))
            .created(props.created().value_or(0))
            .modified(props.modified().value_or(0))
            .size(0));
  }

  return ancestor;
}

} // namespace

RecordCollector::RecordCollector(BulkRecordAdder& target)
    : target_(&target)
    , start_(target.mark()) {
}

RecordCollector::~RecordCollector() {
  if(!committed_) {
    abort();
  }
}

void RecordCollector::collect_path(PathView path, std::span<Path const> excluded) {
  detail::InlineExecutor executor;
  collect_path_with(path, excluded, executor);
}

void RecordCollector::collect_path_with(
    PathView path,
    std::span<Path const> excluded,
    detail::Executor& executor) {
  committed_ = false;
#ifdef __APPLE__
  DatalessMaterializationOff dataless_off;
#endif
  Directory path_id = add_directory_by_path(*target_, path);
  collect_path_impl(path, path_id, excluded, executor);
}

void RecordCollector::commit() {
  auto&& db = target_->target();
  if(db.file_columns().has_size() && db.directory_columns().has_size()) {
    compute_directory_sizes(db);
  }
  target_->resolve();
  start_ = target_->mark();
  committed_ = true;
}

void RecordCollector::abort() {
  BOOST_ASSERT(!committed_);
  target_->discard_after(start_);
}

} // namespace fsdb
