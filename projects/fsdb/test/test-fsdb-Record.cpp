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
#include <boost/test/unit_test.hpp>

#include <unordered_set>

#include "fsdb/Database.hpp"
#include "fsdb/HandleMap.hpp"
#include "fsdb/Path.hpp"
#include "fsdb/Record.hpp"

BOOST_AUTO_TEST_CASE(Record_null_handles) {
  using namespace fsdb;
  BOOST_TEST(!File());
  BOOST_TEST(!Directory());
  BOOST_TEST(!Record());
  BOOST_TEST(!Record(File()));
  BOOST_TEST(!Record(Directory()));
  BOOST_TEST(!Record().is_file());
  BOOST_TEST(!Record().is_directory());
  BOOST_TEST(Record(File()) == Record(Directory()));
}

BOOST_AUTO_TEST_CASE(Record_kind) {
  using namespace fsdb;
  Database db;
  Directory dir = db.add_directory(db.root(), RecordProperties("d"));
  File file = db.add_file(dir, RecordProperties("f"));
  BOOST_TEST(static_cast<bool>(dir));
  BOOST_TEST(static_cast<bool>(file));

  Record from_file = file;
  Record from_dir = dir;
  BOOST_TEST(from_file.is_file());
  BOOST_TEST(!from_file.is_directory());
  BOOST_TEST(from_file.as_file() == file);
  BOOST_TEST(!from_file.as_directory());

  BOOST_TEST(from_dir.is_directory());
  BOOST_TEST(!from_dir.is_file());
  BOOST_TEST(from_dir.as_directory() == dir);
  BOOST_TEST(!from_dir.as_file());

  // The first file and the first directory can have the same slot, but they're
  // different records.
  BOOST_TEST(from_file != from_dir);
}

BOOST_AUTO_TEST_CASE(Record_accessors_agree_with_typed_ones) {
  using namespace fsdb;
  Database db(
      DatabaseCreationInfo().include_file_size(true).include_directory_size(true));
  Directory dir = db.add_directory(db.root(), RecordProperties("d").size(7));
  File const file = db.add_file(dir, RecordProperties("f").size(3));

  BOOST_TEST(Record(file).name(db) == file.name(db));
  BOOST_TEST(Record(file).parent(db) == dir);
  BOOST_TEST(Record(file).size(db) == 3u);
  BOOST_TEST(Record(dir).name(db) == "d");
  BOOST_TEST(Record(dir).parent(db) == db.root());
  BOOST_TEST(Record(dir).size(db) == 7u);
  BOOST_TEST(Record(file).path(db).string() == "d/f");
  BOOST_TEST(!db.root().parent(db));
}

BOOST_AUTO_TEST_CASE(Record_files_order_before_directories) {
  using namespace fsdb;
  Database db;
  Directory const a = db.add_directory(db.root(), RecordProperties("a"));
  Directory const b = db.add_directory(db.root(), RecordProperties("b"));
  File const f = db.add_file(a, RecordProperties("f"));
  File const g = db.add_file(a, RecordProperties("g"));
  BOOST_TEST((Record(f) < Record(g)));
  BOOST_TEST((Record(g) < Record(a)));
  BOOST_TEST((Record(a) < Record(b)));
  BOOST_TEST((f < g));
  BOOST_TEST((a < b));
}

BOOST_AUTO_TEST_CASE(Record_hash) {
  using namespace fsdb;
  Database db;
  Directory const dir = db.add_directory(db.root(), RecordProperties("d"));
  File file = db.add_file(dir, RecordProperties("f"));
  std::unordered_set<Record> records{file, dir, Record(db.root())};
  BOOST_TEST(records.size() == 3u);
  BOOST_TEST(records.count(file) == 1u);
  BOOST_TEST(records.count(dir) == 1u);
}

BOOST_AUTO_TEST_CASE(HandleMap_values_by_id) {
  using namespace fsdb;
  Database db;
  Directory const a = db.add_directory(db.root(), RecordProperties("a"));
  Directory const b = db.add_directory(a, RecordProperties("b"));
  File const f = db.add_file(b, RecordProperties("f"));

  DirectoryMap<int> depths(db, -1);
  FileMap<char> marked(db);
  BOOST_TEST(depths[db.root()] == -1);
  depths[a] = 0;
  depths[b] = 1;
  marked[f] = 1;
  BOOST_TEST(depths[a] == 0);
  BOOST_TEST(depths[b] == 1);
  BOOST_TEST(marked[f] == 1);
  BOOST_TEST(depths.covers(b));

  // Records added afterwards aren't covered.
  Directory c = db.add_directory(db.root(), RecordProperties("c"));
  BOOST_TEST(!depths.covers(c));
}
