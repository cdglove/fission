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
#ifdef _WIN32
#  define NOMINMAX            1
#  define WIN32_LEAN_AND_MEAN 1
#endif

#include "fission/ui/VolumeInformation.hpp"

#include <algorithm>
#include <cstdint>
#include <cwchar>
#include <functional>
#include <iterator>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <boost/predef.h>
#include <boost/scope_exit.hpp>

#include "absl/log/log.h"
#include "fission/ui/Utility.hpp"

// clang-format off
#if BOOST_OS_WINDOWS
#  include <windows.h>
#  include <winioctl.h>
#  if FISSION_HAVE_CFAPI
#    include <winternl.h> // cfapi.h uses NTSTATUS, which windows.h doesn't define.
#    include <cfapi.h>
#  endif
#  include <sddl.h> // for ConvertSidToStringSidW
#  include <boost/nowide/convert.hpp>
#elif !defined(__APPLE__)
#  define FISSION_SUPPORT_POSIXVOLUMESNOOP 0
#endif
// clang-format on

#if FISSION_SUPPORT_POSIXVOLUMESNOOP
#  include <fstab.h>
#  include <sys/mount.h>
#  include <sys/param.h>
#  include <sys/ucred.h>
#  include <span>
#endif

#if BOOST_OS_LINUX
#  include <fcntl.h>
#  include <mntent.h>
#  include <sys/stat.h>
#  include <sys/sysmacros.h> // for major and minor
#  include <sys/vfs.h>       // for statfs
#  include <unistd.h>
#  include <climits>
#  include <cstdlib>
#  include <fstream>
#  include <string_view>
#endif

#if BOOST_OS_MACOS
#  include "darwin/VolumeInformationNSFileManager.hpp"
#endif

namespace {

#if BOOST_OS_WINDOWS
FileSystemKind filesystemtype_from_string(std::wstring_view s) {
  if(s == L"FAT") {
    return FileSystemKind::Fat;
  }

  if(s == L"FAT32") {
    return FileSystemKind::Fat32;
  }

  if(s == L"NTFS") {
    return FileSystemKind::Ntfs;
  }

  // Others, such as exFAT, aren't told apart.
  return FileSystemKind::Unknown;
}
#endif

#if !BOOST_OS_WINDOWS
FileSystemKind filesystemtype_from_string(std::string_view s) {
  if(s == "apfs") {
    return FileSystemKind::AppleFs;
  }

  if(s == "FAT") {
    return FileSystemKind::Fat;
  }

  if(s == "NTFS") {
    return FileSystemKind::Ntfs;
  }

  return FileSystemKind::Unknown;
}
#endif

#if BOOST_OS_WINDOWS
// Whether a fixed volume is really on an external or virtual disk. The volume
// name is a \\?\Volume{...}\ path.
VolumeKind fixed_volume_kind(std::wstring_view volume_name) {
  // CreateFileW wants the volume's device name, without the trailing backslash.
  std::wstring device(volume_name);
  while(!device.empty() && device.back() == L'\\') {
    device.pop_back();
  }

  HANDLE const handle = CreateFileW(
      device.c_str(),
      0,
      FILE_SHARE_READ | FILE_SHARE_WRITE,
      nullptr,
      OPEN_EXISTING,
      0,
      nullptr);
  if(handle == INVALID_HANDLE_VALUE) {
    VLOG(1) << "Couldn't open " << boost::nowide::narrow(device)
            << " to find its bus type: error " << GetLastError();
    return VolumeKind::Internal;
  }

  BOOST_SCOPE_EXIT_ALL(&) {
    CloseHandle(handle);
  };

  STORAGE_PROPERTY_QUERY query{};
  query.PropertyId = StorageDeviceProperty;
  query.QueryType = PropertyStandardQuery;

  // The descriptor is followed by variable length strings, so leave room.
  alignas(STORAGE_DEVICE_DESCRIPTOR) char buffer[1024] = {};
  DWORD returned = 0;
  if(!DeviceIoControl(
         handle,
         IOCTL_STORAGE_QUERY_PROPERTY,
         &query,
         sizeof(query),
         buffer,
         sizeof(buffer),
         &returned,
         nullptr) ||
     returned < sizeof(STORAGE_DEVICE_DESCRIPTOR)) {
    VLOG(1) << "IOCTL_STORAGE_QUERY_PROPERTY failed for "
            << boost::nowide::narrow(device) << ": error " << GetLastError();
    return VolumeKind::Internal;
  }

  auto const& descriptor = *reinterpret_cast<STORAGE_DEVICE_DESCRIPTOR const*>(
      buffer);
  switch(descriptor.BusType) {
    case BusTypeUsb:
    case BusType1394:
    case BusTypeSd:
    case BusTypeMmc:
    // Disk images, such as mounted VHDs and ISOs.
    case BusTypeFileBackedVirtual:
    case BusTypeVirtual:
      return VolumeKind::External;
    default:
      break;
  }

  return descriptor.RemovableMedia ? VolumeKind::External : VolumeKind::Internal;
}

bool directory_exists(std::wstring const& path) {
  DWORD const attributes = GetFileAttributesW(path.c_str());
  return attributes != INVALID_FILE_ATTRIBUTES &&
         (attributes & FILE_ATTRIBUTE_DIRECTORY);
}

std::optional<std::wstring> read_registry_string(HKEY key, wchar_t const* value_name) {
  DWORD size = 0;
  if(RegGetValueW(key, nullptr, value_name, RRF_RT_REG_SZ, nullptr, nullptr, &size) !=
         ERROR_SUCCESS ||
     size == 0) {
    return std::nullopt;
  }

  std::wstring value(size / sizeof(wchar_t) + 1, L'\0');
  size = static_cast<DWORD>(value.size() * sizeof(wchar_t));
  if(RegGetValueW(key, nullptr, value_name, RRF_RT_REG_SZ, nullptr, value.data(), &size) !=
     ERROR_SUCCESS) {
    return std::nullopt;
  }

  // The value is null terminated, and might have had no room for more.
  value.resize(std::wcslen(value.c_str()));
  return value;
}

// The current user's SID as a string, or empty if it can't be found.
std::wstring current_user_sid() {
  HANDLE token = nullptr;
  if(!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
    return {};
  }

  BOOST_SCOPE_EXIT_ALL(&) {
    CloseHandle(token);
  };

  DWORD size = 0;
  GetTokenInformation(token, TokenUser, nullptr, 0, &size);
  if(size == 0) {
    return {};
  }

  std::vector<char> buffer(size);
  if(!GetTokenInformation(token, TokenUser, buffer.data(), size, &size)) {
    return {};
  }

  wchar_t* sid_string = nullptr;
  if(!ConvertSidToStringSidW(
         reinterpret_cast<TOKEN_USER*>(buffer.data())->User.Sid,
         &sid_string)) {
    return {};
  }

  std::wstring result(sid_string);
  LocalFree(sid_string);
  return result;
}

// The name of the cloud provider that manages the folder, such as OneDrive,
// if the Cloud Files API says one does. A folder that was registered, but
// whose provider was removed or reset, isn't managed by anything.
std::optional<std::wstring> sync_root_provider_name(
    [[maybe_unused]] std::wstring const& path) {
#  if FISSION_HAVE_CFAPI
  CF_SYNC_ROOT_PROVIDER_INFO info{};
  DWORD returned = 0;
  if(FAILED(CfGetSyncRootInfoByPath(
         path.c_str(),
         CF_SYNC_ROOT_INFO_PROVIDER,
         &info,
         sizeof(info),
         &returned))) {
    return std::nullopt;
  }
  return std::wstring(info.ProviderName);
#  else
  return std::wstring{};
#  endif
}

// Adds the folders that cloud providers, such as OneDrive, manage for the
// current user. There's no Win32 function to list them, so the candidates are
// the sync roots registered in the registry, where the Windows Runtime's
// StorageProviderSyncRootManager finds them too, and each is confirmed with
// the Cloud Files API, which also names its provider.
void load_cloud_storage_win32(std::vector<VolumeInformation>& volumes) {
  std::wstring const sid = current_user_sid();
  if(sid.empty()) {
    LOG(WARNING) << "Couldn't find the current user's SID, so can't find cloud "
                    "storage";
    return;
  }

  HKEY root = nullptr;
  if(RegOpenKeyExW(
         HKEY_LOCAL_MACHINE,
         L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\"
         L"SyncRootManager",
         0,
         KEY_READ,
         &root) != ERROR_SUCCESS) {
    VLOG(1) << "No sync roots are registered";
    return;
  }

  BOOST_SCOPE_EXIT_ALL(&) {
    RegCloseKey(root);
  };

  std::vector<std::wstring> seen_paths;
  for(DWORD index = 0;; ++index) {
    wchar_t sync_root_id[512];
    DWORD id_length = static_cast<DWORD>(std::size(sync_root_id));
    LSTATUS const status = RegEnumKeyExW(
        root,
        index,
        sync_root_id,
        &id_length,
        nullptr,
        nullptr,
        nullptr,
        nullptr);
    if(status == ERROR_NO_MORE_ITEMS) {
      break;
    }

    if(status != ERROR_SUCCESS) {
      // Skip a name that's too long.
      if(status == ERROR_MORE_DATA) {
        continue;
      }
      break;
    }

    std::wstring const id(sync_root_id, id_length);

    HKEY sync_root = nullptr;
    if(RegOpenKeyExW(root, id.c_str(), 0, KEY_READ, &sync_root) != ERROR_SUCCESS) {
      continue;
    }

    BOOST_SCOPE_EXIT_ALL(&) {
      RegCloseKey(sync_root);
    };

    std::optional<std::wstring> path;
    HKEY user_roots = nullptr;
    if(RegOpenKeyExW(sync_root, L"UserSyncRoots", 0, KEY_READ, &user_roots) ==
       ERROR_SUCCESS) {
      path = read_registry_string(user_roots, sid.c_str());
      RegCloseKey(user_roots);
    }

    if(!path) {
      continue;
    }

    while(path->size() > 3 && path->back() == L'\\') {
      path->pop_back();
    }

    if(!directory_exists(*path)) {
      continue;
    }

    if(std::ranges::any_of(seen_paths, [&](std::wstring const& seen) {
         return _wcsicmp(seen.c_str(), path->c_str()) == 0;
       })) {
      continue;
    }
    seen_paths.push_back(*path);

    std::optional<std::wstring> name = sync_root_provider_name(*path);
    if(!name) {
      LOG(INFO) << "Skipping " << boost::nowide::narrow(*path)
                << ": no cloud provider manages it";
      continue;
    }
    if(name->empty()) {
      *name = path->substr(path->find_last_of(L'\\') + 1);
    }

    std::wstring root_path = path->substr(0, 3);
    std::wstring filesystem_name(MAX_PATH + 1, L'\0');
    if(!GetVolumeInformationW(
           root_path.c_str(),
           nullptr,
           0,
           nullptr,
           nullptr,
           nullptr,
           filesystem_name.data(),
           static_cast<DWORD>(filesystem_name.size()))) {
      filesystem_name.clear();
    }
    filesystem_name.resize(std::wcslen(filesystem_name.c_str()));

    VolumeInformation const& folder = volumes.emplace_back(
        *name,
        *path,
        VolumeKind::CloudStorage,
        filesystemtype_from_string(filesystem_name),
        static_cast<std::uint32_t>(std::hash<std::wstring>{}(*path)),
        0);

    LOG(INFO) << "Found cloud storage \"" << folder.name().string() << "\" at "
              << folder.mount_point().string();
  }
}

// Network drives that are mapped to a letter aren't listed as volumes.
void load_network_drives_win32(std::vector<VolumeInformation>& volumes) {
  std::wstring drives(512, L'\0');
  DWORD length = GetLogicalDriveStringsW(
      static_cast<DWORD>(drives.size()),
      drives.data());
  if(length > drives.size()) {
    drives.resize(length);
    length = GetLogicalDriveStringsW(
        static_cast<DWORD>(drives.size()),
        drives.data());
  }

  if(length == 0 || length > drives.size()) {
    return;
  }

  // The drives are a list of null terminated strings, such as "C:\".
  for(wchar_t const* drive = drives.c_str(); *drive != L'\0';
      drive += std::wcslen(drive) + 1) {
    if(GetDriveTypeW(drive) != DRIVE_REMOTE) {
      continue;
    }

    std::wstring label(MAX_PATH + 1, L'\0');
    std::wstring filesystem_name(MAX_PATH + 1, L'\0');
    DWORD serial_number = 0;
    DWORD filesystem_flags = 0;
    if(!GetVolumeInformationW(
           drive,
           label.data(),
           static_cast<DWORD>(label.size()),
           &serial_number,
           nullptr,
           &filesystem_flags,
           filesystem_name.data(),
           static_cast<DWORD>(filesystem_name.size()))) {
      LOG(INFO) << "Skipping network drive " << boost::nowide::narrow(drive)
                << ": error " << GetLastError();
      continue;
    }
    label.resize(std::wcslen(label.c_str()));
    filesystem_name.resize(std::wcslen(filesystem_name.c_str()));

    std::uint32_t flags = 0;
    if(filesystem_flags & FILE_READ_ONLY_VOLUME) {
      flags |= VolumeFlags::ReadOnly;
    }

    VolumeInformation const& volume = volumes.emplace_back(
        label.empty() ? std::wstring(drive) : label,
        drive,
        VolumeKind::Network,
        filesystemtype_from_string(filesystem_name),
        serial_number,
        flags);

    LOG(INFO) << "Found network drive \"" << volume.name().string() << "\" at "
              << volume.mount_point().string() << " ("
              << boost::nowide::narrow(filesystem_name)
              << ", flags=" << volume.flags() << ")";
  }
}

std::vector<VolumeInformation> load_volumes_win32() {
  std::vector<VolumeInformation> volumes;
  VLOG(1) << "Finding volumes";
  std::wstring volume_name_buffer(64 * 1024, 0);
  std::wstring mount_points_buffer(64 * 1024, 0);
  std::wstring filesystem_name(64 * 1024, 0);

  HANDLE find_handle = FindFirstVolumeW(
      volume_name_buffer.data(),
      static_cast<DWORD>(volume_name_buffer.size()));
  if(find_handle == INVALID_HANDLE_VALUE) {
    FISSION_THROW_EXCEPTION(std::runtime_error)
        << "FindFirstVolumeW failed with error code " << GetLastError();
  }

  for(;;) {
    filesystem_name.resize(64 * 1024);

    // Skip the \\?\ prefix and remove the trailing backslash.
    std::wstring_view volume_name(volume_name_buffer.data());

    if(volume_name[0] != L'\\' || volume_name[1] != L'\\' ||
       volume_name[2] != L'?' || volume_name[3] != L'\\' ||
       volume_name.back() != L'\\') {
      FISSION_THROW_EXCEPTION(std::runtime_error)
          << "FindFirstVolumeW/FindNextVolumeW returned a bad path "
          << boost::nowide::narrow(volume_name.data());
    }

    mount_points_buffer.resize(mount_points_buffer.capacity());
    DWORD mount_point_return_count = 0;

    if(!GetVolumePathNamesForVolumeNameW(
           volume_name.data(),
           mount_points_buffer.data(),
           static_cast<DWORD>(mount_points_buffer.size()),
           &mount_point_return_count)) {
      FISSION_THROW_EXCEPTION(std::runtime_error)
          << "GetVolumePathNamesForVolumeNameW failed with error code "
          << GetLastError();
    }

    // GetVolumePathNamesForVolumeNameW retrieves a list of drive letters and
    // mounted folder paths for the specified volume.
    // We only care about the first one.
    std::wstring_view mount_point(mount_points_buffer.data());
    if(!mount_point.empty()) {
      DWORD serial_number = 0;
      DWORD filesystem_flags = 0;
      if(!GetVolumeInformationW(
             mount_point.data(),
             nullptr,
             0,
             &serial_number,
             nullptr,
             &filesystem_flags,
             filesystem_name.data(),
             static_cast<DWORD>(filesystem_name.size()))) {
        // An empty card reader or an unformatted volume, for example.
        LOG(INFO) << "Skipping volume "
                  << boost::nowide::narrow(mount_point.data())
                  << ": GetVolumeInformationW failed with error code "
                  << GetLastError();
      }
      else {
        VolumeKind kind = VolumeKind::Internal;
        std::uint32_t flags = 0;
        switch(GetDriveTypeW(mount_point.data())) {
          case DRIVE_REMOTE:
            kind = VolumeKind::Network;
            break;
          case DRIVE_REMOVABLE:
            kind = VolumeKind::External;
            flags |= VolumeFlags::Removable;
            break;
          case DRIVE_CDROM:
            kind = VolumeKind::External;
            flags |= VolumeFlags::ReadOnly;
            break;
          case DRIVE_FIXED:
            kind = fixed_volume_kind(volume_name);
            break;
          default:
            break;
        }

        if(filesystem_flags & FILE_READ_ONLY_VOLUME) {
          flags |= VolumeFlags::ReadOnly;
        }

        filesystem_name.resize(std::wcslen(filesystem_name.c_str()));
        VolumeInformation& volume = volumes.emplace_back(
            std::wstring(volume_name),
            std::wstring(mount_point),
            kind,
            filesystemtype_from_string(filesystem_name),
            serial_number,
            flags);

        LOG(INFO) << "Found volume \"" << volume.name().string() << "\" at "
                  << volume.mount_point().string() << " ("
                  << boost::nowide::narrow(filesystem_name)
                  << ", kind=" << static_cast<int>(kind)
                  << ", flags=" << volume.flags() << ")";
      }
    }

    volume_name_buffer.resize(volume_name_buffer.capacity());
    if(!FindNextVolumeW(
           find_handle,
           volume_name_buffer.data(),
           static_cast<DWORD>(volume_name_buffer.size()))) {
      auto error = GetLastError();
      if(error != ERROR_NO_MORE_FILES) {
        FISSION_THROW_EXCEPTION(std::runtime_error)
            << "FindFirstVolumeW failed with error code" << error;
      }
      break;
    }
  }

  FindVolumeClose(find_handle);
  find_handle = INVALID_HANDLE_VALUE;

  load_network_drives_win32(volumes);
  load_cloud_storage_win32(volumes);
  return volumes;
}
#endif

#if FISSION_SUPPORT_POSIXVOLUMESNOOP
std::vector<VolumeInformation> load_volumes_from_fsent() {
  std::vector<VolumeInformation> volumes;
  VLOG(1) << "Reading fstab";
  if(!setfsent()) {
    LOG(ERROR) << "Failed to open fsent";
    return volumes;
  }

  BOOST_SCOPE_EXIT() {
    endfsent();
  };

  while(fstab* tab_entry = getfsent()) {
    VolumeInformation& volume = volumes.emplace_back(
        tab_entry->fs_spec,
        tab_entry->fs_file,
        VolumeKind::Internal,
        filesystemtype_from_string(tab_entry->fs_vfstype),
        0,
        0);

    LOG(INFO) << "Found volume \"" << volume.name().string() << "\" at "
              << volume.mount_point().string() << " (" << tab_entry->fs_vfstype
              << ", flags=" << volume.flags() << ")";
  }
  return volumes;
}

std::vector<VolumeInformation> load_volumes_from_getmntinfo() {
  VLOG(1) << "Reading getmntinfo";
  std::vector<VolumeInformation> volumes;
  struct statfs* pmounts;
  std::size_t count = getmntinfo(&pmounts, MNT_NOWAIT);
  if(count == 0) {
    return volumes;
  }

  for(auto&& stat : std::span{pmounts, count}) {
    if(!(stat.f_flags & (MNT_LOCAL))) {
      continue;
    }

    if(stat.f_flags & (MNT_DONTBROWSE)) {
      continue;
    }

    std::uint32_t flags = 0;
    if(stat.f_flags & MNT_REMOVABLE) {
      flags |= VolumeFlags::Removable;
    }

    VolumeInformation& volume = volumes.emplace_back(
        stat.f_mntfromname,
        stat.f_mntonname,
        (stat.f_flags & MNT_REMOVABLE) ? VolumeKind::External : VolumeKind::Internal,
        filesystemtype_from_string(stat.f_fstypename),
        // The filesystem's id, as statfs has no serial number.
        stat.f_fsid.val[0],
        flags);

    LOG(INFO) << "Found volume \"" << volume.name().string() << "\" at "
              << volume.mount_point().string() << " (" << stat.f_fstypename
              << ", flags=" << volume.flags() << ")";
  }
  return volumes;
}
#endif

#if BOOST_OS_LINUX
// Filesystems that are network shares.
bool is_network_filesystem(std::string_view type) {
  static constexpr std::string_view kTypes[] = {
      "nfs",
      "nfs4",
      "cifs",
      "smb3",
      "smbfs",
      "ncpfs",
      "afs",
      "ceph",
      "glusterfs",
      "fuse.sshfs",
      "davfs",
      "fuse.davfs2",
  };
  return std::ranges::find(kTypes, type) != std::end(kTypes);
}

// FUSE filesystems that present a cloud provider's files. There's no standard
// for these, so this lists the common ones.
bool is_cloud_filesystem(std::string_view type) {
  static constexpr std::string_view kTypes[] = {
      "fuse.rclone",
      "fuse.onedriver",
      "fuse.google-drive-ocamlfuse",
      "fuse.gcsfuse",
      "fuse.s3fs",
      "fuse.dropbox",
  };
  return std::ranges::find(kTypes, type) != std::end(kTypes);
}

std::optional<std::string> read_first_line(std::string const& path) {
  std::ifstream in(path);
  std::string line;
  if(!std::getline(in, line)) {
    return std::nullopt;
  }
  return line;
}

// Whether a block device is internal or external, from where sysfs puts it.
// Sets Removable in flags if the disk says its media is removable.
VolumeKind classify_block_device(char const* device, std::uint32_t& flags) {
  struct stat st;
  if(stat(device, &st) != 0 || !S_ISBLK(st.st_mode)) {
    return VolumeKind::Internal;
  }

  std::string const link = "/sys/dev/block/" + std::to_string(major(st.st_rdev)) +
                           ":" + std::to_string(minor(st.st_rdev));
  char resolved[PATH_MAX];
  if(!realpath(link.c_str(), resolved)) {
    return VolumeKind::Internal;
  }

  std::string path = resolved;
  auto contains = [&](std::string_view part) {
    return path.find(part) != std::string::npos;
  };

  // Loop devices are disk images.
  if(major(st.st_rdev) == 7 || contains("/virtual/block/loop")) {
    return VolumeKind::External;
  }

  if(contains("/usb") || contains("/mmc") || contains("/firewire")) {
    return VolumeKind::External;
  }

  // A partition's removable flag is on the whole disk, which is its parent.
  if(access((path + "/partition").c_str(), F_OK) == 0) {
    path.resize(path.find_last_of('/'));
  }

  if(auto removable = read_first_line(path + "/removable");
     removable && *removable == "1") {
    flags |= VolumeFlags::Removable;
    return VolumeKind::External;
  }

  return VolumeKind::Internal;
}

std::vector<VolumeInformation> load_volumes_linux() {
  std::vector<VolumeInformation> volumes;
  VLOG(1) << "Reading /proc/self/mounts";

  // "r" for read-only access to the mount table
  FILE* fp = setmntent("/proc/self/mounts", "r");
  if(!fp) {
    LOG(ERROR) << "Failed to open /proc/self/mounts";
    return volumes;
  }

  // Ensure the file pointer is closed when we leave scope
  BOOST_SCOPE_EXIT_ALL(&) {
    endmntent(fp);
  };

  std::set<std::string, std::less<>> seen_devices;
  struct mntent* entry;
  while((entry = getmntent(fp)) != nullptr) {
    std::string_view const type = entry->mnt_type;
    VolumeKind kind = VolumeKind::Internal;
    std::uint32_t flags = 0;

    if(is_network_filesystem(type)) {
      kind = VolumeKind::Network;
    }
    else if(is_cloud_filesystem(type)) {
      kind = VolumeKind::CloudStorage;
    }
    else {
      // Ignore pseudo-filesystems like tmpfs and proc, which aren't on a
      // device.
      if(entry->mnt_fsname[0] != '/') {
        continue;
      }

      // Snap packages are squashfs images, which are noise.
      if(type == "squashfs" &&
         std::string_view(entry->mnt_dir).starts_with("/snap")) {
        continue;
      }

      // A bind mount shows a device again. Keep the first mount point.
      if(!seen_devices.emplace(entry->mnt_fsname).second) {
        continue;
      }

      kind = classify_block_device(entry->mnt_fsname, flags);
    }

    if(hasmntopt(entry, "ro") != nullptr) {
      flags |= VolumeFlags::ReadOnly;
    }

    // To get the "Serial" or ID (fsid), we use statfs on the mount point
    struct statfs sfs;
    uint32_t volume_id = 0;
    if(statfs(entry->mnt_dir, &sfs) == 0) {
      // Linux fsid is usually two 32-bit ints
      volume_id = static_cast<uint32_t>(sfs.f_fsid.__val[0]);
    }

    VolumeInformation& volume = volumes.emplace_back(
        entry->mnt_fsname, // Device path
        entry->mnt_dir,    // Mount point
        kind,
        filesystemtype_from_string(entry->mnt_type),
        volume_id,
        flags);

    LOG(INFO) << "Found volume \"" << volume.name().string() << "\" at "
              << volume.mount_point().string() << " (" << entry->mnt_type
              << ", kind=" << static_cast<int>(kind)
              << ", flags=" << volume.flags() << ")";
  }

  return volumes;
}
#endif // BOOST_OS_LINUX

} // namespace

std::vector<VolumeInformation> load_volumes() {
  std::vector<VolumeInformation> volumes;
#if BOOST_OS_WINDOWS
  volumes = load_volumes_win32();
#elif FISSION_SUPPORT_POSIXVOLUMESNOOP
  volumes = load_volumes_from_getmntinfo();
  if(volumes.empty()) {
    volumes = load_volumes_from_fsent();
  }
#elif BOOST_OS_LINUX
  return load_volumes_linux();
#elif BOOST_OS_MACOS
  volumes = load_volumes_nsfile_manager();
#endif

  if(volumes.empty()) {
    FISSION_THROW_EXCEPTION(std::runtime_error)
        << "Failed to read any volume information";
  }

  return volumes;
}
