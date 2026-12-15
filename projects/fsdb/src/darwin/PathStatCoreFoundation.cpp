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
#include "fsdb/PathStat.hpp" // IWYU pragma: associated

#include <CoreFoundation/CFString.h>
#include <CoreFoundation/CoreFoundation.h>
#include <absl/log/log.h>
#include <array>
#include <boost/container/static_vector.hpp>
#include <memory>
#include "CfRef.hpp"
#include "Time.hpp"

namespace fsdb {
struct PathStat::Storage {
  CfRef<CFArrayRef> property_keys = nullptr;
};

PathStat::PathStat(PathStatOptions const& options) {
  static_assert(sizeof(storage_) >= sizeof(Storage));
  Storage* storage = std::construct_at(get_storage());

  boost::container::static_vector<CFStringRef, 4> keys;
  if(options.size()) {
    keys.push_back(kCFURLFileSizeKey);
  }
  if(options.created_date()) {
    keys.push_back(kCFURLCreationDateKey);
  }
  if(options.accessed_date()) {
    keys.push_back(kCFURLContentAccessDateKey);
  }
  if(options.modified_date()) {
    keys.push_back(kCFURLContentModificationDateKey);
  }

  if(keys.empty()) {
    return;
  }

  CFAllocatorRef allocator = kCFAllocatorDefault;
  void const** keys_data = reinterpret_cast<void const**>(keys.data());
  storage->property_keys = CFArrayCreate(
      allocator,
      keys_data,
      static_cast<CFIndex>(keys.size()),
      &kCFTypeArrayCallBacks);
}

PathStat::~PathStat() {
  get_storage()->~Storage();
}

RecordProperties PathStat::stat(Path const& path) const {
  Storage const* keys = get_storage();
  RecordProperties props("");
  if(!keys->property_keys) {
    return props;
  }

  CFAllocatorRef allocator = kCFAllocatorDefault;

  CfRef<CFStringRef> root_path = CFStringCreateWithBytes(
      allocator,
      reinterpret_cast<UInt8 const*>(path.data()),
      static_cast<CFIndex>(path.size()),
      kCFStringEncodingUTF8,
      FALSE);

  CfRef<CFURLRef> url = CFURLCreateWithFileSystemPath(
      allocator,
      root_path,
      kCFURLPOSIXPathStyle,
      true);

  CFErrorRef error = nullptr;
  CfRef<CFDictionaryRef> properties =
      CFURLCopyResourcePropertiesForKeys(url, keys->property_keys, &error);

  if(!properties.t_) {
    if(error) {
      CfRef<CFStringRef> errorDesc = CFErrorCopyDescription(error);
      std::array<char, 1024> error_buffer;
      if(CFStringGetCString(
             errorDesc,
             error_buffer.data(),
             static_cast<CFIndex>(error_buffer.size()),
             kCFStringEncodingUTF8)) {
        LOG(ERROR) << "Failed to get properties for " << path.string_view()
                   << ": " << error_buffer.data();
      }
      CFRelease(error);
    }
    return props;
  }

  auto file_size = static_cast<CFNumberRef>(
      CFDictionaryGetValue(properties, kCFURLFileSizeKey));
  if(file_size) {
    std::uint64_t size = 0;
    CFNumberGetValue(file_size, kCFNumberLongLongType, &size);
    props.size(size);
  }

  auto ct = static_cast<CFDateRef>(
      CFDictionaryGetValue(properties, kCFURLCreationDateKey));
  if(ct) {
    props.created(to_time_t(ct));
  }

  auto mt = static_cast<CFDateRef>(
      CFDictionaryGetValue(properties, kCFURLContentModificationDateKey));
  if(mt) {
    props.modified(to_time_t(mt));
  }

  auto at = static_cast<CFDateRef>(
      CFDictionaryGetValue(properties, kCFURLContentAccessDateKey));
  if(at) {
    props.accessed(to_time_t(at));
  }

  return props;
}
} // namespace fsdb
