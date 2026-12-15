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

#include <iterator>
#include <ranges>
#include <type_traits>
#include <vector>

#include "fsdb/Columns.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/RecordAttribute.hpp"

using fsdb::Columns;
using fsdb::RecordAttribute;

namespace {
std::vector<RecordAttribute> attributes(Columns columns) {
  return {columns.begin(), columns.end()};
}
} // namespace

BOOST_AUTO_TEST_SUITE(ColumnsSet)

BOOST_AUTO_TEST_CASE(Columns_constants_are_distinct_and_make_all) {
  BOOST_TEST(Columns().empty());
  BOOST_TEST(Columns::None.empty());
  BOOST_TEST(Columns::All.has_size());
  BOOST_TEST(Columns::All.has_created());
  BOOST_TEST(Columns::All.has_accessed());
  BOOST_TEST(Columns::All.has_modified());
  BOOST_TEST(Columns::Size.has_size());
  BOOST_TEST(!Columns::Size.has_modified());
  BOOST_TEST((Columns::Size & Columns::ModifiedDate).empty());
}

BOOST_AUTO_TEST_CASE(Columns_of_attributes) {
  BOOST_TEST((Columns::of(RecordAttribute::Size) == Columns::Size));
  BOOST_TEST((Columns::of(RecordAttribute::CreatedDate) == Columns::CreatedDate));
  BOOST_TEST((Columns::of(RecordAttribute::AccessedDate) == Columns::AccessedDate));
  BOOST_TEST((Columns::of(RecordAttribute::ModifiedDate) == Columns::ModifiedDate));
  // Always stored, so not optional columns.
  BOOST_TEST(Columns::of(RecordAttribute::Name).empty());
  BOOST_TEST(Columns::of(RecordAttribute::Path).empty());
  BOOST_TEST(Columns::of(RecordAttribute::None).empty());
  BOOST_TEST(Columns::All.has(RecordAttribute::Size));
  BOOST_TEST(!Columns::All.has(RecordAttribute::Name));
}

BOOST_AUTO_TEST_CASE(Columns_set_operations) {
  Columns const a = Columns::Size | Columns::ModifiedDate;
  Columns const b = Columns::ModifiedDate | Columns::AccessedDate;
  BOOST_TEST(
      ((a | b) == (Columns::Size | Columns::ModifiedDate | Columns::AccessedDate)));
  BOOST_TEST(((a & b) == Columns::ModifiedDate));
  BOOST_TEST(((a - b) == Columns::Size));
  BOOST_TEST(a.contains(Columns::Size));
  BOOST_TEST(!a.contains(b));
  BOOST_TEST(a.contains(Columns::None));

  Columns c = a;
  c.set(Columns::CreatedDate, true).set(Columns::Size, false);
  BOOST_TEST((c == (Columns::CreatedDate | Columns::ModifiedDate)));
  c -= Columns::All;
  BOOST_TEST(c.empty());
}

BOOST_AUTO_TEST_CASE(Columns_iterate_as_attributes) {
  BOOST_TEST(attributes(Columns()).empty());
  BOOST_TEST(
      (attributes(Columns::ModifiedDate | Columns::Size) ==
       std::vector{RecordAttribute::Size, RecordAttribute::ModifiedDate}));
  BOOST_TEST(attributes(Columns::All).size() == 4u);
}

BOOST_AUTO_TEST_CASE(Columns_iterate_backwards) {
  static_assert(std::bidirectional_iterator<Columns::iterator>);
  static_assert(std::is_same_v<
                std::iterator_traits<Columns::iterator>::iterator_category,
                std::bidirectional_iterator_tag>);
  static_assert(std::ranges::bidirectional_range<Columns>);

  Columns const columns = Columns::Size | Columns::AccessedDate |
                          Columns::ModifiedDate;
  std::vector<RecordAttribute> backwards;
  for(RecordAttribute const a : std::views::reverse(columns)) {
    backwards.push_back(a);
  }
  BOOST_TEST(
      (backwards == std::vector{
                        RecordAttribute::ModifiedDate,
                        RecordAttribute::AccessedDate,
                        RecordAttribute::Size}));

  // Postfix operators come from iterator_interface.
  auto it = columns.end();
  BOOST_TEST((*(--it) == RecordAttribute::ModifiedDate));
  BOOST_TEST((*(it--) == RecordAttribute::ModifiedDate));
  BOOST_TEST((*it == RecordAttribute::AccessedDate));
  BOOST_TEST((*(it++) == RecordAttribute::AccessedDate));
  BOOST_TEST((*it == RecordAttribute::ModifiedDate));
  BOOST_TEST((std::ranges::distance(columns) == 3));

  // A set with only the last column.
  Columns const last = Columns::ModifiedDate;
  BOOST_TEST((*std::prev(last.end()) == RecordAttribute::ModifiedDate));
  BOOST_TEST((std::prev(last.end()) == last.begin()));
}

BOOST_AUTO_TEST_CASE(Columns_of_a_database) {
  fsdb::Database db(
      fsdb::DatabaseCreationInfo()
          .file_columns(Columns::Size | Columns::CreatedDate)
          .directory_columns(Columns::CreatedDate));
  BOOST_TEST((db.file_columns() == (Columns::Size | Columns::CreatedDate)));
  BOOST_TEST((db.directory_columns() == Columns::CreatedDate));
  BOOST_TEST(((db.file_columns() & db.directory_columns()) == Columns::CreatedDate));

  // Columns the table doesn't have are left out.
  db.remove_file_columns(Columns::All - Columns::Size);
  db.remove_directory_columns(Columns::All);
  BOOST_TEST((db.file_columns() == Columns::Size));
  BOOST_TEST(db.directory_columns().empty());
}

BOOST_AUTO_TEST_CASE(Columns_creation_info_drops_ordinals_without_columns) {
  auto const info = fsdb::DatabaseCreationInfo()
                        .track_size_ordinal(true)
                        .track_modified_ordinal(true)
                        .directory_columns(Columns::Size);
  // The size ordinal only needs file sizes; a date's needs both tables.
  BOOST_TEST(info.track_size_ordinal());
  BOOST_TEST(!info.track_modified_ordinal());
  BOOST_TEST(info.file_columns().has_modified());

  auto const without_sizes =
      fsdb::DatabaseCreationInfo().track_size_ordinal(true).file_columns(
          Columns::None);
  BOOST_TEST(!without_sizes.track_size_ordinal());
}

BOOST_AUTO_TEST_SUITE_END()
