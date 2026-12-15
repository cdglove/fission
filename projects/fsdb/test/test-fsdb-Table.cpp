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

#include <cstdint>
#include <string>
#include <vector>

#include "Access.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/detail/Table.hpp"

namespace {
fsdb::Directory parent() {
  // Tables don't check parents, so any directory will do.
  return fsdb::detail::Access::directory(1);
}

fsdb::Columns with_size() {
  return fsdb::Columns::Size;
}
} // namespace

BOOST_AUTO_TEST_CASE(Table_insert_starts_after_reserved_slots) {
  using namespace fsdb;
  detail::TableMemory const memory;
  detail::NamePool names;
  detail::Table table(memory.files(), names, Columns(), 2);
  BOOST_TEST(table.size() == 0u);
  BOOST_TEST(!table.live(0));
  BOOST_TEST(!table.live(1));

  std::uint32_t a = table.insert(parent(), RecordProperties("a"));
  std::uint32_t b = table.insert(parent(), RecordProperties("b"));
  BOOST_TEST(a == 2u);
  BOOST_TEST(b == 3u);
  BOOST_TEST(table.size() == 2u);
  BOOST_TEST(table.name(a) == "a");
  BOOST_TEST(table.name(b) == "b");
  BOOST_TEST((table.parent(a) == parent()));
}

BOOST_AUTO_TEST_CASE(Table_erase_frees_the_slot_for_reuse) {
  using namespace fsdb;
  detail::TableMemory const memory;
  detail::NamePool names;
  detail::Table table(memory.files(), names, with_size(), 1);
  std::uint32_t a = table.insert(parent(), RecordProperties("a").size(1));
  std::uint32_t b = table.insert(parent(), RecordProperties("b").size(2));
  std::uint32_t c = table.insert(parent(), RecordProperties("c").size(3));

  table.erase(b);
  BOOST_TEST(!table.live(b));
  BOOST_TEST(table.live(a));
  BOOST_TEST(table.live(c));
  BOOST_TEST(table.size() == 2u);
  BOOST_TEST(table.free_count() == 1u);
  // The others keep their slots.
  BOOST_TEST(table.name(a) == "a");
  BOOST_TEST(table.name(c) == "c");

  std::uint32_t d = table.insert(parent(), RecordProperties("d").size(4));
  BOOST_TEST(d == b);
  BOOST_TEST(table.free_count() == 0u);
  BOOST_TEST(table.name(d) == "d");
  BOOST_TEST(table.size(d) == 4u);
}

BOOST_AUTO_TEST_CASE(Table_erase_at_the_end_shrinks) {
  using namespace fsdb;
  detail::TableMemory const memory;
  detail::NamePool names;
  detail::Table table(memory.files(), names, with_size(), 1);
  std::uint32_t a = table.insert(parent(), RecordProperties("a").size(1));
  std::uint32_t b = table.insert(parent(), RecordProperties("b").size(2));
  std::uint32_t c = table.insert(parent(), RecordProperties("c").size(3));

  table.erase(b);
  table.erase(c);
  // c was last, and b is free behind it, so both go.
  BOOST_TEST(table.end_slot() == a + 1);
  BOOST_TEST(table.free_count() == 0u);
  BOOST_TEST(table.insert(parent(), RecordProperties("e").size(5)) == a + 1);
}

BOOST_AUTO_TEST_CASE(Table_compact_keeps_order) {
  using namespace fsdb;
  detail::TableMemory const memory;
  detail::NamePool names;
  detail::Table table(memory.files(), names, with_size(), 2);
  std::vector<std::uint32_t> slots;
  for(int i = 0; i < 6; ++i) {
    std::string const name(1, static_cast<char>('a' + i));
    slots.push_back(table.insert(parent(), RecordProperties(name).size(i)));
  }
  table.erase(slots[1]);
  table.erase(slots[3]);

  std::vector<std::uint32_t> to = table.compact();
  BOOST_TEST(to.size() == 8u);
  BOOST_TEST(to[0] == 0u);
  BOOST_TEST(to[1] == 1u);
  BOOST_TEST(to[slots[1]] == 0u);
  BOOST_TEST(to[slots[3]] == 0u);
  BOOST_TEST(table.free_count() == 0u);
  BOOST_TEST(table.size() == 4u);
  BOOST_TEST(table.end_slot() == 6u);

  std::uint32_t previous = 0;
  for(int i : {0, 2, 4, 5}) {
    std::uint32_t slot = to[slots[i]];
    BOOST_TEST(slot > previous);
    previous = slot;
    std::string const name(1, static_cast<char>('a' + i));
    BOOST_TEST(table.name(slot) == name);
    BOOST_TEST(table.size(slot) == std::uint64_t(i));
  }
}

BOOST_AUTO_TEST_CASE(Table_computed_sizes_can_be_left_out) {
  using namespace fsdb;
  detail::TableMemory const memory;
  detail::NamePool names;
  detail::Table table(memory.files(), names, with_size(), 2, detail::Table::Sizes::Computed);
  std::uint32_t a = table.insert(parent(), RecordProperties("a"));
  std::uint32_t b = table.insert(parent(), RecordProperties("b").size(5));
  BOOST_TEST(table.size(a) == 0u);
  BOOST_TEST(table.size(b) == 5u);
}

// The directory rows are the directory bit's distance after the file rows,
// so a Record's raw id indexes either, and growing doesn't move them.
BOOST_AUTO_TEST_CASE(TableMemory_rows_stay_at_fixed_offsets) {
  using namespace fsdb;
  detail::TableMemory const memory;
  detail::NamePool names;
  detail::Table files(memory.files(), names, with_size(), 1);
  detail::Table directories(memory.directories(), names, with_size(), 2);
  detail::Row const* const file_rows = files.rows();
  detail::Row const* const directory_rows = directories.rows();
  BOOST_TEST(
      directory_rows - file_rows ==
      static_cast<std::ptrdiff_t>(detail::TableMemory::kSlots));
  BOOST_TEST(
      directories.size_address(0) - files.size_address(0) ==
      static_cast<std::ptrdiff_t>(detail::TableMemory::kSlots));

  std::uint32_t last = 0;
  for(int i = 0; i < 200'000; ++i) {
    last = files.insert(parent(), RecordProperties("f").size(i));
    directories.insert(parent(), RecordProperties("d").size(i));
  }
  BOOST_TEST(files.rows() == file_rows);
  BOOST_TEST(directories.rows() == directory_rows);
  BOOST_TEST(names.name(file_rows[last].name) == "f");
  BOOST_TEST(
      names.name(file_rows[detail::TableMemory::kSlots + last].name) == "d");
  BOOST_TEST(files.size(last) == 199'999u);
}
