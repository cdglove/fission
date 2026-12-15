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
#import <Foundation/Foundation.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <sys/xattr.h>

#include "VolumeInformationNSFileManager.hpp"
#include "absl/log/log.h"
#include "fission/ui/Utility.hpp"
#include "fission/ui/VolumeInformation.hpp"

namespace {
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

// A string resource value of url, or nil if it has none.
NSString* string_value(NSURL* url, NSURLResourceKey key) {
  id value = nil;
  if(![url getResourceValue:&value forKey:key error:nil] ||
     ![value isKindOfClass:[NSString class]]) {
    return nil;
  }
  return value;
}

// A boolean resource value of url, or false if it has none.
bool bool_value(NSURL* url, NSURLResourceKey key) {
  id value = nil;
  if(![url getResourceValue:&value forKey:key error:nil] ||
     ![value isKindOfClass:[NSNumber class]]) {
    return false;
  }
  return [value boolValue];
}

std::string utf8(NSString* s) {
  return s ? std::string([s UTF8String]) : std::string();
}

// Whether the folder is the root of a File Provider domain that's still
// registered, which the system marks with the domain's id. When a domain is
// reset, as iCloud Drive can be by switching it off and on, the system can
// leave the old folder behind, read only, under a dated name such as
// "iCloudDrive-iCloudDrive (28-03-2024 15:08)", without the mark. What's
// left in it is only on this computer, so it's indexed with its volume.
bool is_file_provider_domain(NSString* path) {
  return ::getxattr(
             [path fileSystemRepresentation],
             "com.apple.file-provider-domain-id",
             nullptr,
             0,
             0,
             XATTR_NOFOLLOW) >= 0;
}

// Adds a cloud storage folder, which is an ordinary folder on whichever volume
// holds it, if its provider still manages it.
void add_cloud_folder(
    std::vector<VolumeInformation>& out, NSURL* url, NSString* name) {
  NSString* const path = [url path];
  if(!is_file_provider_domain(path)) {
    LOG(INFO) << "Skipping \"" << utf8(name) << "\" at " << utf8(path)
              << ": no File Provider domain manages it";
    return;
  }
  NSString* const fs_type = string_value(url, NSURLVolumeTypeNameKey);
  VolumeInformation const& folder = out.emplace_back(
      utf8(name),
      utf8(path),
      VolumeKind::CloudStorage,
      filesystemtype_from_string(utf8(fs_type)),
      static_cast<std::uint32_t>([path hash]),
      0);

  LOG(INFO) << "Found cloud storage \"" << folder.name().string() << "\" at "
            << folder.mount_point().string() << " (" << utf8(fs_type) << ")";
}

// There's no public API that lists cloud storage, other than for an app's
// own File Provider extension, so it's found where the system keeps it, and
// each folder is confirmed by is_file_provider_domain. The system puts each
// File Provider domain, such as Box, OneDrive or Google Drive, in a folder of
// ~/Library/CloudStorage (see Apple's NSFileProviderReplicatedExtension
// documentation), and iCloud Drive, which is a File Provider domain too, has
// always been in ~/Library/Mobile Documents.
void load_cloud_storage(std::vector<VolumeInformation>& out) {
  NSFileManager* const fm = [NSFileManager defaultManager];
  NSURL* const library = [fm URLForDirectory:NSLibraryDirectory
                                    inDomain:NSUserDomainMask
                           appropriateForURL:nil
                                      create:NO
                                       error:nil];
  if(!library) {
    LOG(WARNING) << "Couldn't find the user's Library folder, so can't find "
                    "cloud storage";
    return;
  }

  NSURL* const icloud = [library URLByAppendingPathComponent:@"Mobile Documents"
                                                 isDirectory:YES];
  BOOL is_directory = NO;
  if([fm fileExistsAtPath:[icloud path] isDirectory:&is_directory] &&
     is_directory) {
    add_cloud_folder(out, icloud, @"iCloud Drive");
  }

  NSURL* const cloud_storage = [library URLByAppendingPathComponent:@"CloudStorage"
                                                        isDirectory:YES];
  NSArray<NSURL*>* const providers = [fm
        contentsOfDirectoryAtURL:cloud_storage
      includingPropertiesForKeys:@[ NSURLIsDirectoryKey, NSURLLocalizedNameKey ]
                         options:NSDirectoryEnumerationSkipsHiddenFiles
                           error:nil];
  for(NSURL* url in providers) {
    if(!bool_value(url, NSURLIsDirectoryKey)) {
      continue;
    }

    NSString* name = string_value(url, NSURLLocalizedNameKey);
    if([name length] == 0) {
      name = [url lastPathComponent];
    }
    add_cloud_folder(out, url, name);
  }
}

} // namespace

std::vector<VolumeInformation> load_volumes_nsfile_manager() {
  std::vector<VolumeInformation> ret;

  NSFileManager* const fm = [NSFileManager defaultManager];

  NSArray<NSURL*>* const volumes = [fm
      mountedVolumeURLsIncludingResourceValuesForKeys:nil
                                              options:0];

  for(NSURL* url in volumes) {
    NSString* name = string_value(url, NSURLVolumeNameKey);
    if([name length] == 0) {
      name = [url lastPathComponent];
    }

    if(!bool_value(url, NSURLVolumeIsBrowsableKey)) {
      VLOG(1) << "Skipping volume \"" << utf8(name) << "\": not browsable";
      continue;
    }

    // Values that couldn't be read count as false.
    VolumeKind kind = VolumeKind::Network;
    if(bool_value(url, NSURLVolumeIsLocalKey)) {
      kind = bool_value(url, NSURLVolumeIsInternalKey) ? VolumeKind::Internal
                                                       : VolumeKind::External;
    }

    std::uint32_t flags = 0;
    if(bool_value(url, NSURLVolumeIsRemovableKey)) {
      flags |= VolumeFlags::Removable;
    }

    if(bool_value(url, NSURLVolumeIsEjectableKey)) {
      flags |= VolumeFlags::Ejectable;
    }

    if(bool_value(url, NSURLVolumeIsReadOnlyKey)) {
      flags |= VolumeFlags::ReadOnly;
    }

    NSString* const uuid = string_value(url, NSURLVolumeUUIDStringKey);
    NSString* const fs_type = string_value(url, NSURLVolumeTypeNameKey);
    NSString* const description =
        string_value(url, NSURLVolumeLocalizedFormatDescriptionKey);

    // Network volumes often have no UUID, so fall back to the path.
    NSString* const id_source = uuid ? uuid : [url path];

    VolumeInformation const& volume = ret.emplace_back(
        utf8(name),
        utf8([url path]),
        kind,
        filesystemtype_from_string(utf8(fs_type)),
        static_cast<std::uint32_t>([id_source hash]),
        flags);

    LOG(INFO) << "Found volume \"" << volume.name().string() << "\" at "
              << volume.mount_point().string() << " (" << utf8(fs_type) << ", "
              << utf8(description) << ", kind=" << static_cast<int>(kind)
              << ", flags=" << volume.flags() << ")";
    VLOG(1) << "Volume \"" << volume.name().string() << "\" UUID "
            << utf8(uuid);
  }

  load_cloud_storage(ret);
  return ret;
}
