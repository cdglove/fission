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
#ifndef FISSION_VOLUMEINFORMATION_HPP
#define FISSION_VOLUMEINFORMATION_HPP
#pragma once

#include <cstdint>
#include <utility>
#include <vector>

#include <boost/filesystem/path.hpp>

namespace boost::serialization {
class access;
} // namespace boost::serialization

// The filesystems Fission tells apart. Others are Unknown.
enum class FileSystemKind {
  Unknown,
  Ntfs,
  Fat,
  Fat32,
  AppleFs,
};

// Where a location is, which decides whether it's indexed by default.
enum class VolumeKind : std::uint8_t {
  Internal,
  External,
  Network,
  CloudStorage
};

// Properties of a volume's drive, as bits of VolumeInformation::flags.
namespace VolumeFlags {
enum : std::uint32_t {
  Removable = 1 << 1,
  Ejectable = 1 << 2,
  ReadOnly = 1 << 3,
};
} // namespace VolumeFlags

// A mounted volume or cloud storage folder that Fission can index. The
// mount_point() of a cloud storage folder is the folder's path.
class VolumeInformation {
 public:
  VolumeInformation() = default;
  VolumeInformation(
      boost::filesystem::path name,
      boost::filesystem::path mount_point,
      VolumeKind kind,
      FileSystemKind type,
      std::uint32_t id,
      std::uint32_t flags)
      : name_(std::move(name))
      , mount_point_(std::move(mount_point))
      , kind_(kind)
      , type_(type)
      , id_(id)
      , flags_(flags) {
  }

  bool operator==(VolumeInformation const&) const = default;

  boost::filesystem::path const& name() const {
    return name_;
  }

  boost::filesystem::path const& mount_point() const {
    return mount_point_;
  }

  VolumeKind kind() const {
    return kind_;
  }

  FileSystemKind type() const {
    return type_;
  }

  // An id the system gives the volume, such as its serial number or a hash
  // of its UUID, which tells volumes apart.
  std::uint32_t id() const {
    return id_;
  }

  // VolumeFlags.
  std::uint32_t flags() const {
    return flags_;
  }

 private:
  friend class boost::serialization::access;
  template <typename Archive>
  void serialize(Archive& ar, unsigned int /* version */) {
    ar & name_;
    ar & mount_point_;
    ar & kind_;
    ar & type_;
    ar & id_;
    ar & flags_;
  }

  boost::filesystem::path name_;
  boost::filesystem::path mount_point_;
  VolumeKind kind_ = VolumeKind::Internal;
  FileSystemKind type_ = FileSystemKind::Unknown;
  std::uint32_t id_ = 0;
  std::uint32_t flags_ = 0;
};

// The volumes mounted now and the cloud storage folders. Throws if they can't be listed.
std::vector<VolumeInformation> load_volumes();

#endif // FISSION_VOLUMEINFORMATION_HPP
