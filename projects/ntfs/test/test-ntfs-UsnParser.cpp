// // Copyright (c) 2026 Christopher Glover.
// //
// // Licensed under the Apache License, Version 2.0 (the "License");
// // you may not use this file except in compliance with the License.
// // You may obtain a copy of the License at
// //
// //     http://www.apache.org/licenses/LICENSE-2.0
// //
// // Unless required by applicable law or agreed to in writing, software
// // distributed under the License is distributed on an "AS IS" BASIS,
// // WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// // See the License for the specific language governing permissions and
// // limitations under the License.
#include <algorithm>
#include <boost/filesystem/file_status.hpp>
#include <boost/filesystem/fstream.hpp>
#include <boost/filesystem/operations.hpp>
#include <boost/filesystem/path.hpp>
#include <boost/preprocessor/comparison/not_equal.hpp>
#include <boost/preprocessor/control/iif.hpp>
#include <boost/preprocessor/logical/bool.hpp>
#include <boost/preprocessor/logical/compl.hpp>
#include <boost/test/unit_test.hpp>
#include <boost/type_traits/decay.hpp>
#include <fstream>
#include <numeric>
#include <string>
#include <vector>

#include "daily/utility/EnumMaskOperations.hpp"
#include "ntfs/UsnParser.hpp"

namespace {
struct Fixture {
  Fixture() = default;
  ~Fixture() {
    if(boost::filesystem::exists(get_test_file_path())) {
      boost::filesystem::remove(get_test_file_path());
    }

    if(boost::filesystem::exists(get_test_subdir_path())) {
      boost::filesystem::remove_all(get_test_subdir_path());
    }
  }

  // cglover-dec21_2020:
  // Tese tests really should be using some static data
  // and calling a function other than DeviceIoControl to mock
  // the input. One day...
  static constexpr char const* kTestFilename = "test_read_range_0978675.txt";

  static boost::filesystem::path get_test_file_path() {
    return boost::filesystem::temp_directory_path() / kTestFilename;
  }

  static boost::filesystem::path get_test_subdir_path() {
    return get_test_file_path().replace_extension(".dir");
  }

  static std::wstring get_root() {
    return get_test_file_path().root_name().native();
  }

  static std::wstring get_volume() {
    return L"\\\\?\\" + get_root();
  }
  static bool has_reasons(
      std::vector<ntfs::UsnRecord> const& records,
      ntfs::UsnReason reason_mask) {
    return std::find_if(
               records.begin(),
               records.end(),
               [&reason_mask](ntfs::UsnRecord const& r) {
                 if(r.name == kTestFilename) {
                   return r.reason == reason_mask;
                 }
                 return false;
               }) != records.end();
  }

  static bool has_reason(
      std::vector<ntfs::UsnRecord> const& records,
      ntfs::UsnReason reason) {
    return has_reasons(records, reason);
  }
};
} // namespace

using ntfs::UsnReason;

BOOST_FIXTURE_TEST_SUITE(Usn, Fixture)

BOOST_AUTO_TEST_CASE(ReadAll) {
  ntfs::UsnParser parser;
  parser.open(get_volume());
  auto all = parser.read_all();
}

BOOST_AUTO_TEST_CASE(Create) {
  // Create a checkpoint to compare against.
  ntfs::UsnParser parser;
  parser.open(get_volume());
  auto checkpoint = parser.end_id();

  // Activity we care about
  auto test_file = get_test_file_path();
  boost::filesystem::ofstream s(test_file);
  BOOST_TEST(s.is_open());

  // Update entries since checkpoint
  parser.update_usn_range();
  auto range = parser.read_range(checkpoint, parser.end_id());

  // Must have at least one op (system might have more)
  BOOST_TEST(range.size() >= 1);

  // Should only be one reason
  BOOST_TEST(has_reason(range, UsnReason::FileCreate));
}

BOOST_AUTO_TEST_CASE(FileDelete) {
  // Setup conditions
  auto test_file = get_test_file_path();
  boost::filesystem::ofstream s(test_file);
  BOOST_TEST(s.is_open());
  s.close();

  // Create a checkpoint to compare against.
  ntfs::UsnParser parser;
  parser.open(get_volume());
  auto checkpoint = parser.end_id();

  // Activity we care about
  boost::filesystem::remove(test_file);

  // Update entries since checkpoint
  parser.update_usn_range();
  auto range = parser.read_range(checkpoint, parser.end_id());

  // Must have at least one op (system might have more)
  BOOST_TEST(range.size() >= 1);

  BOOST_TEST(has_reasons(range, UsnReason::FileDelete | UsnReason::Close));
}

BOOST_AUTO_TEST_CASE(Close) {
  // Setup conditions
  auto test_file = get_test_file_path();
  boost::filesystem::ofstream s(test_file);
  BOOST_TEST(s.is_open());
  // Ensure file is created.
  s.close();

  // Create a checkpoint to compare against.
  ntfs::UsnParser parser;
  parser.open(get_volume());
  auto checkpoint = parser.end_id();

  // Activity we care about
  s.open(test_file);
  s.flush();

  // Update entries since checkpoint
  parser.update_usn_range();
  auto range = parser.read_range(checkpoint, parser.end_id());

  // Must have at least one op (system might have more)
  BOOST_TEST(range.size() >= 1);

  // SHould produce a signle tuncate result
  BOOST_TEST(has_reason(range, UsnReason::DataTruncation));

  s.close();

  checkpoint = parser.end_id();
  parser.update_usn_range();
  range = parser.read_range(checkpoint, parser.end_id());

  // Must have at least one op (system might have more)
  BOOST_TEST(range.size() >= 1);

  // Should produce a merged truncate + closed result
  BOOST_TEST(has_reasons(range, UsnReason::DataTruncation | UsnReason::Close));
}

BOOST_AUTO_TEST_CASE(DataExtend) {
  // Setup conditions
  auto test_file = get_test_file_path();
  boost::filesystem::ofstream s(test_file);
  BOOST_TEST(s.is_open());
  s << "Hello ";
  s.flush();
  s.close();

  ntfs::UsnParser parser;
  parser.open(get_volume());
  auto checkpoint = parser.end_id();

  // Activity we care about
  s.open(test_file, std::ios::app);
  s << "world!";
  s.flush();

  // Update entries since checkpoint
  parser.update_usn_range();
  auto range = parser.read_range(checkpoint, parser.end_id());

  // Must have at least one op (system might have more)
  BOOST_TEST(range.size() >= 1);

  BOOST_TEST(has_reason(range, UsnReason::DataExtend));

  // Closing should introduce a merged reason
  s.close();

  // Save the checkout and update the usn range again.
  checkpoint = parser.end_id();
  parser.update_usn_range();
  range = parser.read_range(checkpoint, parser.end_id());

  // Should produce a merged extend + close result
  BOOST_TEST(has_reasons(range, UsnReason::DataExtend | UsnReason::Close));
}

BOOST_AUTO_TEST_CASE(DataTruncation_resize) {
  // Setup conditions
  auto test_file = get_test_file_path();
  boost::filesystem::ofstream s(test_file);
  BOOST_TEST(s.is_open());
  s << "Hello world!";
  s.flush();
  s.close();

  // Create a checkpoint to compare against.
  ntfs::UsnParser parser;
  parser.open(get_volume());
  auto checkpoint = parser.end_id();

  // Activity we care about
  boost::filesystem::resize_file(test_file, 5);

  // Update entries since checkpoint
  parser.update_usn_range();
  auto range = parser.read_range(checkpoint, parser.end_id());

  // Must have at least one op (system might have more)
  BOOST_TEST(range.size() >= 1);

  // Should produce a merged truncate + close result
  BOOST_TEST(has_reasons(range, UsnReason::DataTruncation | UsnReason::Close));
}

BOOST_AUTO_TEST_CASE(DataTruncation_write) {
  // Setup conditions
  auto test_file = get_test_file_path();
  boost::filesystem::ofstream s(test_file);
  BOOST_TEST(s.is_open());
  s << "Hello world!";
  s.flush();
  s.close();

  // Create a checkpoint to compare against.
  ntfs::UsnParser parser;
  parser.open(get_volume());
  auto checkpoint = parser.end_id();

  // Activity we care about
  s.open(test_file);
  BOOST_TEST(s.is_open());
  s << "Hello";
  s.flush();

  // Update entries since checkpoint
  parser.update_usn_range();
  auto range = parser.read_range(checkpoint, parser.end_id());

  // Must have at least one op (system might have more)
  BOOST_TEST(range.size() >= 1);

  // Should produce a merged truncate + close result
  BOOST_TEST(has_reason(range, UsnReason::DataTruncation));

  s.close();

  checkpoint = parser.end_id();
  parser.update_usn_range();
  range = parser.read_range(checkpoint, parser.end_id());

  // Must have at least one op (system might have more)
  BOOST_TEST(range.size() >= 1);

  // Should produce a merged truncate + close result
  BOOST_TEST(has_reasons(
      range,
      UsnReason::DataTruncation | UsnReason::DataExtend | UsnReason::Close));
}

BOOST_AUTO_TEST_CASE(DataOverwrite) {
  // Setup conditions
  auto test_file = get_test_file_path();
  boost::filesystem::ofstream s(test_file);
  BOOST_TEST(s.is_open());
  s << "Hello world!";
  s.flush();
  s.close();

  // Create a checkpoint to compare against.
  ntfs::UsnParser parser;
  parser.open(get_volume());
  auto checkpoint = parser.end_id();

  // Activity we care about
  s.open(test_file);
  s << "Hello w0rld!";
  s.flush();

  // Update entries since checkpoint
  parser.update_usn_range();
  auto range = parser.read_range(checkpoint, parser.end_id());

  // Must have at least one op (system might have more)
  BOOST_TEST(range.size() >= 1);

  BOOST_TEST(has_reasons(range, UsnReason::DataTruncation | UsnReason::DataExtend));

  s.close();
  checkpoint = parser.end_id();
  parser.update_usn_range();
  range = parser.read_range(checkpoint, parser.end_id());

  // Should produce a merged result of all ops
  BOOST_TEST(has_reasons(
      range,
      UsnReason::DataTruncation | UsnReason::DataExtend | UsnReason::Close));
}

BOOST_AUTO_TEST_CASE(RenameOldName) {
  // Setup conditions
  auto test_file = get_test_file_path();
  boost::filesystem::ofstream s(test_file);
  BOOST_TEST(s.is_open());
  s << "Hello world!";
  s.flush();
  s.close();

  // Create a checkpoint to compare against.
  ntfs::UsnParser parser;
  parser.open(get_volume());
  auto checkpoint = parser.end_id();

  // Activity we care about
  auto new_name = get_test_file_path().replace_extension(".delete");
  boost::filesystem::rename(test_file, new_name);

  // Update entries since checkpoint
  parser.update_usn_range();
  auto range = parser.read_range(checkpoint, parser.end_id());
  boost::filesystem::remove(new_name);

  // Must have at least one op (system might have more)
  BOOST_TEST(range.size() >= 1);

  BOOST_TEST(has_reason(range, UsnReason::RenameOldName));
}

BOOST_AUTO_TEST_CASE(RenameNewName) {
  // Setup conditions
  auto new_name = get_test_file_path().replace_extension(".delete");
  boost::filesystem::ofstream s(new_name);
  BOOST_TEST(s.is_open());
  s << "Hello world!";
  s.flush();
  s.close();

  // Create a checkpoint to compare against.
  ntfs::UsnParser parser;
  parser.open(get_volume());
  auto checkpoint = parser.end_id();

  // Activity we care about
  auto test_file = get_test_file_path();
  boost::filesystem::rename(new_name, test_file);

  // Update entries since checkpoint
  parser.update_usn_range();
  auto range = parser.read_range(checkpoint, parser.end_id());
  boost::filesystem::remove(new_name);

  // Must have at least one op (system might have more)
  BOOST_TEST(range.size() >= 1);

  BOOST_TEST(has_reasons(range, UsnReason::RenameNewName | UsnReason::Close));
}

BOOST_AUTO_TEST_CASE(BasicInfoChange) {
  // Setup conditions
  auto test_file = get_test_file_path();
  boost::filesystem::ofstream s(test_file);
  BOOST_TEST(s.is_open());
  s << "Hello world!";
  s.flush();
  s.close();

  // Create a checkpoint to compare against.
  ntfs::UsnParser parser;
  parser.open(get_volume());
  auto checkpoint = parser.end_id();

  // Activity we care about
  boost::filesystem::permissions(
      test_file,
      boost::filesystem::perms::remove_perms |
          boost::filesystem::perms::others_write);

  // Update entries since checkpoint
  parser.update_usn_range();
  auto range = parser.read_range(checkpoint, parser.end_id());

  // Restore perms, otherwise the test will fail later.
  boost::filesystem::permissions(
      test_file,
      boost::filesystem::perms::add_perms | boost::filesystem::perms::others_write);

  // Must have at least one op (system might have more)
  BOOST_TEST(range.size() >= 1);

  BOOST_TEST(has_reasons(range, UsnReason::BasicInfoChange | UsnReason::Close));
}

BOOST_AUTO_TEST_CASE(CreateExtendCloseRemove) {
  // Setup conditions
  auto test_file = get_test_file_path();

  // Create a checkpoint to compare against.
  ntfs::UsnParser parser;
  parser.open(get_volume());
  auto checkpoint = parser.end_id();
  parser.close();

  // Activity we care about
  boost::filesystem::ofstream s(test_file);
  BOOST_TEST(s.is_open());
  s << "Hello world!";
  s.flush();
  s.close();
  boost::filesystem::remove(test_file);

  // Update entries since checkpoint
  parser.open(get_volume());
  auto range = parser.read_range(checkpoint, parser.end_id());

  // Create, close, remove.
  BOOST_TEST(range.size() >= 4);

  BOOST_TEST(has_reason(range, UsnReason::FileCreate));
  BOOST_TEST(has_reasons(
      range,
      UsnReason::FileCreate | UsnReason::DataExtend | UsnReason::Close));
  BOOST_TEST(has_reasons(range, UsnReason::FileDelete | UsnReason::Close));
}

BOOST_AUTO_TEST_CASE(MoveFile) {
  // Setup conditions
  auto test_file = get_test_file_path();
  auto test_path = get_test_subdir_path().replace_extension(".dir");
  boost::filesystem::create_directory(test_path);
  boost::filesystem::ofstream s(test_file);
  BOOST_TEST(s.is_open());
  s << "Hello world!";
  s.flush();
  s.close();

  // Create a checkpoint to compare against.
  ntfs::UsnParser parser;
  parser.open(get_volume());
  auto checkpoint = parser.end_id();
  parser.close();

  boost::filesystem::rename(test_file, test_path / kTestFilename);

  // Update entries since checkpoint
  parser.open(get_volume());
  auto range = parser.read_range(checkpoint, parser.end_id());

  // rename only
  BOOST_TEST(range.size() >= 1);

  BOOST_TEST(has_reason(range, UsnReason::RenameNewName));
}

// Not currently tested
// NamedDataOverwrite = 0x00000010,
// NamedDataExtend = 0x00000020,
// NamedDataTruncation = 0x00000040,
// EaChange = 0x00000400,
// SecurityChange = 0x00000800,
// IndexableChange = 0x00004000,
// HardLinkChange = 0x00010000,
// CompressionChange = 0x00020000,
// EncryptionChange = 0x00040000,
// ObjectIdChange = 0x00080000,
// ReparsePointChange = 0x00100000,
// StreamChange = 0x00200000,
// TransactedChange = 0x00400000,
// IntegrityChange = 0x00800000,
// DesiredStorageClassChange = 0x01000000,

BOOST_AUTO_TEST_SUITE_END()