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
#define BOOST_TEST_TOOLS_UNDER_DEBUGGER 1
#include <algorithm>
#include <boost/filesystem/path.hpp>
#include <boost/test/unit_test.hpp>
#include <ctime>
#include <functional>
#include <vector>

#include "DatabaseGenerator.hpp"
#include "RecordCompare.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Path.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/RecordMatch.hpp"

BOOST_AUTO_TEST_CASE(RecordCompare_paths) {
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
  Directory const b2 = db.add_directory(a, RecordProperties("b2"));
  Directory const b1 = db.add_directory(a, RecordProperties("b1"));
  Directory const c4 = db.add_directory(b1, RecordProperties("c4"));
  Directory const c2 = db.add_directory(b1, RecordProperties("c2"));
  Directory const c3 = db.add_directory(b2, RecordProperties("c3"));
  Directory const c1 = db.add_directory(b1, RecordProperties("c1"));
  Directory const B2 = db.add_directory(a, RecordProperties("B2"));
  Directory const B1 = db.add_directory(a, RecordProperties("B1"));
  Directory const C4 = db.add_directory(B1, RecordProperties("C4"));
  Directory const C2 = db.add_directory(B1, RecordProperties("C2"));
  Directory const C3 = db.add_directory(B2, RecordProperties("C3"));
  Directory const C1 = db.add_directory(B1, RecordProperties("C1"));
  db.add_file(c2, RecordProperties("f4"));
  db.add_file(c1, RecordProperties("f2"));
  db.add_file(c2, RecordProperties("f3"));
  db.add_file(c4, RecordProperties("f8"));
  db.add_file(c1, RecordProperties("f1"));
  db.add_file(c4, RecordProperties("f7"));
  db.add_file(c3, RecordProperties("f6"));
  db.add_file(c3, RecordProperties("f5"));
  db.add_file(C2, RecordProperties("F4"));
  db.add_file(C1, RecordProperties("F2"));
  db.add_file(C2, RecordProperties("F3"));
  db.add_file(C4, RecordProperties("F8"));
  db.add_file(C1, RecordProperties("F1"));
  db.add_file(C4, RecordProperties("F7"));
  db.add_file(C3, RecordProperties("F6"));
  db.add_file(C3, RecordProperties("F5"));
  // ' ' and '.' are before '/', so comparing whole paths as strings would
  // put "a b/f9" before "a/b1" and "a.txt" before "a/b1".
  Directory const a_space = db.add_directory(root, RecordProperties("a b"));
  db.add_file(a_space, RecordProperties("f9"));
  db.add_file(root, RecordProperties("a.txt"));

  // Paths compare name by name, by their bytes, with a directory before what
  // it contains, which is how sequences of names compare.
  auto const names_less = [](Path const& x, Path const& y) {
    return std::ranges::lexicographical_compare(
        x,
        y,
        std::less<>(),
        &PathView::string_view,
        &PathView::string_view);
  };
  RecordComparePath const path_less(db);
  for(Record const a_rec : db.records()) {
    Path const pa = a_rec.path(db);
    for(Record b_rec : db.records()) {
      Path const pb = b_rec.path(db);
      BOOST_TEST(path_less(a_rec, b_rec) == names_less(pa, pb), pa << " < " << pb);
    }
  }
}

BOOST_AUTO_TEST_CASE(RecordCompare_name_folds_only_ascii_letters) {
  using namespace fsdb;
  Database db;
  Directory const root = db.add_directory(db.root(), RecordProperties("root"));
  File const a_lower = db.add_file(root, RecordProperties("a"));
  File const a_upper = db.add_file(root, RecordProperties("A"));
  File const bracket = db.add_file(root, RecordProperties("["));
  File const brace = db.add_file(root, RecordProperties("{"));
  File const underscore = db.add_file(root, RecordProperties("_"));
  File const accented = db.add_file(root, RecordProperties("\xC3\xA9"));
  File const high = db.add_file(root, RecordProperties("\x80"));
  auto const rec = [](File id) -> Record { return id; };

  RecordCompareName const compare(db);
  BOOST_TEST(
      (compare.compare(rec(a_lower), rec(a_upper)) == RecordOrdering::equivalent));
  BOOST_TEST((compare.compare(rec(bracket), rec(brace)) == RecordOrdering::less));
  // Letters fold to upper case, so '_' is after them.
  BOOST_TEST(compare(rec(a_lower), rec(underscore)));
  BOOST_TEST(compare(rec(underscore), rec(brace)));
  // Bytes from 0x80 up are after ASCII whether or not char is signed.
  BOOST_TEST(compare(rec(brace), rec(high)));
  BOOST_TEST(compare(rec(high), rec(accented)));
  BOOST_TEST(!compare(rec(accented), rec(a_upper)));
}
