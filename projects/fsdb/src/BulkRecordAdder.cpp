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
#include "fsdb/BulkRecordAdder.hpp"

#include <utility>

#include "Access.hpp"
#include "RecordObserver.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/detail/Executor.hpp"

namespace fsdb {

using detail::Access;

BulkRecordAdder::BulkRecordAdder(Database& db)
    : db_(db)
    , files_start_(Access::files(db).end_slot())
    , directories_start_(Access::directories(db).end_slot()) {
}

BulkRecordAdder::BulkRecordAdder(BulkRecordAdder&& other) noexcept
    : db_(other.db_)
    , reused_(std::move(other.reused_))
    , files_start_(other.files_start_)
    , directories_start_(other.directories_start_)
    , skip_resolve_(other.skip_resolve_) {
  // The other adder has nothing left to resolve.
  other.reused_.clear();
  other.files_start_ = Access::files(db_).end_slot();
  other.directories_start_ = Access::directories(db_).end_slot();
}

BulkRecordAdder::~BulkRecordAdder() {
  if(!skip_resolve_) {
    resolve();
  }
}

void BulkRecordAdder::resolve() {
  detail::AddedRecords const added(reused_, files_start_, directories_start_);
  if(!added.empty(db_)) {
    detail::InlineExecutor executor;
    Access::notify_bulk_added(db_, added, executor);
  }
  reused_.clear();
  files_start_ = Access::files(db_).end_slot();
  directories_start_ = Access::directories(db_).end_slot();
}

void BulkRecordAdder::skip_resolve(bool skip) {
  skip_resolve_ = skip;
}

void BulkRecordAdder::track(Record rec, std::uint32_t slot, std::uint32_t start) {
  // Slots at or after the start were added to the end of the table, so
  // they're found without listing them.
  if(slot < start) {
    reused_.push_back(rec);
  }
}

File BulkRecordAdder::add_file_unordered(Directory parent, RecordProperties const& props) {
  BOOST_ASSERT(db_.contains(parent));
  std::uint32_t const slot = Access::files(db_).insert(parent, props);
  File const file = Access::file(slot);
  if(file) {
    track(file, slot, files_start_);
  }
  return file;
}

Directory BulkRecordAdder::add_directory_unordered(
    Directory parent,
    RecordProperties const& props) {
  BOOST_ASSERT(db_.contains(parent));
  std::uint32_t const slot = Access::directories(db_).insert(parent, props);
  Directory const directory = Access::directory(slot);
  if(directory) {
    track(directory, slot, directories_start_);
  }
  return directory;
}

BulkRecordAdder::Mark BulkRecordAdder::mark() const {
  return {
      .reused = reused_.size(),
      .files = Access::files(db_).end_slot(),
      .directories = Access::directories(db_).end_slot()};
}

void BulkRecordAdder::discard_after(Mark const& mark) {
  // The records were never put in the ordinals, so they only have to leave
  // the tables.
  detail::Table& files = Access::files(db_);
  detail::Table& directories = Access::directories(db_);
  while(reused_.size() > mark.reused) {
    Record const rec = reused_.back();
    reused_.pop_back();
    (rec.is_directory() ? directories : files).erase(Access::slot(rec));
  }
  // Erasing the last slot shrinks the table, so going backwards removes them
  // all.
  for(std::uint32_t slot = files.end_slot(); slot-- > mark.files;) {
    files.erase(slot);
  }
  for(std::uint32_t slot = directories.end_slot(); slot-- > mark.directories;) {
    directories.erase(slot);
  }
}

} // namespace fsdb
