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
#define NOMINMAX            1
#define WIN32_LEAN_AND_MEAN 1

#include "ntfs/UsnParser.hpp"

#include <windows.h> // IWYU pragma: keep
#include <winioctl.h>

#include <algorithm>
#include <boost/assert.hpp>
#include <boost/nowide/convert.hpp>
#include <boost/throw_exception.hpp>
#include <boost/winapi/basic_types.hpp>
#include <cstddef>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

namespace ntfs {

// On MingW, the following structures are not up to date, so we define them
// ourselves.
#ifdef __MINGW32__
namespace {
typedef struct {
  USN StartUsn;
  DWORD ReasonMask;
  DWORD ReturnOnlyOnClose;
  DWORDLONG Timeout;
  DWORDLONG BytesToWaitFor;
  DWORDLONG UsnJournalID;
  WORD MinMajorVersion;
  WORD MaxMajorVersion;
} READ_USN_JOURNAL_DATA_V1, *PREAD_USN_JOURNAL_DATA_V1;

typedef struct {
  DWORD RecordLength;
  WORD MajorVersion;
  WORD MinorVersion;
  DWORDLONG FileReferenceNumber;
  DWORDLONG ParentFileReferenceNumber;
  USN Usn;
  LARGE_INTEGER TimeStamp;
  DWORD Reason;
  DWORD SourceInfo;
  DWORD SecurityId;
  DWORD FileAttributes;
  WORD FileNameLength;
  WORD FileNameOffset;
  WCHAR FileName[1];
} USN_RECORD_V2, *PUSN_RECORD_V2;

} // namespace
#endif // __MINGW32__

UsnParser::UsnParser() = default;

UsnParser::~UsnParser() {
  close();
}

void UsnParser::open(std::wstring volume) {
  BOOST_ASSERT(!volume_.is_open());
  volume_.open(std::move(volume));

  if(!volume_.is_open()) {
    BOOST_THROW_EXCEPTION(std::runtime_error("Failed to open volume"));
  }

  try {
    query_usn_journal_data();
  }
  catch(...) {
    close();
    throw;
  }
}

void UsnParser::close() {
  volume_.close();
}

void UsnParser::update_usn_range() {
  BOOST_ASSERT(volume_.is_open());
  query_usn_journal_data();
}

std::vector<UsnRecord> UsnParser::read_all() const {
  BOOST_ASSERT(volume_.is_open());
  UsnReader reader(*this);
  std::vector<UsnRecord> ret;
  ret.reserve(256);
  while(reader.read(ret) == UsnReader::NotFinished) {
    ret.reserve(ret.size() * 2);
  }
  return ret;
}

std::vector<UsnRecord> UsnParser::read_range(std::int64_t begin, std::int64_t end) const {
  BOOST_ASSERT(volume_.is_open());
  UsnReader reader(*this, begin, end);
  std::vector<UsnRecord> ret;
  ret.reserve(256);
  while(reader.read(ret) == UsnReader::NotFinished) {
    ret.reserve(ret.size() * 2);
  }
  return ret;
}

void UsnParser::query_usn_journal_data() {
  USN_JOURNAL_DATA journal_data{};
  DWORD bytes_read = 0;
  if(!DeviceIoControl(
         volume_.handle(),
         FSCTL_QUERY_USN_JOURNAL,
         nullptr,
         0,
         &journal_data,
         sizeof(USN_JOURNAL_DATA),
         &bytes_read,
         nullptr)) {
    BOOST_THROW_EXCEPTION(std::runtime_error("FSCTL_QUERY_USN_JOURNAL failed"));
  }

  if(bytes_read < sizeof(USN_JOURNAL_DATA)) {
    BOOST_THROW_EXCEPTION(
        std::runtime_error("bytes_read < sizeof(USN_JOURNAL_DATA)"));
  }

  usn_journal_id_ = journal_data.UsnJournalID;
  begin_usn_ = journal_data.FirstUsn;
  end_usn_ = journal_data.NextUsn;
}

void UsnParser::read_usn_records_to_buffer(
    std::int64_t begin,
    std::vector<std::byte>& buffer) const {
  UsnReason const read_reason = UsnReason::DataOverwrite | UsnReason::DataExtend |
                                UsnReason::DataTruncation |
                                UsnReason::FileCreate | UsnReason::FileDelete |
                                UsnReason::RenameOldName |
                                UsnReason::RenameNewName |
                                UsnReason::BasicInfoChange |
                                UsnReason::ObjectIdChange | UsnReason::Close;

  DWORD bytes_read = 0;
  READ_USN_JOURNAL_DATA_V1 read_usn_data{};
  read_usn_data.StartUsn = begin;
  read_usn_data.ReasonMask = daily::to_bits(read_reason);
  read_usn_data.ReturnOnlyOnClose = FALSE;
  read_usn_data.Timeout = 0;
  read_usn_data.BytesToWaitFor = 0;
  read_usn_data.UsnJournalID = usn_journal_id_;
  read_usn_data.MinMajorVersion = 2;
  read_usn_data.MaxMajorVersion = 2;
  if(!DeviceIoControl(
         volume_.handle(),
         FSCTL_READ_USN_JOURNAL,
         &read_usn_data,
         sizeof(read_usn_data),
         buffer.data(),
         static_cast<DWORD>(buffer.size()),
         &bytes_read,
         nullptr)) {
    DWORD const err = GetLastError();
    if(err == ERROR_JOURNAL_ENTRY_DELETED ||
       err == ERROR_JOURNAL_DELETE_IN_PROGRESS) {
      BOOST_THROW_EXCEPTION(
          UsnJournalTrimmedError("USN journal entries were trimmed"));
    }
    BOOST_THROW_EXCEPTION(std::runtime_error("FSCTL_READ_USN_JOURNAL failed"));
  }
  buffer.resize(bytes_read);
}

namespace {
UsnRecord ioctl_record_to_usn_record(USN_RECORD_V2 const& record) {
  UsnRecord ret;
  ret.file_id = record.FileReferenceNumber;
  ret.parent_file_id = record.ParentFileReferenceNumber;
  // Mask off the 16-bit sequence number for the MFT table index.
  ret.mft_id = record.FileReferenceNumber & 0x0000ffffffffffffULL;
  ret.parent_mft_id = record.ParentFileReferenceNumber & 0x0000ffffffffffffULL;
  ret.usn = record.Usn;
  ret.timestamp = filetime_to_time_t(record.TimeStamp.QuadPart);
  ret.reason = daily::from_bits<UsnReason>(record.Reason);
  ret.source_info = record.SourceInfo;
  ret.security_id = record.SecurityId;
  ret.attributes = daily::from_bits<UsnAttribute>(record.FileAttributes);
  auto const* name_ptr = reinterpret_cast<wchar_t const*>(
      reinterpret_cast<std::byte const*>(&record) + record.FileNameOffset);
  ret.name = boost::nowide::narrow(name_ptr, record.FileNameLength / sizeof(wchar_t));
  return ret;
}
} // namespace

UsnReader::UsnReader(UsnParser const& parser)
    : UsnReader(parser, parser.begin_id(), parser.end_id()) {
}

UsnReader::UsnReader(UsnParser const& parser, std::int64_t begin, std::int64_t end)
    : parser_(&parser)
    , end_(end)
    , next_read_(begin) {
  BOOST_ASSERT(parser.is_open());
  usn_buffer_.reserve(4 * 1024 * 1024);
  cursor_ = usn_buffer_.end();
}

UsnReader::ReadOpStatus UsnReader::read(std::vector<UsnRecord>& dest) {
  BOOST_ASSERT(dest.size() != dest.capacity());
  while(true) {
    if(cursor_ >= usn_buffer_.end()) {
      if(next_read_ >= end_) {
        return ReadOpStatus::Finished;
      }
      usn_buffer_.resize(usn_buffer_.capacity());
      parser_->read_usn_records_to_buffer(next_read_, usn_buffer_);
      if(usn_buffer_.size() < sizeof(USN)) {
        next_read_ = end_;
        cursor_ = usn_buffer_.end();
        return ReadOpStatus::Finished;
      }
      cursor_ = usn_buffer_.begin();
      USN const next_start_id = *reinterpret_cast<USN const*>(usn_buffer_.data());
      if(next_start_id <= next_read_ && usn_buffer_.size() == sizeof(USN)) {
        next_read_ = end_;
        cursor_ = usn_buffer_.end();
        return ReadOpStatus::Finished;
      }
      next_read_ = std::min(end_, next_start_id);
      cursor_ += sizeof(USN);
    }

    auto const buffer_end = usn_buffer_.end();
    while(cursor_ < buffer_end) {
      auto const* record = reinterpret_cast<USN_RECORD_V2 const*>(
          std::addressof(*cursor_));
      if(record->RecordLength == 0 || record->Usn >= end_) {
        cursor_ = buffer_end;
        next_read_ = end_;
        return ReadOpStatus::Finished;
      }

      dest.emplace_back(ioctl_record_to_usn_record(*record));
      cursor_ += record->RecordLength;
      if(dest.size() == dest.capacity()) {
        return ReadOpStatus::NotFinished;
      }
    }
  }
}

void UsnReader::seek(std::int64_t pos) {
  BOOST_ASSERT(pos <= end_);
  next_read_ = pos;
  cursor_ = usn_buffer_.end();
}

std::int64_t UsnReader::next_read() const {
  if(cursor_ < usn_buffer_.end()) {
    auto const* record = reinterpret_cast<USN_RECORD_V2 const*>(
        std::addressof(*cursor_));
    return record->Usn;
  }
  return next_read_;
}

} // namespace ntfs
