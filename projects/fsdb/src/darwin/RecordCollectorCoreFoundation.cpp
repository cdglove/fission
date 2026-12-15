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

#include "CfRef.hpp"
#include "CollectsPath.hpp"
#include "Time.hpp"
#include "absl/log/log.h"
#include "fsdb/BulkRecordAdder.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Exception.hpp"
#include "fsdb/Path.hpp"

#include <CoreFoundation/CFString.h>
#include <CoreFoundation/CoreFoundation.h>
#include <array>
#include <boost/container/static_vector.hpp>
#include <boost/filesystem/path.hpp>
#include <boost/throw_exception.hpp>
#include <cstddef>
#include <span>

namespace fsdb {
namespace {

// The value of key for url. During a scan this comes from the properties the
// enumerator prefetched, which is cheaper than copying them into a dictionary.
template <typename T>
CfRef<T> copy_property(CFURLRef url, CFStringRef key) {
  CFTypeRef value = nullptr;
  CFURLCopyResourcePropertyForKey(url, key, &value, nullptr);
  return static_cast<T>(value);
}

bool is_true(CFURLRef url, CFStringRef key) {
  CfRef<CFBooleanRef> value = copy_property<CFBooleanRef>(url, key);
  return value.t_ && CFBooleanGetValue(value);
}

std::time_t time_property(CFURLRef url, CFStringRef key) {
  CfRef<CFDateRef> date = copy_property<CFDateRef>(url, key);
  return to_time_t(date);
}

struct FileAdderBase {
  enum : std::uint32_t {
    Size = 1 << 0,
    Created = 1 << 1,
    Accessed = 1 << 2,
    Modified = 1 << 3,
  };

  virtual File operator()(
      BulkRecordAdder& target,
      Directory parent,
      StringView name,
      CFURLRef url) const = 0;
};

template <std::uint32_t OptionMask>
struct FileAdder : public FileAdderBase {
  File operator()(
      BulkRecordAdder& target,
      Directory parent,
      StringView name,
      CFURLRef url) const override {
    RecordProperties props(name);
    if constexpr(OptionMask & Size) {
      CfRef<CFNumberRef> file_size = copy_property<CFNumberRef>(url, kCFURLFileSizeKey);
      std::uint64_t size = 0;
      CFNumberGetValue(file_size, kCFNumberLongLongType, &size);
      props.size(size);
    }
    if constexpr(OptionMask & Created) {
      props.created(time_property(url, kCFURLCreationDateKey));
    }

    if constexpr(OptionMask & Modified) {
      props.modified(time_property(url, kCFURLContentModificationDateKey));
    }

    if constexpr(OptionMask & Accessed) {
      props.accessed(time_property(url, kCFURLContentAccessDateKey));
    }
    return target.add_file_unordered(parent, props);
  }
};

FileAdderBase const& get_file_adder(fsdb::Database const& db) {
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
      BulkRecordAdder& target,
      Directory parent,
      StringView name,
      CFURLRef url) const = 0;
};

template <std::uint32_t OptionMask>
struct DirectoryAdder : public DirectoryAdderBase {
  Directory operator()(
      BulkRecordAdder& target,
      Directory parent,
      StringView name,
      CFURLRef url) const override {
    RecordProperties props(name);
    if constexpr(OptionMask & Created) {
      props.created(time_property(url, kCFURLCreationDateKey));
    }

    if constexpr(OptionMask & Modified) {
      props.modified(time_property(url, kCFURLContentModificationDateKey));
    }

    if constexpr(OptionMask & Accessed) {
      props.accessed(time_property(url, kCFURLContentAccessDateKey));
    }

    return target.add_directory_unordered(parent, props);
  }
};

DirectoryAdderBase const& get_directory_adder(fsdb::Database const& db) {
  using DirectoryAdders = std::tuple<
      DirectoryAdder<0>,
      DirectoryAdder<1>,
      DirectoryAdder<2>,
      DirectoryAdder<3>,
      DirectoryAdder<4>,
      DirectoryAdder<5>,
      DirectoryAdder<6>,
      DirectoryAdder<7>>;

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

template <typename Derived>
class CfAllocator {
  // Only Derived can construct it, so it can't be given the wrong Derived.
  CfAllocator() = default;
  friend Derived;

 public:
  CFAllocatorRef create() {
    CFAllocatorContext context = {.version = 0};
    context.info = this;
    context.allocate = CfAllocator::static_allocate;
    context.retain = CfAllocator::static_retain;
    context.release = CfAllocator::static_release;
    context.copyDescription = CfAllocator::static_copyDescription;
    context.reallocate = CfAllocator::static_reallocate;
    context.deallocate = CfAllocator::static_deallocate;
    context.preferredSize = CfAllocator::static_preferredSize;
    return CFAllocatorCreate(nullptr, &context);
  }

 private:
  static void* static_allocate(CFIndex size, CFOptionFlags /*hint*/, void* info) {
    void* p = static_cast<Derived*>(info)->allocate(size);
    return p;
  }

  static void const* static_retain(void const* info) {
    return info;
  }

  static void static_release(void const* info) {
  }

  static CFStringRef static_copyDescription(void const* info) {
    return static_cast<Derived const*>(info)->copyDescription();
  }

  static void*
  static_reallocate(void* ptr, CFIndex newsize, CFOptionFlags /*hint*/, void* info) {
    void* new_ptr = static_cast<Derived*>(info)->reallocate(ptr, newsize);
    return new_ptr;
  }

  static void static_deallocate(void* ptr, void* info) {
    static_cast<Derived*>(info)->deallocate(ptr);
  }

  static CFIndex static_preferredSize(CFIndex size, CFOptionFlags /*hint*/, void* info) {
    auto preferred_size = static_cast<Derived*>(info)->preferredSize(size);
    return preferred_size;
  }
};

class CfInstrumentedAllocator : public CfAllocator<CfInstrumentedAllocator> {
 private:
  friend class CfAllocator<CfInstrumentedAllocator>;
  void* allocate(std::size_t size) {
    return malloc(size);
  }

  CFStringRef copyDescription() const {
    return CFStringCreateWithFormat(
        nullptr,
        nullptr,
        CFSTR("CfInstrumentedAllocator: %p"),
        this);
  }

  void* reallocate(void* ptr, CFIndex newsize) {
    return realloc(ptr, newsize);
  }

  void deallocate(void* ptr) {
    free(ptr);
  }

  CFIndex preferredSize(CFIndex size) {
    CFIndex preferredSize = size + (16 - (size % 16)); // Align to 16 bytes
    return preferredSize;
  }
};

class CfLinearAllocator : public CfAllocator<CfLinearAllocator> {
 public:
  explicit CfLinearAllocator(std::size_t max_size) {
    buffer_.resize(max_size);
    cursor_ = buffer_.begin();
  }

  void push_cursor() {
    cursor_stack_.push_back(cursor_);
  }

  void pop_cursor() {
    cursor_ = cursor_stack_.back();
    cursor_stack_.pop_back();
  }

 private:
  friend class CfAllocator<CfLinearAllocator>;
  void* allocate(std::size_t size) {
    void* ret = &*cursor_;
    cursor_ += static_cast<std::ptrdiff_t>(size);
    return ret;
  }

  CFStringRef copyDescription() const {
    return CFStringCreateWithFormat(
        nullptr,
        nullptr,
        CFSTR("CfLinearAllocator: %p"),
        this);
  }

  void* reallocate(void* /*ptr*/, CFIndex /*newsize*/) {
    BOOST_ASSERT(false);
    return nullptr;
  }

  void deallocate(void* ptr) {
  }

  CFIndex preferredSize(CFIndex size) {
    CFIndex preferredSize = size + (16 - (size % 16)); // Align to 16 bytes
    return preferredSize;
  }

  std::vector<char> buffer_;
  std::vector<char>::iterator cursor_;
  std::vector<std::vector<char>::iterator> cursor_stack_;
};

// Allocates the small blocks Core Foundation asks for from pools. Allocation
// shows up in profiles of scans, but this made no difference to how long they
// took, which suggests they're limited by something other than CPU time.
class CfSmallBlockAllocator : public CfAllocator<CfSmallBlockAllocator> {
 public:
  CfSmallBlockAllocator() {
    allocators_.emplace_back(32, 32);
    allocators_.emplace_back(64, 2048);
    allocators_.emplace_back(128, 4096);
    allocators_.emplace_back(256, 512);
    allocators_.emplace_back(512, 512);
    allocators_.emplace_back(1024, 4);
  };

 private:
  friend class CfAllocator<CfSmallBlockAllocator>;

  class SmallBlockAllocator {
   public:
    SmallBlockAllocator(std::size_t block_size, int block_count) {
      buffer_.resize(block_size * block_count);
      for(auto i = buffer_.begin(); i != buffer_.end();
          i += static_cast<std::ptrdiff_t>(block_size)) {
        block_pool_.push_back(&*i);
      }
    }

    void* allocate() {
      if(block_pool_.empty()) {
        return nullptr;
      }

      void* ret = block_pool_.back();
      block_pool_.pop_back();
      return ret;
    }

    void free(void* block) {
      block_pool_.push_back(block);
    }

   private:
    std::vector<char> buffer_;
    std::vector<void*> block_pool_;
  };

  struct Block {
    SmallBlockAllocator* owner;
  };

  static_assert(sizeof(Block) == sizeof(void*));

  void* allocate(std::size_t size) {
    BOOST_ASSERT(size < (std::size_t{1} << 32));
    size = std::max(size + sizeof(Block), std::size_t{32});
    if(size <= 1024) {
      // Subtract 5 because we don't have pools for sizes 1..16 (5 bits).
      auto const index = (32 - 5) - __builtin_clz(size);
      SmallBlockAllocator* allocator = &allocators_[index];
      auto* block = static_cast<Block*>(allocator->allocate());
      if(block) {
        block->owner = allocator;
        return block + 1;
      }
    }
    // Fallback to malloc
    LOG(WARNING) << "Failed to allocate block of size " << size;
    auto* block = static_cast<Block*>(malloc(size));
    block->owner = nullptr;
    return block + 1;
  }

  CFStringRef copyDescription() const {
    return CFStringCreateWithFormat(
        nullptr,
        nullptr,
        CFSTR("CfSmallBlockAllocator: %p"),
        this);
  }

  void* reallocate(void* /*ptr*/, CFIndex /*newsize*/) {
    BOOST_ASSERT(false);
    return nullptr;
  }

  void deallocate(void* ptr) {
    Block* block = static_cast<Block*>(ptr) - 1;
    if(block->owner) {
      block->owner->free(block);
    }
    else {
      free(block);
    }
  }

  CFIndex preferredSize(CFIndex size) {
    CFIndex preferredSize = size + (16 - (size % 16)); // Align to 16 bytes
    return preferredSize;
  }

  std::vector<SmallBlockAllocator> allocators_;
};

// What a scan does with an entry, from kCFURLIsDirectoryKey,
// kCFURLIsRegularFileKey and kCFURLIsVolumeKey, which a scan prefetches.
// Shared with RecordCollector::collects so that it keeps to exactly what a
// scan collects.
enum class Entry { Skip, SkipWithContents, Directory, File };

Entry classify(CFURLRef url) {
  if(is_true(url, kCFURLIsDirectoryKey)) {
    // A scan stays on its root's volume so that everything is collected once,
    // under the path FSEvents reports for it. Other volumes are scanned from
    // their own mount points, if at all. The Data volume's contents are
    // reached through firmlinks such as /Users, which aren't mount points, so
    // its mount point at /System/Volumes/Data is skipped along with the rest.
    if(is_true(url, kCFURLIsVolumeKey)) {
      return Entry::SkipWithContents;
    }
    return Entry::Directory;
  }
  if(is_true(url, kCFURLIsRegularFileKey)) {
    return Entry::File;
  }
  return Entry::Skip;
}

// The UTF-8 form of name, using buffer if CF doesn't already hold it as UTF-8.
template <std::size_t N>
char const* utf8(CFStringRef name, std::array<char, N>& buffer) {
  char const* ptr = CFStringGetCStringPtr(name, kCFStringEncodingUTF8);
  if(!ptr) {
    CFStringGetCString(name, buffer.data(), buffer.size(), kCFStringEncodingUTF8);
    ptr = buffer.data();
  }
  return ptr;
}

CFURLRef create_url(PathView path) {
  CfRef<CFStringRef> string = CFStringCreateWithBytes(
      kCFAllocatorDefault,
      reinterpret_cast<UInt8 const*>(path.string_view().data()),
      static_cast<CFIndex>(path.string_view().size()),
      kCFStringEncodingUTF8,
      FALSE);
  return CFURLCreateWithFileSystemPath(
      kCFAllocatorDefault,
      string,
      kCFURLPOSIXPathStyle,
      true);
}

} // namespace

void RecordCollector::collect_path_impl(
    PathView path,
    Directory path_id,
    std::span<Path const> excluded_paths,
    detail::Executor& /*executor*/) {
  detail::Exclusions const excluded(excluded_paths);
  // Cache these checks outside the loop
  auto const& db = target_->target();
  bool const has_file_size = db.file_columns().has_size();
  bool const has_dir_size = db.directory_columns().has_size();
  bool const has_file_created = db.file_columns().has_created();
  bool const has_dir_created = db.directory_columns().has_created();
  bool const has_file_accessed = db.file_columns().has_accessed();
  bool const has_dir_accessed = db.directory_columns().has_accessed();
  bool const has_file_modified = db.file_columns().has_modified();
  bool const has_dir_modified = db.directory_columns().has_modified();

  boost::container::static_vector<CFStringRef, 8> keys;
  keys.push_back(kCFURLNameKey);
  keys.push_back(kCFURLIsDirectoryKey);
  keys.push_back(kCFURLIsRegularFileKey);
  keys.push_back(kCFURLIsVolumeKey);

  if(has_file_size || has_dir_size) {
    keys.push_back(kCFURLFileSizeKey);
  }
  if(has_file_created || has_dir_created) {
    keys.push_back(kCFURLCreationDateKey);
  }
  if(has_file_accessed || has_dir_accessed) {
    keys.push_back(kCFURLContentAccessDateKey);
  }
  if(has_file_modified || has_dir_modified) {
    keys.push_back(kCFURLContentModificationDateKey);
  }

  // Use default allocator
  CFAllocatorRef allocator = kCFAllocatorDefault;

  void const** keys_data = reinterpret_cast<void const**>(keys.data());
  CfRef<CFArrayRef> property_keys = CFArrayCreate(
      allocator,
      keys_data,
      static_cast<CFIndex>(keys.size()),
      &kCFTypeArrayCallBacks);

  CfRef<CFStringRef> root_path = CFStringCreateWithBytes(
      allocator,
      reinterpret_cast<UInt8 const*>(path.string_view().data()),
      static_cast<CFIndex>(path.string_view().size()),
      kCFStringEncodingUTF8,
      FALSE);

  CfRef<CFURLRef> root_url = CFURLCreateWithFileSystemPath(
      allocator,
      root_path,
      kCFURLPOSIXPathStyle,
      true);

  CfRef<CFURLEnumeratorRef> enumerator = CFURLEnumeratorCreateForDirectoryURL(
      allocator,
      root_url,
      kCFURLEnumeratorDescendRecursively | kCFURLEnumeratorIncludeDirectoriesPreOrder,
      property_keys);

  std::vector<Directory> directory_stack;
  directory_stack.reserve(64);
  directory_stack.push_back(path_id);

  detail::RootAsGiven const as_given(path);

  // Get adders once, outside loop
  auto const& add_file = get_file_adder(db);
  auto const& add_directory = get_directory_adder(db);

  CFURLRef url = nullptr;
  CFErrorRef error = nullptr;
  std::array<char, std::size_t{64} * 1024> name_buffer;
  std::array<char, std::size_t{64} * 1024> error_buffer;

  while(true) {
    CFURLEnumeratorResult const result =
        CFURLEnumeratorGetNextURL(enumerator, &url, &error);

    if(result == kCFURLEnumeratorEnd) {
      break;
    }

    if(result == kCFURLEnumeratorError) {
      CfRef<CFStringRef> errorDesc = CFErrorCopyDescription(error);
      CFStringGetCString(
          errorDesc,
          error_buffer.data(),
          error_buffer.size(),
          kCFStringEncodingUTF8);
      LOG(INFO) << error_buffer.data();
      CFRelease(error);
      error = nullptr;
      continue;
    }

    CFIndex const depth = CFURLEnumeratorGetDescendentLevel(enumerator);
    directory_stack.resize(depth);

    Entry const entry = classify(url);
    if(entry == Entry::SkipWithContents) {
      CFURLEnumeratorSkipDescendents(enumerator);
      continue;
    }
    if(entry == Entry::Skip) {
      continue;
    }

    Directory const parent = directory_stack.back();
    CfRef<CFStringRef> name = copy_property<CFStringRef>(url, kCFURLNameKey);
    char const* name_ptr = utf8(name, name_buffer);

    if(entry == Entry::Directory) {
      // Excluded directories are neither recorded nor read. Only those with
      // an excluded directory's name need their paths compared.
      if(excluded.may_exclude(StringView(name_ptr))) {
        std::array<char, PATH_MAX> url_path{};
        if(CFURLGetFileSystemRepresentation(
               url,
               true,
               reinterpret_cast<UInt8*>(url_path.data()),
               url_path.size()) &&
           excluded.contains(as_given(url_path.data()))) {
          CFURLEnumeratorSkipDescendents(enumerator);
          continue;
        }
      }
      Directory new_id = add_directory(*target_, parent, name_ptr, url);
      report_progress();
      directory_stack.push_back(new_id);
    }
    else {
      add_file(*target_, parent, name_ptr, url);
    }
  }
}

bool RecordCollector::collects(
    PathView root,
    PathView path,
    std::span<Path const> excluded_paths) {
  CfRef<CFURLRef> root_url = create_url(root);

  auto entry = [&](PathView at) {
    CfRef<CFURLRef> url = create_url(at);
    return classify(url);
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

} // namespace fsdb
