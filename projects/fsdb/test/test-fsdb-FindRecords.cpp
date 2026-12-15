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
#include <boost/preprocessor/comparison/not_equal.hpp>
#include <boost/preprocessor/control/iif.hpp>
#include <boost/preprocessor/logical/bool.hpp>
#include <boost/preprocessor/logical/compl.hpp>
#include <boost/smart_ptr/make_shared.hpp>
#include <boost/smart_ptr/shared_ptr.hpp>
#include <boost/test/data/monomorphic.hpp>
#include <boost/test/data/test_case.hpp>
#include <boost/test/unit_test.hpp>
#include <boost/utility/string_view.hpp>
#include <iterator>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "DatabaseGenerator.hpp"
#include "RecordCompare.hpp"
#include "fsdb/Algorithm.hpp"
#include "fsdb/Config.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Path.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/RecordMatch.hpp"

std::vector<boost::shared_ptr<fsdb::Database>> database_set() {
  std::vector<boost::shared_ptr<fsdb::Database>> ret;
  DatabaseGenerator builder;
  ret.push_back(
      boost::make_shared<fsdb::Database>( //
          builder.build_recursive(3, 3)));
  ret.push_back(
      boost::make_shared<fsdb::Database>(
          builder.build_recursive_with_ordinals(3, 3)));
  return ret;
}

BOOST_AUTO_TEST_SUITE(FindRecords)

BOOST_AUTO_TEST_CASE(FindRecords_find_files) {
  using namespace fsdb;
  Database db;
  Directory const root = db.add_directory(
      db.root(),
      RecordProperties("root")
          .size(0)
          .accessed(std::time(nullptr))
          .created(std::time(nullptr))
          .modified(std::time(nullptr)));
  db.add_file(root, RecordProperties("a"));
  db.add_file(root, RecordProperties("b"));
  db.add_file(root, RecordProperties("c"));
  std::vector<File> found;
  find_files(db, MatchName("a"), std::back_inserter(found));
  BOOST_TEST(found.size() == 1);
  BOOST_TEST(found.front().name(db) == "a");
  found.clear();
  find_files(db, MatchName("b"), std::back_inserter(found));
  BOOST_TEST(found.size() == 1);
  BOOST_TEST(found.front().name(db) == "b");
  found.clear();
  find_files(db, MatchName("c"), std::back_inserter(found));
  BOOST_TEST(found.size() == 1);
  BOOST_TEST(found.front().name(db) == "c");
  found.clear();
}

BOOST_AUTO_TEST_CASE(Database_find_files_compound) {
  using namespace fsdb;
  Database db;
  Directory const root = db.add_directory(
      db.root(),
      RecordProperties("root")
          .size(0)
          .accessed(std::time(nullptr))
          .created(std::time(nullptr))
          .modified(std::time(nullptr)));
  db.add_file(root, RecordProperties("ac"));
  db.add_file(root, RecordProperties("ba"));
  db.add_file(root, RecordProperties("bc"));
  db.add_file(root, RecordProperties("ca"));
  std::vector<File> found;
  find_files(db, MatchAllNames({"a", "c"}), std::back_inserter(found));
  BOOST_TEST(found.size() == 2);
  BOOST_TEST(found[0].name(db) == "ac");
  BOOST_TEST(found[1].name(db) == "ca");
  found.clear();
  find_files(db, MatchName("b"), std::back_inserter(found));
  BOOST_TEST(found.size() == 2);
  BOOST_TEST(found[0].name(db) == "ba");
  BOOST_TEST(found[1].name(db) == "bc");
}

BOOST_AUTO_TEST_CASE(Database_find_files_no_case) {
  using namespace fsdb;
  Database db;
  Directory const root = db.add_directory(db.root(), RecordProperties("root"));
  db.add_file(root, RecordProperties("ReadMe.txt"));
  db.add_file(root, RecordProperties("a[1]"));
  db.add_file(root, RecordProperties("a{1}"));
  db.add_file(root, RecordProperties("a@b"));
  db.add_file(root, RecordProperties("a`b"));
  db.add_file(root, RecordProperties("\xC3\xA9t\xC3\xA9"));
  auto const find = [&](StringView term) {
    std::vector<File> found;
    find_files(db, MatchNameNoCase(term), std::back_inserter(found));
    std::vector<std::string> names;
    names.reserve(found.size());
    for(auto&& f : found) {
      names.emplace_back(f.name(db));
    }
    return names;
  };

  BOOST_TEST(find("README") == std::vector<std::string>{"ReadMe.txt"});
  // Only letters differ by case, so punctuation that differs from another
  // character by 0x20 only matches itself.
  BOOST_TEST(find("[1]") == std::vector<std::string>{"a[1]"});
  BOOST_TEST(find("{1}") == std::vector<std::string>{"a{1}"});
  BOOST_TEST(find("A@") == std::vector<std::string>{"a@b"});
  BOOST_TEST(find("A`") == std::vector<std::string>{"a`b"});
  // Bytes outside ASCII are matched exactly.
  BOOST_TEST(find("\xC3\xA9T") == std::vector<std::string>{"\xC3\xA9t\xC3\xA9"});
  BOOST_TEST(find("\xE3\xA9").empty());
}

// contains_folded checks eight positions at a time and the rest one at a
// time, so this covers names and terms of every length either side of that.
// The characters include those either side of each letter range, and bytes
// with the high bit set whose low bits are letters.
BOOST_AUTO_TEST_CASE(contains_folded_agrees_with_reference) {
  static constexpr std::string_view kChars =
      "aAzZmM@[`{09_.\x80\xC1\xE1\xDA\xFA\xFF";
  std::mt19937 rng(11);
  std::uniform_int_distribution<std::size_t> character(0, kChars.size() - 1);
  auto const random_string = [&](std::size_t length) {
    std::string s;
    for(std::size_t i = 0; i < length; ++i) {
      s.push_back(kChars[character(rng)]);
    }
    return s;
  };
  auto const reference = [](fsdb::StringView name, fsdb::StringView term) {
    std::string folded_name;
    for(char c : name) {
      folded_name.push_back(static_cast<char>(fsdb::detail::fold_case(c)));
    }
    return folded_name.find(fsdb::detail::fold_case(term)) != std::string::npos;
  };

  std::size_t matches = 0;
  for(std::size_t name_length = 0; name_length <= 40; ++name_length) {
    for(std::size_t term_length = 0; term_length <= 12; ++term_length) {
      for(int i = 0; i < 200; ++i) {
        std::string const name = random_string(name_length);
        std::string term = random_string(term_length);
        // Random terms rarely match, so half are taken from the name with
        // their case changed.
        if(i % 2 && term_length <= name_length) {
          std::size_t const at = rng() % (name_length - term_length + 1);
          term = name.substr(at, term_length);
          for(char& c : term) {
            if(rng() % 2 && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) {
              c = static_cast<char>(c ^ 0x20);
            }
          }
        }
        bool const expected = reference(name, term);
        matches += expected;
        if(fsdb::detail::contains_folded(name, fsdb::detail::fold_case(term)) !=
           expected) {
          BOOST_ERROR("name \"" << name << "\" term \"" << term << "\"");
        }
      }
    }
  }
  // Make sure both outcomes were tested plenty.
  BOOST_TEST(matches > 10000);
}

BOOST_AUTO_TEST_CASE(Database_find_directories) {
  using namespace fsdb;
  Database db;
  Directory const root = db.add_directory(
      db.root(),
      RecordProperties("root")
          .size(0)
          .accessed(std::time(nullptr))
          .created(std::time(nullptr))
          .modified(std::time(nullptr)));
  db.add_directory(root, RecordProperties("a"));
  db.add_directory(root, RecordProperties("b"));
  db.add_directory(root, RecordProperties("c"));
  std::vector<Directory> found;
  find_directories(db, MatchName("a"), std::back_inserter(found));
  BOOST_TEST(found.size() == 1);
  BOOST_TEST(found.front().name(db) == "a");
  found.clear();
  find_directories(db, MatchName("b"), std::back_inserter(found));
  BOOST_TEST(found.size() == 1);
  BOOST_TEST(found.front().name(db) == "b");
  found.clear();
  find_directories(db, MatchName("c"), std::back_inserter(found));
  BOOST_TEST(found.size() == 1);
  BOOST_TEST(found.front().name(db) == "c");
  found.clear();
}

BOOST_AUTO_TEST_CASE(Database_find_directories_compound) {
  using namespace fsdb;
  Database db;
  Directory const root = db.add_directory(
      db.root(),
      RecordProperties("root")
          .size(0)
          .accessed(std::time(nullptr))
          .created(std::time(nullptr))
          .modified(std::time(nullptr)));
  db.add_directory(root, RecordProperties("ac"));
  db.add_directory(root, RecordProperties("ba"));
  db.add_directory(root, RecordProperties("bc"));
  db.add_directory(root, RecordProperties("ca"));
  std::vector<Directory> found;
  find_directories(db, MatchAllNames({"a", "c"}), std::back_inserter(found));
  BOOST_TEST(found.size() == 2);
  BOOST_TEST(found[0].name(db) == "ac");
  BOOST_TEST(found[1].name(db) == "ca");
  found.clear();
  find_directories(db, MatchName("b"), std::back_inserter(found));
  BOOST_TEST(found.size() == 2);
  BOOST_TEST(found[0].name(db) == "ba");
  BOOST_TEST(found[1].name(db) == "bc");
}

BOOST_AUTO_TEST_CASE(Database_find_paths) {
  using namespace fsdb;
  Database db;
  Directory const root = db.add_directory(
      db.root(),
      RecordProperties("root")
          .size(0)
          .accessed(std::time(nullptr))
          .created(std::time(nullptr))
          .modified(std::time(nullptr)));
  Directory const a = db.add_directory(root, RecordProperties("a"));
  Directory const b1 = db.add_directory(a, RecordProperties("b1"));
  Directory const b2 = db.add_directory(a, RecordProperties("b2"));
  Directory const c1 = db.add_directory(b1, RecordProperties("c1"));
  Directory const c2 = db.add_directory(b1, RecordProperties("c2"));
  Directory const c3 = db.add_directory(b2, RecordProperties("c3"));
  Directory const c4 = db.add_directory(b1, RecordProperties("c4"));
  db.add_file(c1, RecordProperties("f1"));
  db.add_file(c1, RecordProperties("f2"));
  db.add_file(c2, RecordProperties("f3"));
  db.add_file(c2, RecordProperties("f4"));
  db.add_file(c3, RecordProperties("f5"));
  db.add_file(c3, RecordProperties("f6"));
  db.add_file(c4, RecordProperties("f7"));
  db.add_file(c4, RecordProperties("f8"));
  std::vector<File> found_files;
  std::vector<Directory> found_dirs;
  find_paths(
      db,
      db.records(),
      MatchScalar<MatchName>("c1"),
      std::back_inserter(found_files),
      std::back_inserter(found_dirs));
  BOOST_TEST(found_files.size() == 2);
  BOOST_TEST(found_files[0].name(db) == "f1");
  BOOST_TEST(found_files[1].name(db) == "f2");
  BOOST_TEST(found_dirs.size() == 1);
  BOOST_TEST(found_dirs[0].name(db) == "c1");
  found_files.clear();
  found_dirs.clear();
  find_paths(
      db,
      db.records(),
      MatchScalar<MatchName>("f"),
      std::back_inserter(found_files),
      std::back_inserter(found_dirs));
  BOOST_TEST(found_files.size() == 8);

  found_files.clear();
  found_dirs.clear();
  find_paths(
      db,
      db.records(),
      MatchScalar<MatchName>("3"),
      std::back_inserter(found_files),
      std::back_inserter(found_dirs));
  BOOST_TEST(found_files.size() == 3);
  BOOST_TEST(found_files[0].name(db) == "f3");
  BOOST_TEST(found_files[1].name(db) == "f5");
  BOOST_TEST(found_files[2].name(db) == "f6");
  BOOST_TEST(found_dirs.size() == 1);
  BOOST_TEST(found_dirs[0].name(db) == "c3");

  found_files.clear();
  found_dirs.clear();
  find_paths(
      db,
      db.records(),
      MatchScalar<MatchName>("a"),
      std::back_inserter(found_files),
      std::back_inserter(found_dirs));
  BOOST_TEST(found_files.size() == 8);
  BOOST_TEST(found_dirs.size() == 7);

  found_files.clear();
  found_dirs.clear();
  find_paths(
      db,
      db.records(),
      MatchScalar<MatchName>("b1"),
      std::back_inserter(found_files),
      std::back_inserter(found_dirs));
  BOOST_TEST(found_files.size() == 6);
  BOOST_TEST(found_dirs.size() == 4);
}

BOOST_DATA_TEST_CASE(
    Database_construct_path,
    boost::unit_test::data::make(database_set())) {
  using namespace fsdb;
  auto&& db = *sample;
  std::vector<Record> found;
  find_files(db, MatchName("abcfb"), std::back_inserter(found));
  BOOST_TEST(found.size() == 1);
  fsdb::Path found_path = Record(found.front()).path(db);
  fsdb::Path expected_path = "root";
  expected_path /= "a";
  expected_path /= "ab";
  expected_path /= "abc";
  expected_path /= "abcfb";
  BOOST_TEST(found_path == expected_path);

  found.clear();
  find_directories(db, MatchName("acb"), std::back_inserter(found));
  BOOST_TEST(found.size() == 1);
  found_path = Record(found.front()).path(db);
  expected_path = "root";
  expected_path /= "a";
  expected_path /= "ac";
  expected_path /= "acb";
  BOOST_TEST(found_path == expected_path);

  found.clear();
  find_directories(db, MatchName("ac"), std::back_inserter(found));
  BOOST_TEST(found.size() == 7); // ac, aac, bac, cac, aca, acb, acc
}

BOOST_DATA_TEST_CASE(
    Database_get_descendants,
    boost::unit_test::data::make(database_set())) {
  using namespace fsdb;
  auto&& db = *sample;
  std::vector<Directory> found;
  find_directories(db, MatchName("bbb"), std::back_inserter(found));
  BOOST_TEST(found.size() == 1);
  auto&& bbb = found.front();
  auto const bbb_descendants = descendants(db, bbb);
  std::vector<Record> found_descendants(
      bbb_descendants.begin(),
      bbb_descendants.end());
  BOOST_TEST(found_descendants.size() == 3);
  std::ranges::sort(found_descendants, fsdb::RecordCompareName(db));
  BOOST_TEST(found_descendants[0].name(db) == "bbbfa");
  BOOST_TEST(found_descendants[1].name(db) == "bbbfb");
  BOOST_TEST(found_descendants[2].name(db) == "bbbfc");

  auto&& bb = found.front().parent(db);
  auto const bb_descendants = descendants(db, bb);
  found_descendants.assign(bb_descendants.begin(), bb_descendants.end());
  BOOST_TEST(found_descendants.size() == 12);
  std::ranges::sort(found_descendants, fsdb::RecordCompareName(db));
  BOOST_TEST(found_descendants[0].name(db) == "bba");
  BOOST_TEST(found_descendants[1].name(db) == "bbafa");
  BOOST_TEST(found_descendants[2].name(db) == "bbafb");
  BOOST_TEST(found_descendants[3].name(db) == "bbafc");
  BOOST_TEST(found_descendants[4].name(db) == "bbb");
  BOOST_TEST(found_descendants[5].name(db) == "bbbfa");
  BOOST_TEST(found_descendants[6].name(db) == "bbbfb");
  BOOST_TEST(found_descendants[7].name(db) == "bbbfc");
  BOOST_TEST(found_descendants[8].name(db) == "bbc");
  BOOST_TEST(found_descendants[9].name(db) == "bbcfa");
  BOOST_TEST(found_descendants[10].name(db) == "bbcfb");
  BOOST_TEST(found_descendants[11].name(db) == "bbcfc");
}

BOOST_DATA_TEST_CASE(
    Database_get_children,
    boost::unit_test::data::make(database_set())) {
  using namespace fsdb;
  auto&& db = *sample;

  // The root's children can be found too.
  auto const root_children = fsdb::children(db, db.root());
  BOOST_TEST(!root_children.empty());

  std::vector<Directory> found;
  find_directories(db, MatchName("bbb"), std::back_inserter(found));
  BOOST_TEST(found.size() == 1);
  auto&& bb = found.front().parent(db);
  auto const bb_children = fsdb::children(db, bb);
  std::vector<Record> found_children(bb_children.begin(), bb_children.end());
  BOOST_TEST(found_children.size() == 3);
  std::ranges::sort(found_children, fsdb::RecordCompareName(db));
  BOOST_TEST(found_children[0].name(db) == "bba");
  BOOST_TEST(found_children[1].name(db) == "bbb");
  BOOST_TEST(found_children[2].name(db) == "bbc");

  auto const bbb_children = fsdb::children(db, found_children[1].as_directory());
  found_children.insert(
      found_children.end(),
      bbb_children.begin(),
      bbb_children.end());

  BOOST_TEST(found_children.size() == 6);
  std::ranges::sort(found_children, fsdb::RecordCompareName(db));
  BOOST_TEST(found_children[2].name(db) == "bbbfa");
  BOOST_TEST(found_children[3].name(db) == "bbbfb");
  BOOST_TEST(found_children[4].name(db) == "bbbfc");
}

BOOST_AUTO_TEST_SUITE_END()