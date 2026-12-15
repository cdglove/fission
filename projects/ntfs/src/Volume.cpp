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

#include "ntfs/Volume.hpp"

#include <windows.h>

#include <array>
#include <boost/core/exchange.hpp>
#include <boost/nowide/convert.hpp>
#include <boost/winapi/access_rights.hpp>
#include <boost/winapi/file_management.hpp>
#include <boost/winapi/handles.hpp>
#include <cwchar>
#include <cwctype>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace ntfs {

Volume::Volume(std::wstring volume) {
  open(std::move(volume));
}

Volume::~Volume() {
  close();
}

Volume::Volume(Volume&& other) noexcept
    : volume_(std::move(other.volume_)) {
  drive_ = boost::exchange(other.drive_, nullptr);
}

Volume& Volume::operator=(Volume&& other) noexcept {
  if(this != &other) {
    close();
    volume_ = std::move(other.volume_);
    drive_ = boost::exchange(other.drive_, nullptr);
  }
  return *this;
}

void Volume::open(std::wstring volume) {
  close();
  volume_ = std::move(volume);
  drive_ = boost::winapi::CreateFileW(
      volume_.c_str(),
      boost::winapi::GENERIC_READ_,
      boost::winapi::FILE_SHARE_READ_ | boost::winapi::FILE_SHARE_WRITE_ |
          boost::winapi::FILE_SHARE_DELETE_,
      nullptr,
      boost::winapi::OPEN_EXISTING_,
      boost::winapi::FILE_FLAG_NO_BUFFERING_,
      nullptr);
  if(drive_ == boost::winapi::INVALID_HANDLE_VALUE_) {
    drive_ = nullptr;
  }
}

void Volume::close() {
  if(drive_) {
    boost::winapi::CloseHandle(drive_);
    drive_ = nullptr;
  }
}

std::wstring volume_name_from_root(std::string const& root) {
  auto volume = std::wstring(L"\\\\?\\");
  volume += boost::nowide::widen(root);
  while(!volume.empty() && volume.back() != L':') {
    volume.pop_back();
  }
  return volume;
}

std::optional<std::wstring> volume_root_from_path(std::string_view path) {
  if(path.empty()) {
    return std::nullopt;
  }
  std::wstring wide = boost::nowide::widen(path.data(), path.size());
  for(wchar_t& c : wide) {
    if(c == L'/') {
      c = L'\\';
    }
  }
  // Bare drive "C:" resolves relative to the process's current directory on C:
  // unless given a trailing backslash.
  if(wide.size() == 2 && wide[1] == L':' && std::iswalpha(wide[0])) {
    wide.push_back(L'\\');
  }
  std::array<wchar_t, MAX_PATH + 1> root_buf{};
  if(!GetVolumePathNameW(
         wide.c_str(),
         root_buf.data(),
         static_cast<DWORD>(root_buf.size()))) {
    return std::nullopt;
  }
  std::wstring root(root_buf.data());
  if(root.empty()) {
    return std::nullopt;
  }
  return root;
}

std::optional<std::wstring> volume_device_from_path(std::string_view path) {
  auto root = volume_root_from_path(path);
  if(!root) {
    return std::nullopt;
  }
  std::array<wchar_t, 64> guid_buf{};
  if(GetVolumeNameForVolumeMountPointW(
         root->c_str(),
         guid_buf.data(),
         static_cast<DWORD>(guid_buf.size()))) {
    std::wstring device(guid_buf.data());
    while(!device.empty() && device.back() == L'\\') {
      device.pop_back();
    }
    if(!device.empty()) {
      return device;
    }
  }
  if(root->size() >= 2 && (*root)[1] == L':' && std::iswalpha((*root)[0])) {
    std::wstring device = L"\\\\?\\";
    device.push_back(static_cast<wchar_t>(std::towupper((*root)[0])));
    device.push_back(L':');
    return device;
  }
  return std::nullopt;
}

} // namespace ntfs
