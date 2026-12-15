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

#include <boost/filesystem.hpp>
#include <ctime>
#include <fstream>
#include <string>

#include "fsdb/Path.hpp"
#include "fsdb/PathStat.hpp"
#include "fsdb/Record.hpp"

BOOST_AUTO_TEST_SUITE(PathStat_Tests)

struct TempDirFixture {
  boost::filesystem::path temp_dir;

  TempDirFixture() {
    temp_dir = boost::filesystem::temp_directory_path() /
               boost::filesystem::unique_path();
    boost::filesystem::create_directories(temp_dir);
  }

  ~TempDirFixture() {
    boost::system::error_code ec;
    boost::filesystem::remove_all(temp_dir, ec);
  }
};

BOOST_FIXTURE_TEST_CASE(Stat_File_All_Options, TempDirFixture) {
  auto const temp_file = temp_dir / "test_file.txt";

  std::time_t before = std::time(nullptr) - 2;
  std::ofstream ofs(temp_file.string());
  ofs << "12345";
  ofs.close();
  std::time_t after = std::time(nullptr) + 2;

  fsdb::PathStatOptions opts;
  opts.size(true).created_date(true).modified_date(true).accessed_date(true);
  fsdb::PathStat const stat(opts);

  fsdb::Path const p(temp_file.string());
  fsdb::RecordProperties const props = stat.stat(p);

  BOOST_CHECK(props.has_size());
  BOOST_CHECK_EQUAL(props.size(), 5);
  BOOST_CHECK(props.has_created());
  BOOST_CHECK_GE(props.created(), before);
  BOOST_CHECK_LE(props.created(), after);
  BOOST_CHECK(props.has_modified());
  BOOST_CHECK_GE(props.modified(), before);
  BOOST_CHECK_LE(props.modified(), after);
  BOOST_CHECK(props.has_accessed());
  BOOST_CHECK_GE(props.accessed(), before);
}

BOOST_FIXTURE_TEST_CASE(Stat_File_No_Options, TempDirFixture) {
  auto const temp_file = temp_dir / "test_file_empty.txt";

  std::time_t before = std::time(nullptr) - 2;
  std::ofstream ofs(temp_file.string());
  ofs << "12345";
  ofs.close();
  std::time_t after = std::time(nullptr) + 2;

  fsdb::PathStatOptions const opts; // All false by default
  fsdb::PathStat const stat(opts);

  fsdb::Path const p(temp_file.string());
  fsdb::RecordProperties const props = stat.stat(p);

  // Depending on the OS implementation, properties might be populated
  // even if not explicitly requested. If they are, they should be correct.
  if(props.has_size()) {
    BOOST_CHECK_EQUAL(props.size(), 5);
  }
  if(props.has_created()) {
    BOOST_CHECK_GE(props.created(), before);
    BOOST_CHECK_LE(props.created(), after);
  }
  if(props.has_modified()) {
    BOOST_CHECK_GE(props.modified(), before);
    BOOST_CHECK_LE(props.modified(), after);
  }
  if(props.has_accessed()) {
    BOOST_CHECK_GE(props.accessed(), before);
  }
}

BOOST_FIXTURE_TEST_CASE(Stat_Directory, TempDirFixture) {
  std::time_t before = std::time(nullptr) - 2;
  auto const new_dir = temp_dir / "test_dir";
  boost::filesystem::create_directories(new_dir);
  std::time_t after = std::time(nullptr) + 2;

  fsdb::PathStatOptions opts;
  opts.created_date(true).modified_date(true).accessed_date(true);
  fsdb::PathStat const stat(opts);

  fsdb::Path const p(new_dir.string());
  fsdb::RecordProperties const props = stat.stat(p);

  // Directories may have platform-dependent block sizes but will successfully stat
  BOOST_CHECK(props.has_created());
  BOOST_CHECK_GE(props.created(), before);
  BOOST_CHECK_LE(props.created(), after);
  BOOST_CHECK(props.has_modified());
  BOOST_CHECK_GE(props.modified(), before);
  BOOST_CHECK_LE(props.modified(), after);
  BOOST_CHECK(props.has_accessed());
  BOOST_CHECK_GE(props.accessed(), before);
}

BOOST_AUTO_TEST_SUITE_END()