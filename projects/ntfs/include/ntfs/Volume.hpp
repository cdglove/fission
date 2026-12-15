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
#ifndef NFTS_VOLUME_HPP
#define NFTS_VOLUME_HPP
#pragma once

#include "ntfs/Config.hpp" // IWYU pragma: associated

#include <boost/winapi/basic_types.hpp>
#include <optional>
#include <string>
#include <string_view>

namespace ntfs {

class Volume {
 public:
  Volume() = default;
  Volume(std::wstring volume);
  Volume(Volume const&) = delete;
  Volume(Volume&&) noexcept;
  ~Volume();

  Volume& operator=(Volume const&) = delete;
  Volume& operator=(Volume&&) noexcept;

  void open(std::wstring volume);
  void close();

  bool is_open() const {
    return handle() != nullptr;
  }

  boost::winapi::HANDLE_ handle() const {
    return drive_;
  }

  std::wstring_view volume() const {
    return volume_;
  }

 private:
  boost::winapi::HANDLE_ drive_ = nullptr;
  std::wstring volume_;
};

std::wstring volume_name_from_root(std::string const& root);

// Returns the volume mount point (e.g. L"C:\\") containing path, or nullopt.
std::optional<std::wstring> volume_root_from_path(std::string_view path);

// Returns the raw volume device path (e.g. L"\\\\?\\Volume{...}" or
// L"\\\\?\\C:") for opening with Volume::open, or nullopt.
std::optional<std::wstring> volume_device_from_path(std::string_view path);

} // namespace ntfs

#endif // NFTS_VOLUME_HPP