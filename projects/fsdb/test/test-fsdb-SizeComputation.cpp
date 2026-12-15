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
#include <boost/filesystem/path.hpp>
#include <boost/test/unit_test.hpp>
#include "fsdb/Database.hpp"

BOOST_AUTO_TEST_CASE(compute_sizes_simple) {
  fsdb::DatabaseCreationInfo info;
  info.include_file_size(true).include_directory_size(true);
  fsdb::Database db(info);

  auto const root = db.add_directory(
      db.root(),
      fsdb::RecordProperties("root").size(0));

  auto const dirA = db.add_directory(root, fsdb::RecordProperties("A").size(999)); // Bogus size
  db.add_file(dirA, fsdb::RecordProperties("f1").size(10));
  db.add_file(dirA, fsdb::RecordProperties("f2").size(20));

  auto const dirB = db.add_directory(root, fsdb::RecordProperties("B").size(999));
  db.add_file(dirB, fsdb::RecordProperties("f3").size(5));

  auto const dirC = db.add_directory(dirB, fsdb::RecordProperties("C").size(999));
  db.add_file(dirC, fsdb::RecordProperties("f4").size(2));
  db.add_file(dirC, fsdb::RecordProperties("f5").size(3));

  fsdb::compute_directory_sizes(db);

  BOOST_TEST(dirC.size(db) == 5);
  BOOST_TEST(dirB.size(db) == 10); // 5 (files) + 5 (dirC)
  BOOST_TEST(dirA.size(db) == 30);
  BOOST_TEST(root.size(db) == 40);
}

BOOST_AUTO_TEST_CASE(compute_sizes_empty_dirs) {
  fsdb::DatabaseCreationInfo info;
  info.include_file_size(true).include_directory_size(true);
  fsdb::Database db(info);

  auto const root = db.add_directory(
      db.root(),
      fsdb::RecordProperties("root").size(100));
  auto const dirA = db.add_directory(root, fsdb::RecordProperties("A").size(200));

  fsdb::compute_directory_sizes(db);

  BOOST_TEST(dirA.size(db) == 0);
  BOOST_TEST(root.size(db) == 0);
}

BOOST_AUTO_TEST_CASE(compute_sizes_deep_nesting) {
  fsdb::DatabaseCreationInfo info;
  info.include_file_size(true).include_directory_size(true);
  fsdb::Database db(info);

  auto const root = db.add_directory(
      db.root(),
      fsdb::RecordProperties("root").size(0));
  auto curr = root;
  int const depth = 50;
  for(int i = 0; i < depth; ++i) {
    curr = db.add_directory(curr, fsdb::RecordProperties("d").size(0));
  }
  // Add file at bottom
  db.add_file(curr, fsdb::RecordProperties("f").size(100));

  fsdb::compute_directory_sizes(db);

  // Verify propagation
  curr = root;
  // Root + 50 directories.
  // All should be 100.
  // Check a few.
  BOOST_TEST(root.size(db) == 100);

  for(fsdb::Directory dir : db.directories()) {
    BOOST_TEST(dir.size(db) == 100);
  }
}
