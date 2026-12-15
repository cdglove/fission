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

#include "fsdb/PathStat.hpp" // IWYU pragma: associated

#include "Time.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Path.hpp"
#include "fsdb/Record.hpp"

#include <windows.h>
#include <boost/nowide/convert.hpp>

namespace fsdb {

struct PathStat::Storage {
  PathStatOptions options;
};

PathStat::PathStat(PathStatOptions const& options) {
  static_assert(sizeof(storage_) >= sizeof(Storage));
  Storage* storage = std::construct_at(get_storage());
  storage->options = options;
}

PathStat::~PathStat() {
  get_storage()->~Storage();
}

namespace {

#ifndef IO_REPARSE_TAG_AF_UNIX
#  define IO_REPARSE_TAG_AF_UNIX 0x80000023L
#endif

// Only files have a size, as on macOS. Unix domain sockets are files with
// a reparse tag, so finding them needs a second call, but only for reparse
// points.
bool has_file_size(std::wstring const& wpath, DWORD attributes) {
  if(attributes & FILE_ATTRIBUTE_DIRECTORY) {
    return false;
  }
  if(!(attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
    return true;
  }
  WIN32_FIND_DATAW data;
  HANDLE find = FindFirstFileExW(
      wpath.c_str(),
      FindExInfoBasic,
      &data,
      FindExSearchNameMatch,
      nullptr,
      0);
  if(find == INVALID_HANDLE_VALUE) {
    return true;
  }
  FindClose(find);
  return data.dwReserved0 != static_cast<DWORD>(IO_REPARSE_TAG_AF_UNIX);
}

} // namespace

RecordProperties PathStat::stat(Path const& path) const {
  PathStatOptions const& opts = get_storage()->options;
  RecordProperties props("");

  std::wstring wpath = boost::nowide::widen(path.data(), path.size());

  // Bypass the 260 character MAX_PATH limitation
  if(wpath.length() >= MAX_PATH && wpath.compare(0, 4, L"\\\\?\\") != 0) {
    std::replace(wpath.begin(), wpath.end(), L'/', L'\\');
    wpath.insert(0, L"\\\\?\\");
  }

  WIN32_FILE_ATTRIBUTE_DATA wfad;
  if(!GetFileAttributesExW(wpath.c_str(), GetFileExInfoStandard, &wfad)) {
    return props;
  }

  if(opts.size() && has_file_size(wpath, wfad.dwFileAttributes)) {
    props.size(
        (static_cast<std::uint64_t>(wfad.nFileSizeHigh) << 32) | wfad.nFileSizeLow);
  }

  if(opts.created_date()) {
    props.created(filetime_to_time_t(wfad.ftCreationTime));
  }

  if(opts.modified_date()) {
    props.modified(filetime_to_time_t(wfad.ftLastWriteTime));
  }

  if(opts.accessed_date()) {
    props.accessed(filetime_to_time_t(wfad.ftLastAccessTime));
  }

  return props;
}
} // namespace fsdb