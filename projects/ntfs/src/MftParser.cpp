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
#include "ntfs/MftParser.hpp"

#include <algorithm>
#include <boost/assert.hpp>
#include <boost/nowide/convert.hpp>
#include <boost/throw_exception.hpp>
#include <boost/winapi/basic_types.hpp>
#include <boost/winapi/config.hpp>
#include <boost/winapi/file_management.hpp>
#include <boost/winapi/handles.hpp>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "daily/utility/EnumMaskOperations.hpp"
#include "ntfs/Config.hpp"

extern "C" {
BOOST_WINAPI_IMPORT boost::winapi::BOOL_ BOOST_WINAPI_WINAPI_CC SetFilePointerEx(
    boost::winapi::HANDLE_ hFile,
    boost::winapi::LARGE_INTEGER_ liDistanceToMove,
    boost::winapi::PLARGE_INTEGER_ lpNewFilePointer,
    boost::winapi::DWORD_ dwMoveMethod);
}

namespace boost::winapi {
using ::SetFilePointerEx;
} // namespace boost::winapi

namespace ntfs {

#pragma pack(push, 1)
struct BootBlock {
  std::uint8_t Jump[3];
  std::uint8_t Format[8];
  std::uint16_t BytesPerSector;
  std::uint8_t SectorsPerCluster;
  std::uint16_t BootSectors;
  std::uint8_t Mbz1;
  std::uint16_t Mbz2;
  std::uint16_t Reserved1;
  std::uint8_t MediaType;
  std::uint16_t Mbz3;
  std::uint16_t SectorsPerTrack;
  std::uint16_t NumberOfHeads;
  std::uint32_t PartitionOffset;
  std::uint32_t Rserved2[2];
  std::uint64_t TotalSectors;
  std::uint64_t MftStartLcn;
  std::uint64_t Mft2StartLcn;
  std::int8_t ClustersPerFileRecord;
  std::uint8_t padding_cfr[3];
  std::int8_t ClustersPerIndexBlock;
  std::uint8_t padding_cib[3];
  std::uint64_t VolumeSerialNumber;
  std::uint8_t Code[0x1AE];
  std::uint16_t BootSignature;
};

// All ntfs spec information taken from
// https://flatcap.github.io/linux-ntfs/ntfs/
//
// Additional functional information taken from
// http://www.kcall.co.uk/ntfs/index.html

// https://flatcap.github.io/linux-ntfs/ntfs/concepts/file_record.html
struct MftFileRecord {
  enum class Flag : std::uint16_t { None = 0, InUse = 1, Directory = 2 };
  DAILY_ENABLE_CLASS_ENUM_MASK(Flag)
  std::uint32_t Type; // Magic int "FILE" (0x454C4946 in little-endian).
  std::uint16_t UsaOffset;
  std::uint16_t UsaCount;
  std::uint64_t Usn;
  std::uint16_t SequenceNumber;
  std::uint16_t LinkCount;
  std::uint16_t AttributesOffset;
  Flag Flags;
  std::uint32_t BytesInUse;
  std::uint32_t BytesAllocated;
  std::uint64_t BaseFileRecord;
  std::uint16_t NextAttributeNumber;
  std::uint16_t unused;
  std::uint32_t RecordId;
};

// https://flatcap.github.io/linux-ntfs/ntfs/attributes/index.html
enum class MftAttributeType : std::uint32_t {
  StandardInformation = 0x10,
  AttributeList = 0x20,
  FileName = 0x30,
  ObjectId = 0x40,
  SecurityDescripter = 0x50,
  VolumeName = 0x60,
  VolumeInformation = 0x70,
  Data = 0x80,
  IndexRoot = 0x90,
  IndexAllocation = 0xA0,
  Bitmap = 0xB0,
  ReparsePoint = 0xC0,
  EAInformation = 0xD0,
  EA = 0xE0,
  PropertySet = 0xF0,
  LoggedUtilityStream = 0x100,
  Terminator = 0xFFFFFFFF,
  FirstAttribute = StandardInformation,
  LastAttribute = LoggedUtilityStream,
};

// https://flatcap.github.io/linux-ntfs/ntfs/concepts/attribute_header.html
struct MftAttributeHeader {
  enum class Flag : std::uint16_t {
    None = 0,
    Compressed = 1,
  };
  DAILY_ENABLE_CLASS_ENUM_MASK(Flag)

  MftAttributeType Type;
  std::uint32_t Length;
  std::uint8_t Nonresident;
  std::uint8_t NameLength;
  std::uint16_t NameOffset;
  Flag Flags;
  std::uint16_t AttributeNumber;
};

struct NtfsResidentAttributeHeader : MftAttributeHeader {
  enum class Flag : std::uint16_t {
    None = 0,
    Indexed = 1,
  };
  DAILY_ENABLE_CLASS_ENUM_MASK(Flag)

  std::uint32_t ValueLength;
  std::uint16_t ValueOffset;
  Flag ResidentFlags;
};

struct MftNonResidentAttributeHeader : MftAttributeHeader {
  std::uint64_t FirstVcn;
  std::uint64_t LastVcn;
  std::uint16_t RunArrayOffset;
  std::uint16_t CompressionUnit;
  std::uint8_t Pad_[4];
  std::uint64_t AllocatedSize;
  std::uint64_t DataSize;
  std::uint64_t InitializedSize;
  std::uint64_t CompressedSize;
};

// https://flatcap.github.io/linux-ntfs/ntfs/attributes/standard_information.html
struct MftStandardInformationAttribute {
  std::int64_t CreationTime;
  std::int64_t LastWriteTime;
  std::int64_t MftChangeTime;
  std::int64_t LastAccessTime;
  std::uint32_t FileAttributes;
};

// https://flatcap.github.io/linux-ntfs/ntfs/attributes/file_name.html
struct MftFilenameAttribute {
  enum class Flag : std::uint32_t {
    ReadOnly = 0x1,
    Hidden = 0x2,
    System = 0x4,
    Archive = 0x20,
    Device = 0x40,
    Normal = 0x80,
    Temporary = 0x100,
    Sparse = 0x200,
    Reparse = 0x400,
    Compressed = 0x800,
    Offline = 0x1000,
    NotContentIndexed = 0x2000,
    Encrypted = 0x4000,
    Directory = 0x10000000,
    IndexView = 0x20000000,
  };
  DAILY_ENABLE_CLASS_ENUM_MASK(Flag)

  // Namespace values (not a bitmask): 0 = POSIX, 1 = Win32, 2 = DOS (8.3
  // alias), 3 = Win32 & DOS.
  enum class NameSpace : std::uint8_t {
    Posix = 0,
    Win32 = 1,
    Dos = 2,
    Win32AndDos = 3,
  };

  std::uint64_t DirectoryRecordId; // points to a MFT Index of a directory
  std::int64_t CreationTime; // saved on creation, changed when filename changes
  std::int64_t LastWriteTime;
  std::int64_t MftChangeTime;
  std::int64_t LastAccessTime;
  std::uint64_t AllocatedSize;
  std::uint64_t DataSize;
  Flag Flags;
  std::uint32_t AlignmentOrReserved;
  std::uint8_t NameLength;
  NameSpace Namespace;
  boost::winapi::WCHAR_ Name[1];
};

#pragma pack(pop)

namespace {

using DWORD = boost::winapi::DWORD_;
constexpr DWORD FILE_BEGIN = boost::winapi::FILE_BEGIN_;
constexpr std::uint32_t kFileRecordMagic = 0x454C4946u; // "FILE" LE
constexpr std::uint64_t kMftRecordIndexMask = 0x0000ffffffffffffULL;
// Win32 IsReparseTagNameSurrogate(tag): symlinks, junctions, mount points.
constexpr std::uint32_t kReparseTagNameSurrogateBit = 0x20000000u;
constexpr std::size_t kMinNonResidentHeaderSize = offsetof(
    MftNonResidentAttributeHeader,
    CompressedSize);

template <typename Destination, typename Source>
Destination const* offset_cast(Source const* s, std::size_t offset) {
  return reinterpret_cast<Destination const*>(
      reinterpret_cast<std::byte const*>(s) + offset);
}

NtfsResidentAttributeHeader const* to_resident(MftAttributeHeader const* attr) {
  if(attr->Nonresident || attr->Length < sizeof(NtfsResidentAttributeHeader)) {
    return nullptr;
  }
  auto const* res = reinterpret_cast<NtfsResidentAttributeHeader const*>(attr);
  if(static_cast<std::size_t>(res->ValueOffset) +
         static_cast<std::size_t>(res->ValueLength) >
     attr->Length) {
    return nullptr;
  }
  return res;
}

MftNonResidentAttributeHeader const* to_nonresident(MftAttributeHeader const* attr) {
  if(!attr->Nonresident || attr->Length < kMinNonResidentHeaderSize) {
    return nullptr;
  }
  return reinterpret_cast<MftNonResidentAttributeHeader const*>(attr);
}

MftStandardInformationAttribute const* to_standard_info(
    NtfsResidentAttributeHeader const* res) {
  if(!res || res->ValueLength < sizeof(MftStandardInformationAttribute)) {
    return nullptr;
  }
  return offset_cast<MftStandardInformationAttribute>(res, res->ValueOffset);
}

MftFilenameAttribute const* to_filename(NtfsResidentAttributeHeader const* res) {
  if(!res || res->ValueLength < offsetof(MftFilenameAttribute, Name)) {
    return nullptr;
  }
  auto const* fn = offset_cast<MftFilenameAttribute>(res, res->ValueOffset);
  std::size_t const needed = offsetof(MftFilenameAttribute, Name) +
                             static_cast<std::size_t>(fn->NameLength) *
                                 sizeof(boost::winapi::WCHAR_);
  if(res->ValueLength < needed) {
    return nullptr;
  }
  return fn;
}

class AttributeList {
 public:
  explicit AttributeList(MftFileRecord const& file)
      : record_(&file) {
    if(file.AttributesOffset >= 42 &&
       static_cast<std::size_t>(file.AttributesOffset) + sizeof(std::uint32_t) <=
           file.BytesInUse) {
      offset_ = file.AttributesOffset;
      validate_current();
    }
  }

  void next() {
    if(!current_) {
      return;
    }
    offset_ += current_->Length;
    validate_current();
  }

  MftAttributeHeader const* current() const {
    return current_;
  }

 private:
  void validate_current() {
    current_ = nullptr;
    if(offset_ + sizeof(std::uint32_t) > record_->BytesInUse) {
      return;
    }
    auto const* candidate = offset_cast<MftAttributeHeader>(record_, offset_);
    if(candidate->Type == MftAttributeType::Terminator) {
      return;
    }
    if(candidate->Length < sizeof(MftAttributeHeader) ||
       offset_ + candidate->Length > record_->BytesInUse) {
      return;
    }
    current_ = candidate;
  }

  MftFileRecord const* record_ = nullptr;
  std::size_t offset_ = 0;
  MftAttributeHeader const* current_ = nullptr;
};

bool fix_file_record(MftFileRecord* file, std::uint64_t record_size) {
  if(file->Type != kFileRecordMagic) {
    return false;
  }
  if(file->BytesInUse < 42 || file->BytesInUse > record_size) {
    return false;
  }
  if(file->UsaCount < 1 ||
     static_cast<std::uint64_t>(file->UsaOffset) +
             static_cast<std::uint64_t>(file->UsaCount) * sizeof(std::uint16_t) >
         record_size ||
     static_cast<std::uint64_t>(file->UsaCount - 1) * 512 > record_size) {
    return false;
  }

  auto* usa = reinterpret_cast<std::uint16_t*>(
      reinterpret_cast<std::byte*>(file) + file->UsaOffset);
  auto* sector = reinterpret_cast<std::uint16_t*>(file);
  std::uint16_t const usn = usa[0];
  for(std::uint32_t i = 1; i < file->UsaCount; ++i) {
    if(sector[255] != usn) {
      return false;
    }
    sector[255] = usa[i];
    sector += 256;
  }
  return true;
}

MftAttributeHeader const* find_attribute(MftFileRecord const* file, MftAttributeType type) {
  for(AttributeList attrs(*file); attrs.current(); attrs.next()) {
    if(attrs.current()->Type == type) {
      return attrs.current();
    }
  }
  return nullptr;
}

MftFileRecord const* file_record_from_buffer(std::byte* data, std::uint64_t record_size) {
  auto* file = reinterpret_cast<MftFileRecord*>(data);
  if(!fix_file_record(file, record_size)) {
    return nullptr;
  }
  return file;
}

} // namespace

MftParser::MftParser() = default;

MftParser::~MftParser() {
  close();
}

void MftParser::open(std::wstring volume) {
  volume_.open(std::move(volume));

  if(!volume_.is_open()) {
    BOOST_THROW_EXCEPTION(std::runtime_error("Failed to open volume"));
  }

  try {
    load_boot_sector();
    load_mft();
  }
  catch(...) {
    close();
    throw;
  }
}

void MftParser::close() {
  volume_.close();
}

std::uint64_t MftParser::count() const {
  return mft_record_count_ + 16; // +16 for special files.
}

std::vector<MftRecord> MftParser::read_all() const {
  MftReader reader(*this);
  std::vector<MftRecord> ret;
  ret.reserve(std::max<std::uint64_t>(count(), 256));
  while(reader.read(ret) == MftReader::NotFinished) {
    ret.reserve(ret.size() + std::max<std::size_t>(ret.size() / 2, 1024));
  }
  return ret;
}

void MftParser::load_boot_sector() {
  BootBlock boot_sector{};
  DWORD read_size = 0;
  if(!boost::winapi::ReadFile(
         volume_.handle(),
         &boot_sector,
         sizeof(boot_sector),
         &read_size,
         nullptr) ||
     read_size != sizeof(boot_sector)) {
    BOOST_THROW_EXCEPTION(std::runtime_error("Failed to read boot sector."));
  }

  if(std::memcmp("NTFS", boot_sector.Format, 4) != 0) {
    BOOST_THROW_EXCEPTION(std::runtime_error("Volume is not an NTFS drive"));
  }

  bytes_per_cluster_ = boot_sector.BytesPerSector * boot_sector.SectorsPerCluster;

  if(boot_sector.ClustersPerFileRecord > 0) {
    bytes_per_file_record_ = boot_sector.ClustersPerFileRecord *
                             static_cast<std::uint64_t>(bytes_per_cluster_);
  }
  else {
    bytes_per_file_record_ = std::uint64_t(1)
                             << (-boot_sector.ClustersPerFileRecord);
  }

  mft_location_ = boot_sector.MftStartLcn * bytes_per_cluster_;
}

void MftParser::load_mft() {
  boost::winapi::LARGE_INTEGER_ offset;
  offset.QuadPart = static_cast<boost::winapi::LONGLONG_>(mft_location_);
  boost::winapi::SetFilePointerEx(volume_.handle(), offset, nullptr, FILE_BEGIN);
  mft_buffer_.resize(bytes_per_cluster_);
  DWORD read_size = 0;
  if(!boost::winapi::ReadFile(
         volume_.handle(),
         mft_buffer_.data(),
         bytes_per_cluster_,
         &read_size,
         nullptr)) {
    BOOST_THROW_EXCEPTION(std::runtime_error("Failed to read MFT"));
  }

  if(read_size < sizeof(MftFileRecord)) {
    BOOST_THROW_EXCEPTION(
        std::runtime_error("Failed to read MFT file record header"));
  }

  auto const* file = file_record_from_buffer(
      mft_buffer_.data(),
      bytes_per_file_record_);
  if(!file) {
    BOOST_THROW_EXCEPTION(
        std::runtime_error("Failed to read MFT as Ntfs file"));
  }

  auto const* data_attrib = find_attribute(file, MftAttributeType::Data);
  auto const* bitmap_attrib = find_attribute(file, MftAttributeType::Bitmap);
  if(!data_attrib || !bitmap_attrib) {
    BOOST_THROW_EXCEPTION(
        std::runtime_error("Failed to find applicable attributes."));
  }

  mft_ = to_nonresident(data_attrib);
  if(!mft_) {
    BOOST_THROW_EXCEPTION(std::runtime_error("MFT data attribute is invalid."));
  }
  mft_size_ = mft_->DataSize;
  BOOST_ASSERT(mft_size_ % bytes_per_file_record_ == 0);
  mft_record_count_ = mft_size_ / bytes_per_file_record_;
  BOOST_ASSERT(bytes_per_cluster_ % bytes_per_file_record_ == 0);
  auto const records_per_cluster = bytes_per_cluster_ / bytes_per_file_record_;
  BOOST_ASSERT(records_per_cluster <= std::numeric_limits<std::uint32_t>::max());
  records_per_cluster_ = static_cast<std::uint32_t>(records_per_cluster);
}

MftReader::MftReader(MftParser const& parser)
    : parser_(&parser)
    , run_(parser.mft_)
    , run_reader_(parser) {
  BOOST_ASSERT(parser.is_open());
  clusters_remaining_ = parser.mft_->LastVcn + 1;
  run_start_record_id_ = 0;
  if(run_.size() > 0 && run_.logical_cluster() != 0) {
    run_reader_.begin(run_, run_start_record_id_);
  }
}

void MftReader::process_record(
    MftFileRecord const& record,
    MftRecordId slot_id,
    std::vector<MftRecord>& dest) {
  MftRecordId const base_ref = record.BaseFileRecord & kMftRecordIndexMask;
  bool const is_extension = base_ref != 0;
  MftRecordId const base_id = is_extension ? base_ref : slot_id;

  bool has_attribute_list = false;
  bool has_std_info = false;
  bool has_data = false;
  bool is_link = false;
  std::time_t std_created = 0;
  std::time_t std_accessed = 0;
  std::time_t std_modified = 0;
  std::uint64_t data_size = 0;

  NameLink primary_link;
  bool has_primary_link = false;
  NameLink fallback_dos_link;
  bool has_fallback_dos = false;
  std::vector<NameLink> extra_links;

  for(AttributeList attributes(record); attributes.current(); attributes.next()) {
    auto const* attrib = attributes.current();
    switch(attrib->Type) {
      case MftAttributeType::AttributeList: {
        has_attribute_list = true;
        break;
      }
      case MftAttributeType::StandardInformation: {
        if(auto const* si = to_standard_info(to_resident(attrib))) {
          has_std_info = true;
          std_created = filetime_to_time_t(si->CreationTime);
          std_modified = filetime_to_time_t(si->LastWriteTime);
          std_accessed = filetime_to_time_t(si->LastAccessTime);
        }
        break;
      }
      case MftAttributeType::FileName: {
        auto const* na = to_filename(to_resident(attrib));
        if(!na || na->NameLength == 0) {
          continue;
        }
        NameLink link;
        link.parent = na->DirectoryRecordId & kMftRecordIndexMask;
        link.name = boost::nowide::narrow(na->Name, na->NameLength);
        link.created = filetime_to_time_t(na->CreationTime);
        link.modified = filetime_to_time_t(na->LastWriteTime);
        link.accessed = filetime_to_time_t(na->LastAccessTime);
        link.dos_only = (na->Namespace == MftFilenameAttribute::NameSpace::Dos);

        if(is_extension || has_attribute_list) {
          extra_links.push_back(std::move(link));
        }
        else if(link.dos_only) {
          if(!has_fallback_dos) {
            fallback_dos_link = std::move(link);
            has_fallback_dos = true;
          }
        }
        else if(!has_primary_link) {
          primary_link = std::move(link);
          has_primary_link = true;
        }
        else {
          extra_links.push_back(std::move(link));
        }
        break;
      }
      case MftAttributeType::Data: {
        // Only the unnamed default data stream represents the file's size;
        // named Alternate Data Streams (e.g. :Zone.Identifier or $BadClus:$Bad)
        // do not.
        if(attrib->NameLength != 0) {
          break;
        }
        if(auto const* nonres = to_nonresident(attrib)) {
          if(nonres->FirstVcn == 0) {
            has_data = true;
            data_size = nonres->DataSize;
          }
        }
        else if(auto const* res = to_resident(attrib)) {
          has_data = true;
          data_size = res->ValueLength;
        }
        break;
      }
      case MftAttributeType::ReparsePoint: {
        if(auto const* res = to_resident(attrib);
           res && res->ValueLength >= sizeof(std::uint32_t)) {
          std::uint32_t const tag = *offset_cast<std::uint32_t>(res, res->ValueOffset);
          if((tag & kReparseTagNameSurrogateBit) != 0) {
            is_link = true;
          }
        }
        break;
      }
      default:
        break;
    }
  }

  bool const is_directory = daily::any(
      record.Flags & MftFileRecord::Flag::Directory);

  if(is_extension || has_attribute_list) {
    SplitEntry& split = split_entries_[base_id];
    if(!is_extension) {
      split.has_base = true;
      split.directory = is_directory;
    }
    if(is_link) {
      split.is_link = true;
    }
    if(has_std_info) {
      split.has_std_info = true;
      split.created = std_created;
      split.modified = std_modified;
      split.accessed = std_accessed;
    }
    if(has_data) {
      split.has_data = true;
      split.size = data_size;
    }
    if(has_primary_link) {
      split.links.push_back(std::move(primary_link));
    }
    if(has_fallback_dos) {
      split.links.push_back(std::move(fallback_dos_link));
    }
    for(auto& link : extra_links) {
      split.links.push_back(std::move(link));
    }
    return;
  }

  auto emit_link = [&](NameLink& link) {
    if(link.name.empty()) {
      return;
    }
    MftRecord rec;
    rec.id = base_id;
    rec.parent = link.parent;
    rec.created = has_std_info ? std_created : link.created;
    rec.modified = has_std_info ? std_modified : link.modified;
    rec.accessed = has_std_info ? std_accessed : link.accessed;
    rec.size = is_directory ? 0 : data_size;
    rec.name = std::move(link.name);
    rec.directory = is_directory;
    rec.is_link = is_link;
    if(dest.size() < dest.capacity()) {
      dest.push_back(std::move(rec));
    }
    else {
      pending_.push_back(std::move(rec));
    }
  };

  if(has_primary_link) {
    emit_link(primary_link);
    for(auto& link : extra_links) {
      emit_link(link);
    }
  }
  else if(has_fallback_dos) {
    emit_link(fallback_dos_link);
  }
}

void MftReader::flush_split_entries() {
  for(auto& [id, split] : split_entries_) {
    if(!split.has_base || split.links.empty()) {
      continue;
    }
    bool const has_non_dos = std::ranges::any_of(
        split.links,
        [](NameLink const& l) { return !l.dos_only; });
    for(auto& link : split.links) {
      if((has_non_dos && link.dos_only) || link.name.empty()) {
        continue;
      }
      MftRecord rec;
      rec.id = id;
      rec.parent = link.parent;
      rec.created = split.has_std_info ? split.created : link.created;
      rec.modified = split.has_std_info ? split.modified : link.modified;
      rec.accessed = split.has_std_info ? split.accessed : link.accessed;
      rec.size = split.directory ? 0 : split.size;
      rec.name = std::move(link.name);
      rec.directory = split.directory;
      rec.is_link = split.is_link;
      pending_.push_back(std::move(rec));
      // Directories never have multiple hard links.
      if(split.directory) {
        break;
      }
    }
  }
  split_entries_.clear();
}

MftReader::ReadOpStatus MftReader::read(std::vector<MftRecord>& dest) {
  BOOST_ASSERT(dest.size() != dest.capacity());

  auto drain_pending = [&]() {
    while(!pending_.empty() && dest.size() < dest.capacity()) {
      dest.push_back(std::move(pending_.front()));
      pending_.pop_front();
    }
    return dest.size() == dest.capacity();
  };

  if(drain_pending()) {
    return ReadOpStatus::NotFinished;
  }

  while(clusters_remaining_ > 0) {
    if(run_.size() == 0) {
      clusters_remaining_ = 0;
      break;
    }

    if(run_.logical_cluster() == 0) {
      std::uint64_t const consumed = std::min(clusters_remaining_, run_.size());
      clusters_remaining_ -= consumed;
      run_start_record_id_ += consumed * parser_->records_per_cluster_;
      if(clusters_remaining_ > 0) {
        run_ = run_.next();
        if(run_.size() > 0 && run_.logical_cluster() != 0) {
          run_reader_.begin(run_, run_start_record_id_);
        }
      }
      continue;
    }

    MftRecordId slot_id = 0;
    while(auto const* record = run_reader_.next_record(slot_id)) {
      if(slot_id >= parser_->mft_record_count_) {
        clusters_remaining_ = 0;
        break;
      }
      process_record(*record, slot_id, dest);
      if(dest.size() == dest.capacity()) {
        return ReadOpStatus::NotFinished;
      }
    }

    if(clusters_remaining_ == 0) {
      break;
    }

    std::uint64_t const consumed = std::min(clusters_remaining_, run_.size());
    clusters_remaining_ -= consumed;
    run_start_record_id_ += consumed * parser_->records_per_cluster_;
    if(clusters_remaining_ > 0) {
      run_ = run_.next();
      if(run_.size() > 0 && run_.logical_cluster() != 0) {
        run_reader_.begin(run_, run_start_record_id_);
      }
    }
  }

  if(!split_flushed_) {
    split_flushed_ = true;
    flush_split_entries();
  }

  if(drain_pending()) {
    return ReadOpStatus::NotFinished;
  }

  return pending_.empty() ? ReadOpStatus::Finished : ReadOpStatus::NotFinished;
}

MftReader::DataRun::DataRun(MftNonResidentAttributeHeader const* mft)
    : DataRun(offset_cast<std::uint8_t>(mft, mft->RunArrayOffset), 0) {
}

std::uint64_t MftReader::DataRun::size() const {
  return length_;
}

std::uint64_t MftReader::DataRun::logical_cluster() const {
  return static_cast<std::uint64_t>(offset_);
}

MftReader::DataRun MftReader::DataRun::next() const {
  return DataRun(run_, offset_);
}

MftReader::DataRun::DataRun(std::uint8_t const* run, std::int64_t offset)
    : run_(run) {
  if(!run_ || *run_ == 0) {
    return;
  }
  std::uint8_t const length_length = (*run_) & 0xf;
  std::uint8_t const offset_length = ((*run_) >> 4) & 0xf;
  ++run_;

  for(int i = 0; i < length_length; ++i) {
    length_ |= std::uint64_t(*run_) << (8 * i);
    ++run_;
  }

  if(offset_length == 0) {
    // Sparse run.
    offset_ = 0;
    return;
  }

  // Sign-extend from the most significant byte of the signed cluster delta.
  std::int64_t delta = static_cast<std::int8_t>(run_[offset_length - 1]);
  delta = static_cast<std::int64_t>(
      static_cast<std::uint64_t>(delta) << (8 * (offset_length - 1)));
  for(int i = 0; i < offset_length - 1; ++i) {
    delta |= static_cast<std::int64_t>(std::uint64_t(*run_) << (8 * i));
    ++run_;
  }
  ++run_;

  offset_ = offset + delta;
}

MftReader::DataRunReader::DataRunReader(MftParser const& parser)
    : parser_(&parser) {
}

void MftReader::DataRunReader::begin(DataRun const& run, MftRecordId start_record_id) {
  boost::winapi::LARGE_INTEGER_ offset;
  offset.QuadPart = static_cast<boost::winapi::LONGLONG_>(
      run.logical_cluster() * parser_->bytes_per_cluster_);
  boost::winapi::SetFilePointerEx(parser_->volume_.handle(), offset, nullptr, FILE_BEGIN);

  constexpr std::uint32_t kClustersPerRead = 1024;
  bytes_per_read_ = kClustersPerRead * parser_->bytes_per_cluster_;
  bytes_per_file_record_ = parser_->bytes_per_file_record_;
  run_bytes_remaining_ = run.size() * parser_->bytes_per_cluster_;
  next_record_id_ = start_record_id;
  next_buffer();
}

MftFileRecord const* MftReader::DataRunReader::next_record(MftRecordId& record_id) {
  auto e = buffer_.end();
  while(true) {
    if(cursor_ == e) {
      if(run_bytes_remaining_) {
        next_buffer();
        e = buffer_.end();
      }
      else {
        return nullptr;
      }
    }

    while(cursor_ != e) {
      std::byte* const slot_ptr = std::addressof(*cursor_);
      cursor_ += static_cast<std::ptrdiff_t>(bytes_per_file_record_);
      MftRecordId const current_id = next_record_id_++;

      auto const* raw = reinterpret_cast<MftFileRecord const*>(slot_ptr);
      if(daily::empty(raw->Flags & MftFileRecord::Flag::InUse)) {
        continue;
      }
      MftFileRecord const* record = file_record_from_buffer(
          slot_ptr,
          bytes_per_file_record_);
      if(!record) {
        continue;
      }
      record_id = current_id;
      return record;
    }
  }
}

void MftReader::DataRunReader::next_buffer() {
  auto const read_size = std::min<std::uint64_t>(bytes_per_read_, run_bytes_remaining_);
  buffer_.resize(static_cast<std::size_t>(read_size));
  DWORD bytes_read = 0;
  if(!boost::winapi::ReadFile(
         parser_->volume_.handle(),
         buffer_.data(),
         static_cast<DWORD>(buffer_.size()),
         &bytes_read,
         nullptr)) {
    BOOST_THROW_EXCEPTION(std::runtime_error("Failed to read MFT"));
  }

  if(bytes_read != buffer_.size()) {
    BOOST_THROW_EXCEPTION(
        std::runtime_error("Failed to read correct number of bytes."));
  }

  cursor_ = buffer_.begin();
  run_bytes_remaining_ -= read_size;
}

} // namespace ntfs
