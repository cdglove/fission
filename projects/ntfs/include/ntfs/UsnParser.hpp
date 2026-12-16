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
#ifndef NTFS_USNPARSER_HPP
#define NTFS_USNPARSER_HPP
#pragma once

#include "ntfs/Config.hpp" // IWYU pragma: associated

#include <cstddef>
#include <cstdint>
#include <ctime>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "daily/utility/EnumMaskOperations.hpp"
#include "ntfs/Volume.hpp"

namespace ntfs {

// Thrown when requested USN entries have already been reclaimed from the
// volume's USN journal (ERROR_JOURNAL_ENTRY_DELETED).
class UsnJournalTrimmedError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// Values copied from winnt.h to avoid including
// all of windows.h
enum class UsnAttribute : std::uint32_t {
  None = 0,
  Readonly = 0x00000001,
  Hidden = 0x00000002,
  System = 0x00000004,
  Directory = 0x00000010,
  Archive = 0x00000020,
  Device = 0x00000040,
  Normal = 0x00000080,
  Temporary = 0x00000100,
  SparseFile = 0x00000200,
  ReparsePoint = 0x00000400,
  Compressed = 0x00000800,
  Offline = 0x00001000,
  NotContentIndexed = 0x00002000,
  Encrypted = 0x00004000,
  IntegrityStream = 0x00008000,
  Virtual = 0x00010000,
  NoScrubData = 0x00020000,
  Ea = 0x00040000,
  Pinned = 0x00080000,
  Unpinned = 0x00100000,
  RecallOnOpen = 0x00040000,
  RecallOnDataAccess = 0x00400000,
};
DAILY_ENABLE_ENUM_MASK(UsnAttribute)

// Values copied from winioctl.h to avoid including
// all of windows.h
enum class UsnReason : std::uint32_t {
  None = 0,
  DataOverwrite = 0x00000001,             // USN_REASON_DATA_OVERWRITE
  DataExtend = 0x00000002,                // USN_REASON_DATA_EXTEND
  DataTruncation = 0x00000004,            // USN_REASON_DATA_TRUNCATION
  NamedDataOverwrite = 0x00000010,        // USN_REASON_NAMED_DATA_OVERWRITE
  NamedDataExtend = 0x00000020,           // USN_REASON_NAMED_DATA_EXTEND
  NamedDataTruncation = 0x00000040,       // USN_REASON_NAMED_DATA_TRUNCATION
  FileCreate = 0x00000100,                // USN_REASON_FILE_CREATE
  FileDelete = 0x00000200,                // USN_REASON_FILE_DELETE
  EaChange = 0x00000400,                  // USN_REASON_EA_CHANGE
  SecurityChange = 0x00000800,            // USN_REASON_SECURITY_CHANGE
  RenameOldName = 0x00001000,             // USN_REASON_RENAME_OLD_NAME
  RenameNewName = 0x00002000,             // USN_REASON_RENAME_NEW_NAME
  IndexableChange = 0x00004000,           // USN_REASON_INDEXABLE_CHANGE
  BasicInfoChange = 0x00008000,           // USN_REASON_BASIC_INFO_CHANGE
  HardLinkChange = 0x00010000,            // USN_REASON_HARD_LINK_CHANGE
  CompressionChange = 0x00020000,         // USN_REASON_COMPRESSION_CHANGE
  EncryptionChange = 0x00040000,          // USN_REASON_ENCRYPTION_CHANGE
  ObjectIdChange = 0x00080000,            // USN_REASON_OBJECT_ID_CHANGE
  ReparsePointChange = 0x00100000,        // USN_REASON_REPARSE_POINT_CHANGE
  StreamChange = 0x00200000,              // USN_REASON_STREAM_CHANGE
  TransactedChange = 0x00400000,          // USN_REASON_TRANSACTED_CHANGE
  IntegrityChange = 0x00800000,           // USN_REASON_INTEGRITY_CHANGE
  DesiredStorageClassChange = 0x01000000, // USN_REASON_DESIRED_STORAGE_CLASS_CHANGE
  Close = 0x80000000,                     // USN_REASON_CLOSE
};
DAILY_ENABLE_ENUM_MASK(UsnReason)

struct UsnRecord {
  std::uint64_t mft_id = 0;
  std::uint64_t parent_mft_id = 0;
  std::uint64_t file_id = 0;
  std::uint64_t parent_file_id = 0;
  std::int64_t usn = 0;
  std::time_t timestamp = 0;
  UsnReason reason = UsnReason::None;
  std::uint32_t source_info = 0;
  std::uint32_t security_id = 0;
  UsnAttribute attributes = UsnAttribute::None;
  std::string name;

  template <typename Ar>
  void serialize(Ar& ar, unsigned /*version*/) {
    ar & mft_id;
    ar & parent_mft_id;
    ar & file_id;
    ar & parent_file_id;
    ar & usn;
    ar & timestamp;
    ar & reason;
    ar & source_info;
    ar & security_id;
    ar & attributes;
    ar & name;
  }
};

class UsnParser {
 public:
  UsnParser();
  UsnParser(UsnParser const&) = delete;
  UsnParser(UsnParser&&) noexcept = default;
  ~UsnParser();

  UsnParser& operator=(UsnParser const&) = delete;
  UsnParser& operator=(UsnParser&&) noexcept = default;

  void open(std::wstring volume);
  void update_usn_range();
  void close();

  std::vector<UsnRecord> read_all() const;
  std::vector<UsnRecord> read_range(std::int64_t begin, std::int64_t end) const;

  bool is_open() const {
    return volume_.is_open();
  }

  std::int64_t begin_id() const {
    return begin_usn_;
  }

  std::int64_t end_id() const {
    return end_usn_;
  }

  std::uint64_t journal_id() const {
    return usn_journal_id_;
  }

  Volume const& volume() const {
    return volume_;
  }

 private:
  friend class UsnReader;
  std::size_t read_usn_records_to_buffer(
      std::int64_t begin,
      std::byte* buffer,
      std::size_t capacity) const;
  void query_usn_journal_data();

  Volume volume_;
  std::int64_t begin_usn_ = 0;
  std::int64_t end_usn_ = 0;
  std::uint64_t usn_journal_id_ = 0;
};

class UsnReader {
 public:
  enum ReadOpStatus {
    NotFinished,
    Finished,
  };

  explicit UsnReader(UsnParser const& parser);
  UsnReader(UsnParser const& parser, std::int64_t begin, std::int64_t end);
  ReadOpStatus read(std::vector<UsnRecord>& dest);
  void seek(std::int64_t pos);
  std::int64_t next_read() const;

 private:
  static constexpr std::size_t kBufferSize = 64 * 1024;

  UsnParser const* parser_ = nullptr;
  std::int64_t end_ = 0;
  std::int64_t next_read_ = 0;
  std::unique_ptr<std::byte[]> usn_buffer_;
  std::size_t buffer_size_ = 0;
  std::size_t cursor_ = 0;
};

} // namespace ntfs

#endif // NTFS_USNPARSER_HPP
