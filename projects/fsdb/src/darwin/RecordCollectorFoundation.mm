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
#include "fsdb/RecordCollector.hpp" // IWYU pragma: associated

#include <Foundation/Foundation.h>
#include <boost/filesystem/path.hpp>
#include <span>
#include "CollectsPath.hpp"
#include "absl/log/log.h"
#include "fsdb/BulkRecordAdder.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Exception.hpp"
#include "fsdb/Path.hpp"

namespace fsdb {
namespace {
std::time_t to_time_t(NSDate* date) {
  return static_cast<std::time_t>([date timeIntervalSince1970]);
}

struct FileAdderBase {
  enum : std::uint32_t {
    Size = 1 << 0,
    Created = 1 << 1,
    Accessed = 1 << 2,
    Modified = 1 << 3,
  };

  virtual File operator()(
      BulkRecordAdder& adder,
      Directory parent,
      StringView name,
      NSDictionary* properties) const = 0;
};

template <std::uint32_t OptionMask>
struct FileAdder : public FileAdderBase {
  File operator()(
      BulkRecordAdder& adder,
      Directory parent,
      StringView name,
      NSDictionary* properties) const override {
    RecordProperties props(name);
    if constexpr(OptionMask & Size) {
      props.size([properties[NSURLFileSizeKey] unsignedLongLongValue]);
    }
    if constexpr(OptionMask & Created) {
      props.created(to_time_t(properties[NSURLCreationDateKey]));
    }

    if constexpr(OptionMask & Modified) {
      props.modified(to_time_t(properties[NSURLContentModificationDateKey]));
    }

    if constexpr(OptionMask & Accessed) {
      props.accessed(to_time_t(properties[NSURLContentAccessDateKey]));
    }
    return adder.add_file_unordered(parent, props);
  }
};

using FileAdders = std::tuple<
    FileAdder<0>,
    FileAdder<1>,
    FileAdder<2>,
    FileAdder<3>,
    FileAdder<4>,
    FileAdder<5>,
    FileAdder<6>,
    FileAdder<7>,
    FileAdder<8>,
    FileAdder<9>,
    FileAdder<10>,
    FileAdder<11>,
    FileAdder<12>,
    FileAdder<13>,
    FileAdder<14>,
    FileAdder<15>>;

FileAdderBase const& get_file_adder(fsdb::Database const& db) {
  static FileAdders const adders;
  std::uint32_t idx = 0;
  if(db.file_columns().has_size()) {
    idx |= FileAdderBase::Size;
  }

  if(db.file_columns().has_created()) {
    idx |= FileAdderBase::Created;
  }

  if(db.file_columns().has_accessed()) {
    idx |= FileAdderBase::Accessed;
  }

  if(db.file_columns().has_modified()) {
    idx |= FileAdderBase::Modified;
  }

  switch(idx) {
    case 0:
      return std::get<0>(adders);
    case 1:
      return std::get<1>(adders);
    case 2:
      return std::get<2>(adders);
    case 3:
      return std::get<3>(adders);
    case 4:
      return std::get<4>(adders);
    case 5:
      return std::get<5>(adders);
    case 6:
      return std::get<6>(adders);
    case 7:
      return std::get<7>(adders);
    case 8:
      return std::get<8>(adders);
    case 9:
      return std::get<9>(adders);
    case 10:
      return std::get<10>(adders);
    case 11:
      return std::get<11>(adders);
    case 12:
      return std::get<12>(adders);
    case 13:
      return std::get<13>(adders);
    case 14:
      return std::get<14>(adders);
    case 15:
      return std::get<15>(adders);
    default:
      break;
  }

  FSDB_THROW_RUNTIME_ERROR() << idx << " is not a valid FileCache combination.";
}

struct DirectoryAdderBase {
  enum : std::uint32_t {
    Created = 1 << 0,
    Accessed = 1 << 1,
    Modified = 1 << 2,
  };

  virtual Directory operator()(
      BulkRecordAdder& adder,
      Directory parent,
      StringView name,
      NSDictionary* properties) const = 0;
};

template <std::uint32_t OptionMask>
struct DirectoryAdder : public DirectoryAdderBase {
  Directory operator()(
      BulkRecordAdder& adder,
      Directory parent,
      StringView name,
      NSDictionary* properties) const override {
    RecordProperties props(name);
    if constexpr(OptionMask & Created) {
      props.created(to_time_t(properties[NSURLCreationDateKey]));
    }

    if constexpr(OptionMask & Modified) {
      props.modified(to_time_t(properties[NSURLContentModificationDateKey]));
    }

    if constexpr(OptionMask & Accessed) {
      props.accessed(to_time_t(properties[NSURLContentAccessDateKey]));
    }
    return adder.add_directory_unordered(parent, props);
  }
};

using DirectoryAdders = std::tuple<
    DirectoryAdder<0>,
    DirectoryAdder<1>,
    DirectoryAdder<2>,
    DirectoryAdder<3>,
    DirectoryAdder<4>,
    DirectoryAdder<5>,
    DirectoryAdder<6>,
    DirectoryAdder<7>>;

DirectoryAdderBase const& get_directory_adder(fsdb::Database const& db) {
  static DirectoryAdders const adders;
  std::uint32_t idx = 0;

  if(db.directory_columns().has_created()) {
    idx |= DirectoryAdderBase::Created;
  }

  if(db.directory_columns().has_accessed()) {
    idx |= DirectoryAdderBase::Accessed;
  }

  if(db.directory_columns().has_modified()) {
    idx |= DirectoryAdderBase::Modified;
  }

  switch(idx) {
    case 0:
      return std::get<0>(adders);
    case 1:
      return std::get<1>(adders);
    case 2:
      return std::get<2>(adders);
    case 3:
      return std::get<3>(adders);
    case 4:
      return std::get<4>(adders);
    case 5:
      return std::get<5>(adders);
    case 6:
      return std::get<6>(adders);
    case 7:
      return std::get<7>(adders);
    default:
      break;
  }

  FSDB_THROW_RUNTIME_ERROR()
      << idx << " is not a valid DirectoryCache combination.";
}

// What a scan does with an entry, decided from its properties, which need
// NSURLIsDirectoryKey, NSURLIsRegularFileKey, NSURLVolumeIdentifierKey and
// Shared with RecordCollector::collects so that it
// keeps to exactly what a scan collects.
enum class Entry { Skip, SkipWithContents, Directory, File };

Entry classify(NSDictionary* properties, id root_volume_id) {
  if([properties[NSURLIsDirectoryKey] boolValue]) {
    // A scan stays on its root's volume. Other volumes are scanned from
    // their own mount points, if at all.
    id const volume_id = properties[NSURLVolumeIdentifierKey];
    if(volume_id && ![volume_id isEqual:root_volume_id]) {
      return Entry::SkipWithContents;
    }
    return Entry::Directory;
  }
  if([properties[NSURLIsRegularFileKey] boolValue]) {
    return Entry::File;
  }
  return Entry::Skip;
}

NSURL* make_url(PathView path) {
  NSString* string = [[NSString alloc] initWithBytes:path.string_view().data()
                                              length:path.string_view().size()
                                            encoding:NSUTF8StringEncoding];
  return [NSURL fileURLWithPath:string];
}

} // namespace

void RecordCollector::collect_path_impl(
    PathView path,
    Directory path_id,
    std::span<Path const> excluded_paths,
    detail::Executor& /*executor*/) {
  detail::Exclusions const excluded(excluded_paths);
  @autoreleasepool {
    NSFileManager* const fm = [NSFileManager defaultManager];
    NSString* const root_path = [[NSString alloc]
        initWithBytes:path.string_view().data()
               length:path.string_view().size()
             encoding:NSUTF8StringEncoding];

    NSURL* const root_url = [NSURL fileURLWithPath:root_path isDirectory:YES];

    NSMutableArray* const keys = [NSMutableArray
        arrayWithObjects:NSURLNameKey,
                         NSURLIsDirectoryKey,
                         NSURLIsRegularFileKey,
                         NSURLVolumeIdentifierKey,
                         nil];

    auto& db = target_->target();
    bool const include_file_size = db.file_columns().has_size();
    bool const include_dir_size = db.directory_columns().has_size();
    bool const include_file_created = db.file_columns().has_created();
    bool const include_dir_created = db.directory_columns().has_created();
    bool const include_file_accessed = db.file_columns().has_accessed();
    bool const include_dir_accessed = db.directory_columns().has_accessed();
    bool const include_file_modified = db.file_columns().has_modified();
    bool const include_dir_modified = db.directory_columns().has_modified();

    if(include_file_size || include_dir_size) {
      [keys addObject:NSURLFileSizeKey];
    }
    if(include_file_created || include_dir_created) {
      [keys addObject:NSURLCreationDateKey];
    }
    if(include_file_accessed || include_dir_accessed) {
      [keys addObject:NSURLContentAccessDateKey];
    }
    if(include_file_modified || include_dir_modified) {
      [keys addObject:NSURLContentModificationDateKey];
    }

    // Get root volume properties
    NSError* error = nil;
    NSDictionary* const root_properties = [root_url resourceValuesForKeys:keys
                                                                    error:&error];
    if(!root_properties) {
      LOG(ERROR) << "Failed to get root properties: "
                 << [error.localizedDescription UTF8String];
      return;
    }

    id const root_volume_id = root_properties[NSURLVolumeIdentifierKey];

    NSDirectoryEnumerator<NSURL*>* const enumerator = [fm
                   enumeratorAtURL:root_url
        includingPropertiesForKeys:keys
                           options:0
                      errorHandler:^BOOL(NSURL* url, NSError* error) {
                        LOG(INFO) << "Failed to enumerate: " <<
                            [url.path UTF8String] << " error: " << error.code;
                        return YES;
                      }];

    std::vector<Directory> directory_stack;
    directory_stack.reserve(64);
    directory_stack.push_back(path_id);

    detail::RootAsGiven const as_given(path);

    std::string name_buffer;
    name_buffer.reserve(256);
    auto& add_file = get_file_adder(db);
    auto& add_directory = get_directory_adder(db);

    for(NSURL* url in enumerator) {
      NSUInteger const depth = enumerator.level;
      directory_stack.resize(depth);

      NSError* error = nil;
      NSDictionary* const properties = [url resourceValuesForKeys:keys
                                                            error:&error];
      if(!properties) {
        LOG(WARNING) << "Failed to get properties for: " << [url.path UTF8String];
        continue;
      }

      Entry const entry = classify(properties, root_volume_id);
      if(entry == Entry::SkipWithContents) {
        [enumerator skipDescendants];
        continue;
      }

      if(entry == Entry::Directory) {
        Directory parent = directory_stack.back();
        StringView dir_name([url.lastPathComponent UTF8String]);
        // Excluded directories are neither recorded nor read. Only those
        // with an excluded directory's name need their paths compared.
        if(excluded.may_exclude(dir_name) &&
           excluded.contains(as_given(url.fileSystemRepresentation))) {
          [enumerator skipDescendants];
          continue;
        }
        Directory new_idx = add_directory(*target_, parent, dir_name, properties);
        report_progress();
        directory_stack.push_back(new_idx);
      }
      else if(entry == Entry::File) {
        Directory parent = directory_stack.back();
        StringView file_name([url.lastPathComponent UTF8String]);
        add_file(*target_, parent, file_name, properties);
      }
    }

    if(include_dir_size && include_file_size) {
      compute_directory_sizes(db);
    }
  }
}

bool RecordCollector::collects(
    PathView root,
    PathView path,
    std::span<Path const> excluded_paths) {
  @autoreleasepool {
    NSArray* keys = @[
      NSURLIsDirectoryKey,
      NSURLIsRegularFileKey,
      NSURLVolumeIdentifierKey
    ];
    NSDictionary* const root_properties = [make_url(root)
        resourceValuesForKeys:keys
                        error:nil];
    if(!root_properties) {
      return false;
    }
    id root_volume_id = root_properties[NSURLVolumeIdentifierKey];

    auto entry = [&](PathView at) {
      NSDictionary* properties = [make_url(at) resourceValuesForKeys:keys
                                                               error:nil];
      return properties ? classify(properties, root_volume_id) : Entry::Skip;
    };
    return detail::collects_below(
        root,
        path,
        detail::Exclusions(excluded_paths),
        [&](PathView dir) { return entry(dir) == Entry::Directory; },
        [&](PathView record) {
          Entry const e = entry(record);
          return e == Entry::Directory || e == Entry::File;
        });
  }
}
} // namespace fsdb
