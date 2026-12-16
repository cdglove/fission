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

#include "CollectsPath.hpp"
#include "DatalessMaterialization.hpp"
#include "absl/log/log.h"
#include "fsdb/BulkRecordAdder.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Path.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/detail/Executor.hpp"

#include <fcntl.h>
#include <sys/attr.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/vnode.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <system_error>
#include <ctime>
#include <exception>
#include <iterator>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace fsdb {
namespace {

// Room for a few hundred entries per call. Each thread that lists keeps one.
constexpr std::size_t kListingBufferSize = std::size_t{256} * 1024;

// Which of the optional columns the database has, for files and directories.
struct ColumnFlags {
  explicit ColumnFlags(Database const& db)
      : file_size(db.file_columns().has_size())
      , file_created(db.file_columns().has_created())
      , file_modified(db.file_columns().has_modified())
      , file_accessed(db.file_columns().has_accessed())
      , directory_created(db.directory_columns().has_created())
      , directory_modified(db.directory_columns().has_modified())
      , directory_accessed(db.directory_columns().has_accessed()) {
  }

  bool file_size;
  bool file_created;
  bool file_modified;
  bool file_accessed;
  bool directory_created;
  bool directory_modified;
  bool directory_accessed;
};

// What a scan reads for each entry. Only the attributes for columns the
// database has are requested, so the kernel doesn't fetch the rest.
attrlist scan_attributes(ColumnFlags const& columns) {
  attrlist attrs = {};
  attrs.bitmapcount = ATTR_BIT_MAP_COUNT;
  attrs.commonattr = ATTR_CMN_RETURNED_ATTRS | ATTR_CMN_ERROR | ATTR_CMN_NAME |
                     ATTR_CMN_OBJTYPE;
  if(columns.file_created || columns.directory_created) {
    attrs.commonattr |= ATTR_CMN_CRTIME;
  }
  if(columns.file_modified || columns.directory_modified) {
    attrs.commonattr |= ATTR_CMN_MODTIME;
  }
  if(columns.file_accessed || columns.directory_accessed) {
    attrs.commonattr |= ATTR_CMN_ACCTIME;
  }
  // Firmlinks report their own times, so they're found by their flags and
  // their times read again from where they lead.
  if(attrs.commonattr & (ATTR_CMN_CRTIME | ATTR_CMN_MODTIME | ATTR_CMN_ACCTIME)) {
    attrs.commonattr |= ATTR_CMN_FLAGS;
  }
  // Mount points are skipped, so that a scan stays on its root's volume.
  attrs.dirattr = ATTR_DIR_MOUNTSTATUS;
  if(columns.file_size) {
    attrs.fileattr = ATTR_FILE_DATALENGTH;
  }
  return attrs;
}

// One file or directory read from a listing. Attributes that weren't
// requested or returned are 0.
struct Entry {
  std::uint32_t name_offset = 0;
  std::uint32_t name_size = 0;
  bool directory = false;
  std::uint64_t size = 0;
  std::time_t created = 0;
  std::time_t modified = 0;
  std::time_t accessed = 0;
};

// A directory to list, and the record already added for it.
struct Listing {
  std::string path;
  Directory directory;
};

// The entries from one buffer of a listing. A large directory arrives as
// several batches.
struct Batch {
  Directory parent;
  std::string parent_path;
  std::vector<Entry> entries;
  std::string names;

  StringView name(Entry const& entry) const {
    return {names.data() + entry.name_offset, entry.name_size};
  }
};

template <typename T>
T read_attribute(char const*& at) {
  T value;
  std::memcpy(&value, at, sizeof(T));
  at += sizeof(T);
  return value;
}

std::string child_path(std::string const& parent, StringView name) {
  std::string path;
  path.reserve(parent.size() + 1 + name.size());
  path = parent;
  if(path.empty() || path.back() != '/') {
    path += '/';
  }
  path.append(name);
  return path;
}

// Reads the times of the directory a firmlink leads to into entry. A
// firmlink's own times are those of its placeholder on the System volume,
// which don't change.
void read_firmlink_times(std::string const& path, attrlist const& scan, Entry& entry) {
  attrlist attrs = {};
  attrs.bitmapcount = ATTR_BIT_MAP_COUNT;
  attrs.commonattr = ATTR_CMN_RETURNED_ATTRS |
                     (scan.commonattr &
                      (ATTR_CMN_CRTIME | ATTR_CMN_MODTIME | ATTR_CMN_ACCTIME));
  struct {
    std::uint32_t length;
    attribute_set_t returned;
    // The layout getattrlist writes.
    // NOLINTNEXTLINE(modernize-avoid-c-arrays)
    timespec times[3];
  } __attribute__((packed)) buffer = {};
  if(::getattrlist(path.c_str(), &attrs, &buffer, sizeof(buffer), 0) != 0) {
    return;
  }
  char const* at = reinterpret_cast<char const*>(&buffer.times);
  if(buffer.returned.commonattr & ATTR_CMN_CRTIME) {
    entry.created = read_attribute<timespec>(at).tv_sec;
  }
  if(buffer.returned.commonattr & ATTR_CMN_MODTIME) {
    entry.modified = read_attribute<timespec>(at).tv_sec;
  }
  if(buffer.returned.commonattr & ATTR_CMN_ACCTIME) {
    entry.accessed = read_attribute<timespec>(at).tv_sec;
  }
}

// Reads the count packed entries in buffer, listed with attrs, into batch.
// Attributes are packed in bit order within each group, common then directory
// then file, and only those returned are present, which the returned
// attribute set says.
void decode_entries(char const* buffer, int count, attrlist const& attrs, Batch& batch) {
  char const* next = buffer;
  for(int i = 0; i < count; ++i) {
    char const* at = next;
    next += read_attribute<std::uint32_t>(at);

    auto const returned = read_attribute<attribute_set_t>(at);
    if(returned.commonattr & ATTR_CMN_ERROR) {
      if(auto error = read_attribute<std::uint32_t>(at); error != 0) {
        LOG(INFO) << "Failed to read an entry of " << batch.parent_path << " ("
                  << std::error_code(
                         static_cast<int>(error),
                         std::generic_category())
                         .message()
                  << ")";
        continue;
      }
    }

    StringView name;
    if(returned.commonattr & ATTR_CMN_NAME) {
      char const* reference_at = at;
      auto const reference = read_attribute<attrreference_t>(at);
      // The length includes the terminating null.
      name = StringView(
          reference_at + reference.attr_dataoffset,
          reference.attr_length > 0 ? reference.attr_length - 1 : 0);
    }

    fsobj_type_t type = VNON;
    if(returned.commonattr & ATTR_CMN_OBJTYPE) {
      type = read_attribute<fsobj_type_t>(at);
    }

    Entry entry;
    if(returned.commonattr & ATTR_CMN_CRTIME) {
      entry.created = read_attribute<timespec>(at).tv_sec;
    }
    if(returned.commonattr & ATTR_CMN_MODTIME) {
      entry.modified = read_attribute<timespec>(at).tv_sec;
    }
    if(returned.commonattr & ATTR_CMN_ACCTIME) {
      entry.accessed = read_attribute<timespec>(at).tv_sec;
    }
    std::uint32_t flags = 0;
    if(returned.commonattr & ATTR_CMN_FLAGS) {
      flags = read_attribute<std::uint32_t>(at);
    }

    if(type == VDIR) {
      std::uint32_t mount_status = 0;
      if(returned.dirattr & ATTR_DIR_MOUNTSTATUS) {
        mount_status = read_attribute<std::uint32_t>(at);
      }
      // Other volumes are scanned from their own mount points, if at all.
      // The Data volume's contents are reached through firmlinks such as
      // /Users, which aren't mount points, so its mount point at
      // /System/Volumes/Data is skipped along with the rest.
      if(mount_status & DIR_MNTSTATUS_MNTPOINT) {
        continue;
      }
      entry.directory = true;
      if((flags & SF_FIRMLINK) && !name.empty()) {
        read_firmlink_times(child_path(batch.parent_path, name), attrs, entry);
      }
    }
    else if(type == VREG) {
      if(returned.fileattr & ATTR_FILE_DATALENGTH) {
        entry.size = read_attribute<off_t>(at);
      }
    }
    else {
      continue;
    }

    if(name.empty()) {
      continue;
    }
    entry.name_offset = static_cast<std::uint32_t>(batch.names.size());
    entry.name_size = static_cast<std::uint32_t>(name.size());
    batch.names.append(name);
    batch.entries.push_back(entry);
  }
}

// What the scanning threads share. The runners given to the executor hold it
// too, because one can start after the scan has finished, find nothing to
// list, and return.
class ScanState {
 public:
  explicit ScanState(attrlist attributes)
      : attributes_(attributes) {
  }

  // Lists directories until none are waiting. This is what a runner does.
  void run() {
    std::unique_lock<std::mutex> lock(mutex_);
    while(!pending_.empty() && !error_) {
      Listing const listing = std::move(pending_.back());
      pending_.pop_back();
      ++listing_;
      lock.unlock();
      list(listing);
      lock.lock();
      --listing_;
      changed_.notify_all();
    }
    --runners_;
  }

 private:
  friend class Scan;

  // Reads one directory, handing its entries over a buffer at a time.
  void list(Listing const& listing) noexcept {
    try {
      // Materialization is controlled per thread, so each listing sets it on
      // the thread it runs on.
      DatalessMaterializationOff const dataless_off;

      // The root may be reached through a symbolic link, but nothing below
      // it is.
      int flags = O_RDONLY | O_DIRECTORY | O_CLOEXEC;
      if(listing.directory != root_) {
        flags |= O_NOFOLLOW;
      }
      int const fd = ::open(listing.path.c_str(), flags);
      if(fd < 0) {
        LOG(INFO) << "Failed to open " << listing.path << " ("
                  << std::error_code(errno, std::generic_category()).message()
                  << ")";
        return;
      }
      struct Closer {
        ~Closer() {
          ::close(fd);
        }
        int fd;
      } const closer{fd};

      thread_local std::vector<char> buffer(kListingBufferSize);
      attrlist attributes = attributes_;
      while(true) {
        int const count =
            ::getattrlistbulk(fd, &attributes, buffer.data(), buffer.size(), 0);
        if(count < 0) {
          LOG(INFO) << "Failed to list " << listing.path << " ("
                    << std::error_code(errno, std::generic_category()).message()
                    << ")";
          break;
        }
        if(count == 0) {
          break;
        }
        Batch batch;
        batch.parent = listing.directory;
        batch.parent_path = listing.path;
        decode_entries(buffer.data(), count, attributes_, batch);

        std::scoped_lock lock(mutex_);
        ready_.push_back(std::move(batch));
        changed_.notify_all();
      }
    }
    catch(...) {
      std::scoped_lock lock(mutex_);
      if(!error_) {
        error_ = std::current_exception();
      }
      changed_.notify_all();
    }
  }

  attrlist const attributes_;
  Directory root_;

  std::mutex mutex_;
  std::condition_variable changed_;
  // Directories waiting to be listed, taken from the back so that the scan
  // goes depth first and the list stays short.
  std::vector<Listing> pending_;
  // Listed entries waiting to be added.
  std::vector<Batch> ready_;
  // Listings in progress, on any thread.
  std::uint32_t listing_ = 0;
  // Runners given to the executor that haven't returned.
  std::uint32_t runners_ = 0;
  std::exception_ptr error_;
};

// The calling thread's side of a scan. Only the calling thread adds records,
// so a directory is only listed once its record has been added, and every
// batch already knows its parent.
class Scan {
 public:
  Scan(detail::Executor& executor, attrlist attributes, Listing root)
      : executor_(executor)
      , state_(std::make_shared<ScanState>(attributes))
      , max_runners_(std::max(1u, std::thread::hardware_concurrency())) {
    state_->root_ = root.directory;
    std::vector<Listing> listings;
    listings.push_back(std::move(root));
    queue(listings);
  }

  // Leaves nothing listing after the scan, even if adding records threw.
  ~Scan() {
    std::unique_lock<std::mutex> lock(state_->mutex_);
    state_->pending_.clear();
    state_->changed_.wait(lock, [this] { return state_->listing_ == 0; });
  }

  Scan(Scan const&) = delete;
  Scan& operator=(Scan const&) = delete;

  // Queues directories to list, and gives the executor runners for them.
  // Clears listings.
  void queue(std::vector<Listing>& listings) {
    if(listings.empty()) {
      return;
    }
    std::uint32_t runners = 0;
    {
      std::scoped_lock lock(state_->mutex_);
      std::ranges::move(listings, std::back_inserter(state_->pending_));
      auto const wanted = static_cast<std::uint32_t>(state_->pending_.size());
      runners = std::min(wanted, max_runners_ - state_->runners_);
      state_->runners_ += runners;
    }
    listings.clear();

    for(std::uint32_t i = 0; i < runners; ++i) {
      try {
        executor_.submit([state = state_] { state->run(); });
      }
      catch(...) {
        // What the runner would have listed is listed by next().
        std::scoped_lock lock(state_->mutex_);
        --state_->runners_;
      }
    }
  }

  // Swaps the next listed entries into batches, which should be empty.
  // Returns false when everything has been listed. While nothing else is
  // listing, which happens if the executor hasn't got to the runners, this
  // lists on the calling thread, so the scan finishes even if the executor
  // never runs them.
  bool next(std::vector<Batch>& batches) {
    std::unique_lock<std::mutex> lock(state_->mutex_);
    while(true) {
      if(state_->error_) {
        state_->pending_.clear();
        state_->changed_.wait(lock, [this] { return state_->listing_ == 0; });
        std::rethrow_exception(state_->error_);
      }
      if(!state_->ready_.empty()) {
        std::swap(batches, state_->ready_);
        return true;
      }
      if(state_->listing_ == 0) {
        if(state_->pending_.empty()) {
          return false;
        }
        Listing const listing = std::move(state_->pending_.back());
        state_->pending_.pop_back();
        ++state_->listing_;
        lock.unlock();
        state_->list(listing);
        lock.lock();
        --state_->listing_;
        continue;
      }
      state_->changed_.wait(lock);
    }
  }

 private:
  detail::Executor& executor_;
  std::shared_ptr<ScanState> state_;
  std::uint32_t const max_runners_;
};

// What a scan does with an entry. Shared with RecordCollector::collects so
// that it keeps to exactly what a scan collects.
enum class Kind { Skip, Directory, File };

Kind classify(PathView path) {
  attrlist attrs = {};
  attrs.bitmapcount = ATTR_BIT_MAP_COUNT;
  attrs.commonattr = ATTR_CMN_RETURNED_ATTRS | ATTR_CMN_OBJTYPE;
  attrs.dirattr = ATTR_DIR_MOUNTSTATUS;
  struct {
    std::uint32_t length;
    attribute_set_t returned;
    fsobj_type_t type;
    std::uint32_t mount_status;
  } __attribute__((packed)) buffer = {};

  std::string const p(path.string_view());
  if(::getattrlist(p.c_str(), &attrs, &buffer, sizeof(buffer), FSOPT_NOFOLLOW) !=
     0) {
    return Kind::Skip;
  }
  if(!(buffer.returned.commonattr & ATTR_CMN_OBJTYPE)) {
    return Kind::Skip;
  }
  if(buffer.type == VDIR) {
    bool const mount_point = (buffer.returned.dirattr & ATTR_DIR_MOUNTSTATUS) &&
                             (buffer.mount_status & DIR_MNTSTATUS_MNTPOINT);
    return mount_point ? Kind::Skip : Kind::Directory;
  }
  return buffer.type == VREG ? Kind::File : Kind::Skip;
}

} // namespace

void RecordCollector::collect_path_impl(
    PathView path,
    Directory path_id,
    std::span<Path const> excluded_paths,
    detail::Executor& executor) {
  std::string root(detail::without_trailing_separators(path).string_view());
  detail::Exclusions const excluded(excluded_paths);

  ColumnFlags const columns(target_->target());
  Scan scan(
      executor,
      scan_attributes(columns),
      Listing{.path = std::move(root), .directory = path_id});

  std::vector<Batch> batches;
  std::vector<Listing> found;
  while(scan.next(batches)) {
    for(Batch const& batch : batches) {
      for(Entry const& entry : batch.entries) {
        StringView const name = batch.name(entry);
        RecordProperties props(name);
        if(entry.directory) {
          // Excluded directories are neither recorded nor read.
          std::string dir_path = child_path(batch.parent_path, name);
          if(excluded.may_exclude(name) && excluded.contains(dir_path)) {
            continue;
          }
          if(columns.directory_created) {
            props.created(entry.created);
          }
          if(columns.directory_modified) {
            props.modified(entry.modified);
          }
          if(columns.directory_accessed) {
            props.accessed(entry.accessed);
          }
          Directory const dir = target_->add_directory_unordered(batch.parent, props);
          report_progress();
          if(dir != Directory()) {
            found.push_back({.path = std::move(dir_path), .directory = dir});
          }
        }
        else {
          if(columns.file_size) {
            props.size(entry.size);
          }
          if(columns.file_created) {
            props.created(entry.created);
          }
          if(columns.file_modified) {
            props.modified(entry.modified);
          }
          if(columns.file_accessed) {
            props.accessed(entry.accessed);
          }
          target_->add_file_unordered(batch.parent, props);
        }
      }
    }
    batches.clear();
    scan.queue(found);
  }
}

bool RecordCollector::collects(
    PathView root,
    PathView path,
    std::span<Path const> excluded_paths) {
  return detail::collects_below(
      root,
      path,
      detail::Exclusions(excluded_paths),
      [](PathView dir) { return classify(dir) == Kind::Directory; },
      [](PathView record) { return classify(record) != Kind::Skip; });
}

} // namespace fsdb
