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
#define BOOST_TEST_MODULE nfts Parsers
#include <algorithm>
#include <boost/filesystem/fstream.hpp>
#include <boost/filesystem/operations.hpp>
#include <boost/filesystem/path.hpp>
#include <boost/test/unit_test.hpp> // IWYU pragma: keep
#include <string>

#include "ntfs/MftParser.hpp"
#include "ntfs/Volume.hpp"

namespace {

bool can_open_temp_volume() {
  auto const temp = boost::filesystem::temp_directory_path();
  auto const device = ntfs::volume_device_from_path(temp.string());
  if(!device) {
    return false;
  }
  ntfs::MftParser parser;
  try {
    parser.open(*device);
    return parser.is_open();
  }
  catch(...) {
    return false;
  }
}

} // namespace

BOOST_AUTO_TEST_CASE(mft_parser_reads_temp_file_and_size) {
  if(!can_open_temp_volume()) {
    // Requires Administrator access to an NTFS volume (unavailable under Wine).
    return;
  }

  auto const temp_dir = boost::filesystem::temp_directory_path();
  auto const test_file = temp_dir / boost::filesystem::unique_path(
                                        "ntfs_mft_test_%%%%_%%%%.txt");
  std::string const payload = "hello_ntfs_mft_parser_12345";
  {
    boost::filesystem::ofstream out(test_file, std::ios::binary);
    BOOST_REQUIRE(out.is_open());
    out << payload;
    out.flush();
  }

  struct Cleanup {
    boost::filesystem::path p;
    ~Cleanup() {
      boost::system::error_code ec;
      boost::filesystem::remove(p, ec);
    }
  } cleanup{test_file};

  auto const device = ntfs::volume_device_from_path(test_file.string());
  BOOST_REQUIRE(device.has_value());

  ntfs::MftParser parser;
  parser.open(*device);
  auto const records = parser.read_all();
  BOOST_REQUIRE(!records.empty());

  std::string const target_name = test_file.filename().string();
  auto const it = std::ranges::find_if(records, [&](ntfs::MftRecord const& r) {
    return r.name == target_name;
  });
  BOOST_REQUIRE(it != records.end());
  BOOST_CHECK(!it->directory);
  BOOST_CHECK(!it->is_link);
  BOOST_CHECK_EQUAL(it->size, payload.size());
  BOOST_CHECK_GT(it->modified, 0);
  BOOST_CHECK_GT(it->created, 0);
}
