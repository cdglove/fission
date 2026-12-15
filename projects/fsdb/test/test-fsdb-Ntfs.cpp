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
#include <boost/test/unit_test.hpp>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "CollectsPath.hpp"
#include "fsdb/Algorithm.hpp"
#include "fsdb/BulkRecordAdder.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Path.hpp"
#include "fsdb/Record.hpp"
#include "ntfs/MftParser.hpp"
#include "win32/RecordCollectorMft.hpp"

namespace {

ntfs::MftRecord make_record(
    ntfs::MftRecordId id,
    ntfs::MftRecordId parent,
    std::string name,
    bool directory,
    std::uint64_t size = 0,
    bool is_link = false) {
  ntfs::MftRecord r;
  r.id = id;
  r.parent = parent;
  r.name = std::move(name);
  r.directory = directory;
  r.size = size;
  r.created = static_cast<std::time_t>(1000 + id);
  r.modified = static_cast<std::time_t>(2000 + id);
  r.accessed = static_cast<std::time_t>(3000 + id);
  r.is_link = is_link;
  return r;
}

fsdb::Database build_from_mft(
    std::vector<ntfs::MftRecord> const& records,
    std::vector<fsdb::Path> const& excluded = {}) {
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
  fsdb::BulkRecordAdder adder = db.begin_bulk_add();
  fsdb::Directory const root = adder.add_directory_unordered(
      db.root(),
      fsdb::RecordProperties("C:/").created(1005).modified(2005).accessed(3005).size(
          0));
  fsdb::populate_from_mft_records(
      adder,
      root,
      "C:/",
      records,
      fsdb::detail::Exclusions(std::span<fsdb::Path const>(excluded)));
  fsdb::compute_directory_sizes(db);
  adder.resolve();
  return db;
}

} // namespace

BOOST_AUTO_TEST_SUITE(NtfsMftCollector_Tests)

BOOST_AUTO_TEST_CASE(populates_out_of_order_hierarchy_and_computes_sizes) {
  // Child directories appear before their parents in MFT record order.
  std::vector<ntfs::MftRecord> records = {
      make_record(5, 5, ".", /*directory=*/true),
      make_record(0, 5, "$MFT", /*directory=*/false, 4096),
      make_record(11, 5, "$Extend", /*directory=*/true),
      make_record(25, 11, "$UsnJrnl", /*directory=*/false, 8192),
      make_record(40, 30, "nested", /*directory=*/true),
      make_record(30, 5, "Users", /*directory=*/true),
      make_record(50, 40, "report.txt", /*directory=*/false, 120),
      make_record(51, 30, "readme.md", /*directory=*/false, 30),
  };

  fsdb::Database const db = build_from_mft(records);

  // NTFS system metadata ($MFT, $Extend, $UsnJrnl) must not be collected.
  BOOST_CHECK(!db.find_file("C:/$MFT"));
  BOOST_CHECK(!db.find_directory("C:/$Extend"));
  BOOST_CHECK(!db.find_file("C:/$Extend/$UsnJrnl"));

  fsdb::Directory const root = db.find_directory("C:/");
  fsdb::Directory const users = db.find_directory("C:/Users");
  fsdb::Directory const nested = db.find_directory("C:/Users/nested");
  fsdb::File const report = db.find_file("C:/Users/nested/report.txt");
  fsdb::File const readme = db.find_file("C:/Users/readme.md");

  BOOST_REQUIRE(root);
  BOOST_REQUIRE(users);
  BOOST_REQUIRE(nested);
  BOOST_REQUIRE(report);
  BOOST_REQUIRE(readme);

  BOOST_CHECK_EQUAL(report.size(db), 120u);
  BOOST_CHECK_EQUAL(report.created(db), 1050);
  BOOST_CHECK_EQUAL(report.modified(db), 2050);
  BOOST_CHECK_EQUAL(report.accessed(db), 3050);

  BOOST_CHECK_EQUAL(nested.size(db), 120u);
  BOOST_CHECK_EQUAL(users.size(db), 150u);
  BOOST_CHECK_EQUAL(root.size(db), 150u);
}

BOOST_AUTO_TEST_CASE(skips_links_and_excluded_directories_and_keeps_hardlinks) {
  std::vector<ntfs::MftRecord> records = {
      make_record(5, 5, ".", /*directory=*/true),
      make_record(30, 5, "Users", /*directory=*/true),
      make_record(
          31,
          5,
          "Documents and Settings",
          /*directory=*/true,
          0,
          /*is_link=*/true),
      make_record(32, 30, "OneDrive", /*directory=*/true),
      make_record(33, 32, "InsideCloud", /*directory=*/true),
      make_record(34, 33, "cloud.txt", /*directory=*/false, 500),
      make_record(35, 5, "Windows", /*directory=*/true),
      make_record(36, 35, "System32", /*directory=*/true),
      make_record(37, 35, "WinSxS", /*directory=*/true),
      // Two hard links sharing MFT record id 60.
      make_record(60, 36, "notepad.exe", /*directory=*/false, 2048),
      make_record(60, 37, "notepad.exe", /*directory=*/false, 2048),
      make_record(
          61,
          30,
          "shortcut_link",
          /*directory=*/false,
          10,
          /*is_link=*/true),
  };

  fsdb::Database const db = build_from_mft(
      records,
      {fsdb::Path("C:\\Users\\OneDrive")});

  BOOST_CHECK(!db.find_directory("C:/Documents and Settings"));
  BOOST_CHECK(!db.find_file("C:/Users/shortcut_link"));
  BOOST_CHECK(!db.find_directory("C:/Users/OneDrive"));
  BOOST_CHECK(!db.find_directory("C:/Users/OneDrive/InsideCloud"));
  BOOST_CHECK(!db.find_file("C:/Users/OneDrive/InsideCloud/cloud.txt"));

  fsdb::File const sys32_notepad = db.find_file(
      "C:/Windows/System32/notepad.exe");
  fsdb::File const winsxs_notepad = db.find_file(
      "C:/Windows/WinSxS/notepad.exe");
  BOOST_REQUIRE(sys32_notepad);
  BOOST_REQUIRE(winsxs_notepad);
  BOOST_CHECK(sys32_notepad != winsxs_notepad);
  BOOST_CHECK_EQUAL(sys32_notepad.size(db), 2048u);
  BOOST_CHECK_EQUAL(winsxs_notepad.size(db), 2048u);
}

BOOST_AUTO_TEST_SUITE_END()
