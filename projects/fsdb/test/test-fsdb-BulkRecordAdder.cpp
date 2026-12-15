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
#include <algorithm>
#include <boost/filesystem.hpp>
#include <boost/test/data/monomorphic.hpp>
#include <boost/test/data/test_case.hpp>
#include <boost/test/unit_test.hpp>
#include <ctime>
#include <string>
#include <vector>
#include "RecordCompare.hpp"
#include "fsdb/BulkRecordAdder.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Record.hpp"

#include "DatabaseGenerator.hpp"

BOOST_AUTO_TEST_CASE(BulkRecordAdder_add_files_unordered_with_name_ordinal) {
  using namespace fsdb;
  DatabaseCreationInfo info;
  info.track_name_ordinal(true);
  Database db(info);

  Directory const root = db.add_directory(
      db.root(),
      RecordProperties("root")
          .size(0)
          .accessed(std::time(nullptr))
          .created(std::time(nullptr))
          .modified(std::time(nullptr)));

  {
    auto adder = db.begin_bulk_add();
    adder.add_file_unordered(root, RecordProperties("c"));
    adder.add_file_unordered(root, RecordProperties("a"));
    adder.add_file_unordered(root, RecordProperties("b"));
    // adder destructor calls resolve()
  }

  auto const& names = db.ordinal(fsdb::RecordAttribute::Name);
  // root + a + b + c = 4
  BOOST_REQUIRE_EQUAL(names.size(), 4);

  auto it = names.begin();
  BOOST_TEST(it->name(db) == "a");
  ++it;
  BOOST_TEST(it->name(db) == "b");
  ++it;
  BOOST_TEST(it->name(db) == "c");
  ++it;
  BOOST_TEST(it->name(db) == "root");
}

BOOST_AUTO_TEST_CASE(BulkRecordAdder_add_directories_unordered_with_name_ordinal) {
  using namespace fsdb;
  DatabaseCreationInfo info;
  info.track_name_ordinal(true);
  Database db(info);

  Directory const root = db.add_directory(
      db.root(),
      RecordProperties("root")
          .size(0)
          .accessed(std::time(nullptr))
          .created(std::time(nullptr))
          .modified(std::time(nullptr)));

  {
    auto adder = db.begin_bulk_add();
    adder.add_directory_unordered(root, RecordProperties("z"));
    adder.add_directory_unordered(root, RecordProperties("x"));
    adder.add_directory_unordered(root, RecordProperties("y"));
  }

  auto const& names = db.ordinal(fsdb::RecordAttribute::Name);
  // root + x + y + z = 4
  BOOST_REQUIRE_EQUAL(names.size(), 4);

  auto it = names.begin();
  BOOST_TEST(it->name(db) == "root");
  ++it;
  BOOST_TEST(it->name(db) == "x");
  ++it;
  BOOST_TEST(it->name(db) == "y");
  ++it;
  BOOST_TEST(it->name(db) == "z");
}

BOOST_AUTO_TEST_CASE(BulkRecordAdder_skip_resolve) {
  using namespace fsdb;
  DatabaseCreationInfo info;
  info.track_name_ordinal(true);
  Database db(info);

  Directory const root = db.add_directory(
      db.root(),
      RecordProperties("root")
          .size(0)
          .accessed(std::time(nullptr))
          .created(std::time(nullptr))
          .modified(std::time(nullptr)));

  {
    auto adder = db.begin_bulk_add();
    adder.add_file_unordered(root, RecordProperties("newfile"));
    adder.skip_resolve(true);
  }

  // Since we skipped resolve, the new record is not in the ordinal yet.
  auto const& names = db.ordinal(fsdb::RecordAttribute::Name);
  BOOST_CHECK_EQUAL(names.size(), 1);
  BOOST_CHECK_EQUAL(names.begin()->name(db), "root");

  // We can manually regenerate to fix it
  db.generate_ordinal(fsdb::RecordAttribute::Name);
  BOOST_CHECK_EQUAL(db.ordinal(fsdb::RecordAttribute::Name).size(), 2);

  // Check that the file is indeed there
  auto it = db.ordinal(fsdb::RecordAttribute::Name).begin();
  BOOST_TEST(it->name(db) == "newfile");
  ++it;
  BOOST_TEST(it->name(db) == "root");
}

BOOST_AUTO_TEST_CASE(BulkRecordAdder_interleaved_addition) {
  using namespace fsdb;
  DatabaseCreationInfo info;
  info.track_name_ordinal(true);
  Database db(info);

  Directory const root = db.add_directory(
      db.root(),
      RecordProperties("root")
          .size(0)
          .accessed(std::time(nullptr))
          .created(std::time(nullptr))
          .modified(std::time(nullptr)));

  {
    auto adder = db.begin_bulk_add();
    adder.add_file_unordered(root, RecordProperties("f1"));
    adder.add_directory_unordered(root, RecordProperties("d1"));
    adder.add_file_unordered(root, RecordProperties("f2"));
    adder.add_directory_unordered(root, RecordProperties("d2"));
  }

  auto const& names = db.ordinal(fsdb::RecordAttribute::Name);
  BOOST_REQUIRE_EQUAL(names.size(), 5); // root + f1 + d1 + f2 + d2

  auto it = names.begin();
  BOOST_TEST(it->name(db) == "d1");
  ++it;
  BOOST_TEST(it->name(db) == "d2");
  ++it;
  BOOST_TEST(it->name(db) == "f1");
  ++it;
  BOOST_TEST(it->name(db) == "f2");
  ++it;
  BOOST_TEST(it->name(db) == "root");
}

BOOST_AUTO_TEST_CASE(BulkRecordAdder_parent_child_relationship) {
  using namespace fsdb;
  DatabaseCreationInfo info;
  info.track_name_ordinal(true);
  Database db(info);

  Directory const root = db.add_directory(
      db.root(),
      RecordProperties("root")
          .size(0)
          .accessed(std::time(nullptr))
          .created(std::time(nullptr))
          .modified(std::time(nullptr)));

  Directory sub;
  File file;
  {
    auto adder = db.begin_bulk_add();
    sub = adder.add_directory_unordered(root, RecordProperties("subdir"));
    file = adder.add_file_unordered(sub, RecordProperties("file"));
  }

  BOOST_CHECK(file.parent(db) == sub);
  BOOST_CHECK(sub.parent(db) == root);
}

BOOST_AUTO_TEST_CASE(BulkRecordAdder_empty) {
  using namespace fsdb;
  DatabaseCreationInfo info;
  info.track_name_ordinal(true);
  Database db(info);

  Directory const root = db.add_directory(
      db.root(),
      RecordProperties("root")
          .size(0)
          .accessed(std::time(nullptr))
          .created(std::time(nullptr))
          .modified(std::time(nullptr)));

  {
    auto adder = db.begin_bulk_add();
  }

  auto const& names = db.ordinal(fsdb::RecordAttribute::Name);
  BOOST_REQUIRE_EQUAL(names.size(), 1);
  BOOST_TEST(names.begin()->name(db) == "root");
}

BOOST_AUTO_TEST_CASE(BulkRecordAdder_many_records_reallocation) {
  using namespace fsdb;
  DatabaseCreationInfo info;
  info.track_name_ordinal(true);
  Database db(info);

  Directory const root = db.add_directory(
      db.root(),
      RecordProperties("root")
          .size(0)
          .accessed(std::time(nullptr))
          .created(std::time(nullptr))
          .modified(std::time(nullptr)));

  const int count = 2000;
  {
    auto adder = db.begin_bulk_add();
    for(int i = 0; i < count; ++i) {
      std::string const name = "file" + std::to_string(i);
      adder.add_file_unordered(root, RecordProperties(name));
    }
  }

  auto const& names = db.ordinal(fsdb::RecordAttribute::Name);
  BOOST_REQUIRE_EQUAL(names.size(), count + 1);
}

BOOST_AUTO_TEST_CASE(BulkRecordAdder_existing_database_name_ordinal) {
  using namespace fsdb;
  DatabaseCreationInfo info;
  info.track_name_ordinal(true);
  Database db(info);

  Directory const root = db.add_directory(
      db.root(),
      RecordProperties("root")
          .size(0)
          .accessed(std::time(nullptr))
          .created(std::time(nullptr))
          .modified(std::time(nullptr)));

  // Add some initial records normally
  db.add_file(root, RecordProperties("a_first"));
  db.add_file(root, RecordProperties("z_last"));
  db.add_file(root, RecordProperties("m_middle"));

  auto const& names_before = db.ordinal(fsdb::RecordAttribute::Name);
  BOOST_REQUIRE_EQUAL(names_before.size(), 4); // root + 3 files

  {
    auto adder = db.begin_bulk_add();
    adder.add_file_unordered(root, RecordProperties("b_second"));
    adder.add_file_unordered(root, RecordProperties("y_second_last"));
    adder.add_file_unordered(root, RecordProperties("n_after_middle"));
  }

  auto const& names = db.ordinal(fsdb::RecordAttribute::Name);
  BOOST_REQUIRE_EQUAL(names.size(), 7); // root + 3 initial + 3 bulk

  auto it = names.begin();
  BOOST_TEST(it->name(db) == "a_first");
  ++it;
  BOOST_TEST(it->name(db) == "b_second");
  ++it;
  BOOST_TEST(it->name(db) == "m_middle");
  ++it;
  BOOST_TEST(it->name(db) == "n_after_middle");
  ++it;
  BOOST_TEST(it->name(db) == "root");
  ++it;
  BOOST_TEST(it->name(db) == "y_second_last");
  ++it;
  BOOST_TEST(it->name(db) == "z_last");
}

BOOST_AUTO_TEST_CASE(BulkRecordAdder_all_ordinals) {
  using namespace fsdb;
  DatabaseCreationInfo info;
  info.track_name_ordinal(true)
      .track_size_ordinal(true)
      .track_created_ordinal(true)
      .track_accessed_ordinal(true)
      .track_modified_ordinal(true);

  Database db(info);

  Directory const root = db.add_directory(
      db.root(),
      RecordProperties("root").size(0).accessed(100).created(100).modified(100));
  {
    auto adder = db.begin_bulk_add();
    // f1: size 10, created 200
    adder.add_file_unordered(
        root,
        RecordProperties("f1").size(10).created(200).accessed(200).modified(200));
    // f2: size 5, created 300
    adder.add_file_unordered(
        root,
        RecordProperties("f2").size(5).created(300).accessed(300).modified(300));
    // f3: size 20, created 150
    adder.add_file_unordered(
        root,
        RecordProperties("f3").size(20).created(150).accessed(150).modified(150));
  }

  auto const& sizes = db.ordinal(fsdb::RecordAttribute::Size);
  BOOST_REQUIRE_EQUAL(sizes.size(), 4);
  auto it_size = sizes.begin();
  BOOST_TEST(it_size->name(db) == "root");
  ++it_size;
  BOOST_TEST(it_size->name(db) == "f2"); // 5
  ++it_size;
  BOOST_TEST(it_size->name(db) == "f1"); // 10
  ++it_size;
  BOOST_TEST(it_size->name(db) == "f3"); // 20

  auto const& created = db.ordinal(fsdb::RecordAttribute::CreatedDate);
  auto it_created = created.begin();
  BOOST_TEST(it_created->name(db) == "root");
  ++it_created;
  BOOST_TEST(it_created->name(db) == "f3");
  ++it_created;
  BOOST_TEST(it_created->name(db) == "f1");
  ++it_created;
  BOOST_TEST(it_created->name(db) == "f2");
}

BOOST_AUTO_TEST_CASE(BulkRecordAdder_path_ordinal) {
  using namespace fsdb;
  DatabaseCreationInfo info;
  info.track_name_ordinal(true); // Path ordinal is always tracked
  Database db(info);

  Directory const root = db.add_directory(
      db.root(),
      RecordProperties("root")
          .size(0)
          .accessed(std::time(nullptr))
          .created(std::time(nullptr))
          .modified(std::time(nullptr)));

  // Structure:
  // root
  //  |- a
  //      |- f1
  //  |- b
  //      |- f2

  {
    auto adder = db.begin_bulk_add();
    auto a = adder.add_directory_unordered(root, RecordProperties("a"));
    auto b = adder.add_directory_unordered(root, RecordProperties("b"));
    adder.add_file_unordered(a, RecordProperties("f1"));
    adder.add_file_unordered(b, RecordProperties("f2"));
  }

  auto const& paths = db.ordinal(fsdb::RecordAttribute::Path);
  // Expected order (depth first / lexicographical path):
  // root
  // root/a
  // root/a/f1
  // root/b
  // root/b/f2

  auto it = paths.begin();
  BOOST_TEST(it->name(db) == "root");
  ++it;
  BOOST_TEST(it->name(db) == "a");
  ++it;
  BOOST_TEST(it->name(db) == "f1");
  ++it;
  BOOST_TEST(it->name(db) == "b");
  ++it;
  BOOST_TEST(it->name(db) == "f2");
}

// Bulk adds to a database of about 20K records. The batch sizes are chosen so
// that resolve() inserts each record individually (3), and rebuilds the
// ordinals with new records far apart (1000) and close together (10000).
BOOST_DATA_TEST_CASE(
    BulkRecordAdder_batch_into_large_database,
    boost::unit_test::data::make({3, 1000, 10000}),
    batch_size) {
  using namespace fsdb;
  using std::ranges::is_sorted;
  DatabaseGenerator builder;
  Database db = builder.build_recursive_with_ordinals(5, 5);
  auto const size_before = db.ordinal(fsdb::RecordAttribute::Name).size();
  BOOST_REQUIRE_GT(size_before, 16000u);

  // Most new names sort immediately after an existing name, spread evenly
  // through the name ordinal, so that they land between distinct records
  // all the way through. Misplacing any of them breaks the ordering. '!'
  // sorts before every character in the existing names. A few new names sort
  // before or after everything.
  std::vector<std::string> existing_names;
  for(auto&& rec : db.ordinal(fsdb::RecordAttribute::Name)) {
    existing_names.emplace_back(rec.name(db));
  }
  std::vector<std::string> names;
  for(int i = 0; i < batch_size; ++i) {
    if(i % 10 == 0) {
      names.push_back("!" + std::to_string(i));
    }
    else if(i % 10 == 1) {
      names.push_back("~" + std::to_string(i));
    }
    else {
      names.push_back(
          existing_names[i * existing_names.size() / batch_size] + "!");
    }
  }

  Directory const root = *db.directories().begin();
  {
    auto adder = db.begin_bulk_add();
    for(int i = 0; i < batch_size; ++i) {
      adder.add_file_unordered(
          root,
          RecordProperties(names[i]).size(i).created(i).modified(i).accessed(i));
    }
  }

  auto const expected_size = size_before + batch_size;
  BOOST_TEST(db.ordinal(fsdb::RecordAttribute::Name).size() == expected_size);
  BOOST_TEST(db.ordinal(fsdb::RecordAttribute::Size).size() == expected_size);
  BOOST_TEST(db.ordinal(fsdb::RecordAttribute::CreatedDate).size() == expected_size);
  BOOST_TEST(
      db.ordinal(fsdb::RecordAttribute::AccessedDate).size() == expected_size);
  BOOST_TEST(
      db.ordinal(fsdb::RecordAttribute::ModifiedDate).size() == expected_size);
  BOOST_TEST(db.ordinal(fsdb::RecordAttribute::Path).size() == expected_size);

  BOOST_TEST(
      is_sorted(db.ordinal(fsdb::RecordAttribute::Name), RecordCompareName(db)));
  BOOST_TEST(
      is_sorted(db.ordinal(fsdb::RecordAttribute::Size), RecordCompareSize(db)));
  BOOST_TEST(is_sorted(
      db.ordinal(fsdb::RecordAttribute::CreatedDate),
      RecordCompareCreatedDate(db)));
  BOOST_TEST(is_sorted(
      db.ordinal(fsdb::RecordAttribute::AccessedDate),
      RecordCompareAccessedDate(db)));
  BOOST_TEST(is_sorted(
      db.ordinal(fsdb::RecordAttribute::ModifiedDate),
      RecordCompareModifiedDate(db)));
  BOOST_TEST(
      is_sorted(db.ordinal(fsdb::RecordAttribute::Path), RecordComparePath(db)));
}
