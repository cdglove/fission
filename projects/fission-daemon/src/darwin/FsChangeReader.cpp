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

#include "fission_daemon/FsChangeReader.hpp"

#include <CoreServices/CoreServices.h>
#include <dispatch/dispatch.h>
#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <boost/filesystem.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "EventPage.hpp"
#include "absl/log/log.h"
#include "fsdb/Path.hpp"
#include "fsdb/PathStat.hpp"
#include "fsdb/RecordCollector.hpp"

namespace fission_daemon {

namespace {

template <typename T>
struct CfRef {
  explicit CfRef(T t)
      : t_(t) {
  }
  ~CfRef() {
    if(t_) {
      CFRelease(t_);
    }
  }
  CfRef(CfRef const&) = delete;
  CfRef& operator=(CfRef const&) = delete;
  CfRef(CfRef&& other) noexcept
      : t_(other.t_) {
    other.t_ = nullptr;
  }
  CfRef& operator=(CfRef&& other) noexcept {
    if(this != &other) {
      if(t_) {
        CFRelease(t_);
      }
      t_ = other.t_;
      other.t_ = nullptr;
    }
    return *this;
  }
  // Converts to the reference, to pass to Core Foundation functions.
  // NOLINTNEXTLINE(misc-explicit-constructor)
  operator T() const {
    return t_;
  }
  T get() const {
    return t_;
  }

 private:
  T t_;
};

using RawEvent = EventPage::Event;

struct EventCollector {
  EventCollector(FSEventStreamEventId since, std::size_t page_bytes)
      : page(since, page_bytes, kFSEventStreamEventFlagItemRenamed) {
  }

  EventPage page;
  bool since_too_old = false;
};

void fs_event_callback(
    ConstFSEventStreamRef /*stream_ref*/,
    void* client_callback_info,
    size_t num_events,
    void* event_paths,
    FSEventStreamEventFlags const* event_flags,
    FSEventStreamEventId const* event_ids) {
  auto* collector = static_cast<EventCollector*>(client_callback_info);
  char* const* paths = static_cast<char**>(event_paths);

  for(size_t i = 0; i < num_events; ++i) {
    FSEventStreamEventFlags const flags = event_flags[i];
    FSEventStreamEventId const id = event_ids[i];

    if(collector->page.after_page(id)) {
      continue;
    }

    if(flags & (kFSEventStreamEventFlagMustScanSubDirs |
                kFSEventStreamEventFlagUserDropped |
                kFSEventStreamEventFlagKernelDropped |
                kFSEventStreamEventFlagEventIdsWrapped)) {
      collector->since_too_old = true;
    }

    // Skip special sentinel flags that do not represent item events
    if(flags & kFSEventStreamEventFlagHistoryDone) {
      continue;
    }

    // Events up to since, which FSEvents may replay, are ignored.
    collector->page.add(
        RawEvent{
            .path = paths[i] ? std::string(paths[i]) : std::string(),
            .flags = flags,
            .id = id,
        });
  }
}

// Whether two consecutive rename events are the two halves of one rename.
// Other renames can be adjacent in the event list, so adjacency isn't enough.
// The halves have consecutive event ids, are the same kind of item, and one
// name still exists while the other doesn't.
bool is_rename_pair(RawEvent const& first, RawEvent const& second) {
  if(!(second.flags & kFSEventStreamEventFlagItemRenamed) ||
     second.id != first.id + 1 || first.path == second.path) {
    return false;
  }

  if((first.flags ^ second.flags) & kFSEventStreamEventFlagItemIsDir) {
    return false;
  }

  boost::system::error_code ec;
  return boost::filesystem::exists(first.path, ec) !=
         boost::filesystem::exists(second.path, ec);
}

// Whether the scan of whichever mount point holds path, the longest that
// does, collects it, leaving out the excluded paths. Changes are only
// reported for what a scan collects, so that applying them gives the same
// database a new scan would.
bool collected(
    std::vector<std::string> const& mount_points,
    std::vector<fsdb::Path> const& excluded,
    std::string_view path) {
  std::string_view root;
  for(std::string_view mount_point : mount_points) {
    while(mount_point.size() > 1 && mount_point.back() == '/') {
      mount_point.remove_suffix(1);
    }
    bool const contains = path.starts_with(mount_point) &&
                          (path.size() == mount_point.size() ||
                           mount_point.back() == '/' ||
                           path[mount_point.size()] == '/');
    if(contains && mount_point.size() > root.size()) {
      root = mount_point;
    }
  }
  return !root.empty() && fsdb::RecordCollector::collects(root, path, excluded);
}

void populate_stats(
    ChangeRecord& rec,
    RequestChangesSince const& request,
    fsdb::PathStat const& stat_tool) {
  if(rec.change_type == ChangeRecord::RecordChangeType::Delete) {
    return;
  }

  bool const want_size = rec.is_directory ? request.include_directory_size
                                          : request.include_file_size;
  bool const want_created = rec.is_directory
                                ? request.include_directory_created_date
                                : request.include_file_created_date;
  bool const want_modified = rec.is_directory
                                 ? request.include_directory_modified_date
                                 : request.include_file_modified_date;
  bool const want_accessed = rec.is_directory
                                 ? request.include_directory_accessed_date
                                 : request.include_file_accessed_date;
  bool const need_stats = want_size || want_created || want_modified ||
                          want_accessed;

  if(!need_stats) {
    return;
  }

  boost::system::error_code ec;
  if(!boost::filesystem::exists(rec.path, ec)) {
    return;
  }

  try {
    // Anything the stat couldn't read, such as the size of a socket, stays
    // missing.
    fsdb::RecordProperties const props = stat_tool.stat(rec.path);
    if(want_size) {
      rec.size = props.size();
    }
    if(want_created) {
      rec.created_date = props.created();
    }
    if(want_modified) {
      rec.modified_date = props.modified();
    }
    if(want_accessed) {
      rec.accessed_date = props.accessed();
    }
  }
  // NOLINTNEXTLINE(bugprone-empty-catch): non-fatal if stat fails
  catch(...) {
  }
}

} // namespace

class FsChangeReader::Impl {
 public:
  explicit Impl(std::size_t page_bytes)
      : page_bytes_(page_bytes) {
  }
  ~Impl() = default;

  std::uint64_t get_current_change_id() const {
    return FSEventsGetCurrentEventId();
  }

  std::vector<std::string> history_ids(std::vector<std::string> const& paths) const {
    std::vector<std::string> ids;
    for(auto const& path : paths) {
      struct stat st;
      if(::stat(path.c_str(), &st) != 0) {
        LOG(WARNING) << "Failed to find the volume of " << path;
        continue;
      }
      CfRef<CFUUIDRef> const uuid(FSEventsCopyUUIDForDevice(st.st_dev));
      if(!uuid) {
        VLOG(1) << "No stored change history for the volume of " << path;
        continue;
      }
      CfRef<CFStringRef> const str(CFUUIDCreateString(kCFAllocatorDefault, uuid));
      std::array<char, 64> buffer;
      if(str && CFStringGetCString(
                    str,
                    buffer.data(),
                    static_cast<CFIndex>(buffer.size()),
                    kCFStringEncodingASCII)) {
        ids.emplace_back(buffer.data());
      }
    }
    std::ranges::sort(ids);
    ids.erase(std::ranges::unique(ids).begin(), ids.end());
    return ids;
  }

  Status get_changes_since(
      RequestChangesSince const& request,
      ChangesSinceResponse& response) const {
    auto const start = std::chrono::steady_clock::now();
    response.header.error_code = ChangesSinceHeader::ErrorCode::Ok;
    response.header.server_first_change_id = 0;
    response.changes.clear();

    if(request.mount_points.empty()) {
      return {StatusCode::InvalidArgument, "mount_points cannot be empty"};
    }

    uint64_t const current_id = get_current_change_id();
    response.footer.history_ids = history_ids(request.mount_points);

    // A history that replaced the one since is in has lost the changes in
    // between, and its ids are unrelated.
    if(request.since != 0 && !request.history_ids.empty()) {
      for(auto const& id : response.footer.history_ids) {
        if(std::ranges::find(request.history_ids, id) == request.history_ids.end()) {
          LOG(WARNING) << "Change history " << id << " is new since change "
                       << request.since;
          response.header.error_code = ChangesSinceHeader::ErrorCode::SinceTooOld;
          response.footer.last_change_id = current_id;
          return Status::ok_status();
        }
      }
    }

    FSEventStreamEventId const stream_since = (request.since == 0)
                                                  ? kFSEventStreamEventIdSinceNow
                                                  : request.since;

    std::vector<CfRef<CFStringRef>> cf_strings;
    cf_strings.reserve(request.mount_points.size());
    std::vector<const void*> raw_strings;
    raw_strings.reserve(request.mount_points.size());

    for(auto const& mp : request.mount_points) {
      cf_strings.emplace_back(CFStringCreateWithCString(
          kCFAllocatorDefault,
          mp.c_str(),
          kCFStringEncodingUTF8));
      raw_strings.push_back(cf_strings.back().get());
    }

    CfRef<CFArrayRef> const paths_to_watch(CFArrayCreate(
        kCFAllocatorDefault,
        raw_strings.data(),
        static_cast<CFIndex>(raw_strings.size()),
        nullptr));

    EventCollector collector(
        (request.since == 0) ? std::numeric_limits<FSEventStreamEventId>::max()
                             : request.since,
        page_bytes_);
    FSEventStreamContext context = {
        .version = 0,
        .info = &collector,
        .retain = nullptr,
        .release = nullptr,
        .copyDescription = nullptr};

    FSEventStreamCreateFlags const flags = kFSEventStreamCreateFlagFileEvents |
                                           kFSEventStreamCreateFlagNoDefer;

    FSEventStreamRef stream = FSEventStreamCreate(
        kCFAllocatorDefault,
        &fs_event_callback,
        &context,
        paths_to_watch.get(),
        stream_since,
        0.0,
        flags);

    if(!stream) {
      return {StatusCode::Internal, "Failed to create FSEventStream"};
    }

    dispatch_queue_t queue = dispatch_queue_create(
        "com.fission.changereader",
        DISPATCH_QUEUE_SERIAL);
    FSEventStreamSetDispatchQueue(stream, queue);

    if(!FSEventStreamStart(stream)) {
      FSEventStreamInvalidate(stream);
      FSEventStreamRelease(stream);
      dispatch_release(queue);
      return {StatusCode::Internal, "Failed to start FSEventStream"};
    }

    // Flush synchronously to ensure all pending events from the log are
    // delivered
    FSEventStreamFlushSync(stream);
    FSEventStreamStop(stream);
    FSEventStreamInvalidate(stream);
    FSEventStreamRelease(stream);
    dispatch_release(queue);

    if(request.since == 0) {
      response.footer.last_change_id = get_current_change_id();
      return Status::ok_status();
    }

    // In order of id, so that the halves of a rename are next to each other
    // in the order is_rename_pair expects.
    std::vector<RawEvent> const events = collector.page.take();
    FSEventStreamEventId const max_id = events.empty() ? 0 : events.back().id;

    if(collector.since_too_old) {
      response.header.error_code = ChangesSinceHeader::ErrorCode::SinceTooOld;
      response.footer.last_change_id = max_id > 0 ? max_id : current_id;
      return Status::ok_status();
    }

    std::vector<fsdb::Path> const excluded(
        request.excluded_paths.begin(),
        request.excluded_paths.end());
    fsdb::PathStat const stat_tool(
        fsdb::PathStatOptions()
            .size(request.include_file_size || request.include_directory_size)
            .created_date(
                request.include_file_created_date ||
                request.include_directory_created_date)
            .modified_date(
                request.include_file_modified_date ||
                request.include_directory_modified_date)
            .accessed_date(
                request.include_file_accessed_date ||
                request.include_directory_accessed_date));

    // Process raw events into ChangeRecords
    for(size_t i = 0; i < events.size(); ++i) {
      auto const& ev = events[i];
      if(ev.path.empty()) {
        continue;
      }

      bool is_dir = (ev.flags & kFSEventStreamEventFlagItemIsDir) != 0;
      if(!is_dir && !(ev.flags & kFSEventStreamEventFlagItemIsFile)) {
        boost::system::error_code ec;
        is_dir = boost::filesystem::is_directory(ev.path, ec);
      }

      // Check for rename pairs
      if((ev.flags & kFSEventStreamEventFlagItemRenamed) &&
         (i + 1 < events.size() && is_rename_pair(ev, events[i + 1]))) {
        // A rename is reported as two events, one for each name, but not
        // necessarily in order. The name that no longer exists is the old one.
        auto const& next_ev = events[i + 1];
        boost::system::error_code ec;
        bool const first_is_old = !boost::filesystem::exists(ev.path, ec);
        ChangeRecord rec;
        rec.change_type = ChangeRecord::RecordChangeType::Rename;
        rec.is_directory = is_dir;
        rec.old_path = first_is_old ? ev.path : next_ev.path;
        rec.path = first_is_old ? next_ev.path : ev.path;
        if(collected(request.mount_points, excluded, rec.path)) {
          populate_stats(rec, request, stat_tool);
        }
        else {
          // It's moved to where a scan doesn't collect it, so as far as
          // the database goes it's gone.
          rec.change_type = ChangeRecord::RecordChangeType::Delete;
          rec.path = std::move(rec.old_path);
          rec.old_path.clear();
        }
        response.changes.push_back(std::move(rec));
        ++i; // Consumed pair
        continue;
      }

      // Events are coalesced, so one can carry both Created and Removed, and
      // the order of events says little about what's there now. Report what's
      // on disk instead of what the flags suggest. What's no longer there
      // can't be checked against what a scan collects, but removing
      // something the database doesn't have changes nothing.
      boost::system::error_code ec;
      bool const exists = boost::filesystem::exists(ev.path, ec);
      ChangeRecord rec;
      rec.path = ev.path;
      if(!exists) {
        rec.is_directory = is_dir;
        rec.change_type = ChangeRecord::RecordChangeType::Delete;
      }
      else {
        rec.is_directory = boost::filesystem::is_directory(ev.path, ec);
        if(ev.flags & (kFSEventStreamEventFlagItemRenamed |
                       kFSEventStreamEventFlagItemCreated |
                       kFSEventStreamEventFlagItemRemoved)) {
          rec.change_type = ChangeRecord::RecordChangeType::Create;
        }
        else if(
            ev.flags & (kFSEventStreamEventFlagItemModified |
                        kFSEventStreamEventFlagItemInodeMetaMod |
                        kFSEventStreamEventFlagItemFinderInfoMod |
                        kFSEventStreamEventFlagItemChangeOwner |
                        kFSEventStreamEventFlagItemXattrMod)) {
          rec.change_type = ChangeRecord::RecordChangeType::Modify;
        }
        else {
          continue;
        }
        // Only what a scan collects: regular files and directories, and not
        // anything it skips, such as the contents of a network mount.
        if(!collected(request.mount_points, excluded, rec.path)) {
          continue;
        }
        populate_stats(rec, request, stat_tool);
      }
      response.changes.push_back(std::move(rec));
    }

    if(collector.page.full()) {
      // The next request starts after the page.
      response.footer.last_change_id = collector.page.last_id();
      response.footer.more = true;
    }
    else {
      response.footer.last_change_id = std::max({max_id, current_id, request.since});
    }
    // The filesystem changes all the time, so this is only logged with
    // --v=2; VLOG(1) goes to the verbose log by default.
    if(!events.empty()) {
      VLOG(2) << "Read " << events.size() << " events after " << request.since
              << " up to " << response.footer.last_change_id << " as "
              << response.changes.size() << " changes in "
              << std::chrono::duration<double>(
                     std::chrono::steady_clock::now() - start)
                     .count()
              << "s" << (response.footer.more ? ", with more to come" : "");
    }
    return Status::ok_status();
  }

 private:
  std::size_t page_bytes_;
};

FsChangeReader::FsChangeReader(std::size_t page_bytes)
    : impl_(std::make_unique<Impl>(page_bytes)) {
}
FsChangeReader::~FsChangeReader() = default;
FsChangeReader::FsChangeReader(FsChangeReader&&) noexcept = default;
FsChangeReader& FsChangeReader::operator=(FsChangeReader&&) noexcept = default;

std::uint64_t FsChangeReader::get_current_change_id(
    std::vector<std::string> const& /*paths*/) const {
  return impl_->get_current_change_id();
}

std::vector<std::string> FsChangeReader::history_ids(
    std::vector<std::string> const& paths) const {
  return impl_->history_ids(paths);
}

Status FsChangeReader::get_changes_since(
    RequestChangesSince const& request,
    ChangesSinceResponse& response) {
  return impl_->get_changes_since(request, response);
}

} // namespace fission_daemon
