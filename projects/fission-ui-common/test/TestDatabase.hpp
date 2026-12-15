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
#ifndef FISSION_UI_TEST_TESTDATABASE_HPP
#define FISSION_UI_TEST_TESTDATABASE_HPP
#pragma once

#include <array>
#include <cstdio>
#include <string>
#include <vector>

#include "fission/ui/DatabaseOperator.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/SynchronisedDatabase.hpp"
#include "fsdb/View.hpp"

// Builds root/dNNN/fNNN with known properties. Records are named so the
// path ordinal is predictable.
inline fsdb::Database make_test_database(
    int directories,
    int files_per_directory,
    bool cache_columns,
    bool track_name_ordinal = false) {
  fsdb::DatabaseCreationInfo info;
  info.track_name_ordinal(track_name_ordinal);
  if(cache_columns) {
    info.include_file_size(true)
        .include_file_created(true)
        .include_file_modified(true)
        .include_file_accessed(true)
        .include_directory_size(true)
        .include_directory_created(true)
        .include_directory_modified(true)
        .include_directory_accessed(true);
  }

  auto const props = [](std::string const& name, int idx) {
    return fsdb::RecordProperties(name)
        .size(idx)
        .created(idx + 10000)
        .modified(idx + 20000)
        .accessed(idx + 30000);
  };

  fsdb::Database db(info);
  auto const root = db.add_directory(db.root(), props("root", 0));
  std::array<char, 16> name;
  for(int d = 0; d < directories; ++d) {
    std::snprintf(name.data(), name.size(), "d%03d", d);
    auto dir = db.add_directory(root, props(name.data(), 1 + d * 1000));
    for(int f = 0; f < files_per_directory; ++f) {
      std::snprintf(name.data(), name.size(), "f%03d", f);
      db.add_file(dir, props(name.data(), 1 + d * 1000 + f + 1));
    }
  }
  db.generate_ordinal(fsdb::RecordAttribute::Path);
  return db;
}

// Replaces the database and makes view a view of it in path order. A view's
// destruction changes the database, so it's destroyed under the writer lock,
// before the database (see destroy_test_view).
inline void load_test_database(
    fsdb::SynchronisedDatabase& sync_db,
    fsdb::SynchronisedView& view,
    fsdb::Database&& db) {
  auto writer = sync_db.writer();
  view.reset(writer);
  *writer = std::move(db);
  view.exchange(writer->make_view(fsdb::RecordAttribute::Path));
}

inline void destroy_test_view(
    fsdb::SynchronisedDatabase& sync_db,
    fsdb::SynchronisedView& view) {
  auto writer = sync_db.writer();
  view.reset(writer);
}

inline std::vector<fsdb::Record> view_records(
    fsdb::SynchronisedDatabase const& sync_db,
    fsdb::Ordinal::ViewType view) {
  auto reader = sync_db.reader();
  return {view.begin(), view.end()};
}

inline std::vector<fsdb::Record> view_records(
    fsdb::SynchronisedDatabase const& sync_db,
    fsdb::View const& view) {
  auto reader = sync_db.reader();
  return {view.begin(), view.end()};
}

inline std::vector<fsdb::Record> view_records(
    fsdb::SynchronisedDatabase const& sync_db,
    fsdb::SynchronisedView const& view) {
  auto reader = sync_db.reader();
  fsdb::View const& v = view.get(reader);
  return {v.begin(), v.end()};
}

#endif // FISSION_UI_TEST_TESTDATABASE_HPP
