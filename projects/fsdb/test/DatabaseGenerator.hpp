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
#ifndef FSDB_TEST_DABABASEBUILDER_HPP
#define FSDB_TEST_DABABASEBUILDER_HPP
#pragma once

#include <boost/filesystem/path.hpp>
#include "fsdb/BulkRecordAdder.hpp"
#include "fsdb/Database.hpp"

class DatabaseGenerator {
 public:
  fsdb::Database build_recursive(int width, int depth) {
    fsdb::DatabaseCreationInfo info;
    info.include_file_size(true)
        .include_file_created(true)
        .include_file_modified(true)
        .include_file_accessed(true)
        .include_directory_size(true)
        .include_directory_created(true)
        .include_directory_modified(true)
        .include_directory_accessed(true);
    fsdb::Database db(info);
    width_ = width;
    depth_ = depth;
    path_.clear();
    adder_.emplace(db.begin_bulk_add());
    adder_->skip_resolve(true);
    fsdb::Directory const root = db.add_directory(
        db.root(),
        fsdb::RecordProperties("root").size(0).accessed(10000).created(20000).modified(
            30000));
    build_recursive_impl(root, 0);
    db.generate_ordinal(fsdb::RecordAttribute::Path);
    return db;
  }

  fsdb::Database build_recursive_with_ordinals(int width, int depth) {
    fsdb::DatabaseCreationInfo info;
    info.track_name_ordinal(true)
        .track_size_ordinal(true)
        .track_created_ordinal(true)
        .track_accessed_ordinal(true)
        .track_modified_ordinal(true);
    fsdb::Database db(info);
    width_ = width;
    depth_ = depth;
    path_.clear();
    fsdb::Directory const root = db.add_directory(
        db.root(),
        fsdb::RecordProperties("root").size(0).accessed(10000).created(20000).modified(
            30000));
    adder_.emplace(db.begin_bulk_add());
    build_recursive_impl(root, 0);
    adder_.reset();
    return db;
  }

 private:
  std::string path_;
  int width_ = 0;
  int depth_ = 0;
  std::optional<fsdb::BulkRecordAdder> adder_;

  void build_recursive_impl(fsdb::Directory parent, int current_depth) {
    if(current_depth == depth_) {
      path_.push_back('f');
      path_.push_back('a');
      for(int i = 0; i < width_; ++i) {
        auto const idx = (width_ * current_depth) + i;
        fsdb::File const new_file = adder_->add_file_unordered(
            parent,
            fsdb::RecordProperties(path_)
                .size(idx)
                .created(idx + 10000)
                .modified(idx + 20000)
                .accessed(idx + 30000));
        ++path_.back();
      }
      path_.pop_back();
      path_.pop_back();
      return;
    }

    path_.push_back('a');
    for(int i = 0; i < width_; ++i) {
      auto const idx = (width_ * current_depth) + i;
      fsdb::Directory const new_dir = adder_->add_directory_unordered(
          parent,
          fsdb::RecordProperties(path_)
              .size(idx)
              .created(idx + 10000)
              .modified(idx + 20000)
              .accessed(idx + 30000));
      build_recursive_impl(new_dir, current_depth + 1);
      ++path_.back();
    }
    path_.pop_back();
  }
};

#endif // FSDB_TEST_DABABASEBUILDER_HPP
