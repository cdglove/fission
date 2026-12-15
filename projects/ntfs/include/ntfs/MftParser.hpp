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
#ifndef NTFS_MFTPARSER_HPP
#define NTFS_MFTPARSER_HPP

#include "ntfs/Config.hpp" // IWYU pragma: associated

#include <boost/unordered/unordered_flat_map.hpp>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <deque>
#include <string>
#include <vector>

#include "ntfs/Volume.hpp"

namespace ntfs {

using MftRecordId = std::uint64_t;

struct MftRecord {
  MftRecordId id = 0;
  MftRecordId parent = 0;
  std::time_t created = 0;
  std::time_t accessed = 0;
  std::time_t modified = 0;
  std::uint64_t size = 0;
  std::string name;
  bool directory = false;
  bool is_link = false;

  template <typename Ar>
  void serialize(Ar& ar, unsigned /* version */) {
    ar & id;
    ar & parent;
    ar & created;
    ar & accessed;
    ar & modified;
    ar & size;
    ar & name;
    ar & directory;
    ar & is_link;
  }
};

class MftParser {
 public:
  MftParser();
  MftParser(MftParser const&) = delete;
  MftParser(MftParser&&) noexcept = default;
  ~MftParser();

  MftParser& operator=(MftParser const&) = delete;
  MftParser& operator=(MftParser&&) noexcept = default;

  void open(std::wstring volume);
  void close();
  std::uint64_t count() const;
  std::vector<MftRecord> read_all() const;

  bool is_open() const {
    return volume_.is_open();
  }

 private:
  friend class MftReader;
  void load_boot_sector();
  void load_mft();

  Volume volume_;
  std::uint32_t bytes_per_cluster_ = 0;
  std::uint64_t bytes_per_file_record_ = 0;
  std::uint32_t records_per_cluster_ = 0;
  std::vector<std::byte> mft_buffer_;
  struct MftNonResidentAttributeHeader const* mft_ = nullptr;
  std::uint64_t mft_location_ = 0;
  std::uint64_t mft_size_ = 0;
  std::uint64_t mft_record_count_ = 0;
};

class MftReader {
 public:
  enum ReadOpStatus {
    NotFinished,
    Finished,
  };

  explicit MftReader(MftParser const& parser);
  ReadOpStatus read(std::vector<MftRecord>& dest);

 private:
  struct NameLink {
    MftRecordId parent = 0;
    std::string name;
    std::time_t created = 0;
    std::time_t accessed = 0;
    std::time_t modified = 0;
    bool dos_only = false;
  };

  struct SplitEntry {
    bool has_base = false;
    bool directory = false;
    bool is_link = false;
    bool has_std_info = false;
    bool has_data = false;
    std::time_t created = 0;
    std::time_t accessed = 0;
    std::time_t modified = 0;
    std::uint64_t size = 0;
    std::vector<NameLink> links;
  };

  class DataRun {
   public:
    explicit DataRun(struct MftNonResidentAttributeHeader const* mft);
    std::uint64_t size() const;
    std::uint64_t logical_cluster() const;
    DataRun next() const;

   private:
    DataRun(std::uint8_t const* run, std::int64_t offset);
    std::uint64_t length_ = 0;
    std::int64_t offset_ = 0;
    std::uint8_t const* run_ = nullptr;
  };

  class DataRunReader {
   public:
    explicit DataRunReader(MftParser const& parser);
    void begin(DataRun const& run, MftRecordId start_record_id);
    struct MftFileRecord const* next_record(MftRecordId& record_id);

   private:
    void next_buffer();
    MftParser const* parser_ = nullptr;
    std::vector<std::byte> buffer_;
    std::vector<std::byte>::iterator cursor_;
    std::uint32_t bytes_per_read_ = 0;
    std::uint64_t run_bytes_remaining_ = 0;
    std::uint64_t bytes_per_file_record_ = 0;
    MftRecordId next_record_id_ = 0;
  };

  void process_record(
      struct MftFileRecord const& record,
      MftRecordId slot_id,
      std::vector<MftRecord>& dest);
  void flush_split_entries();

  MftParser const* parser_ = nullptr;
  DataRun run_;
  DataRunReader run_reader_;
  std::uint64_t clusters_remaining_ = 0;
  MftRecordId run_start_record_id_ = 0;
  std::deque<MftRecord> pending_;
  boost::unordered::unordered_flat_map<MftRecordId, SplitEntry> split_entries_;
  bool split_flushed_ = false;
};

} // namespace ntfs

#endif // NTFS_MFTPARSER_HPP
