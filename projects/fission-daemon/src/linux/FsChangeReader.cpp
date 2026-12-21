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

#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/fanotify.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <boost/container_hash/hash.hpp>
#include <boost/filesystem.hpp>
#include <boost/unordered/unordered_flat_map.hpp>
#include <boost/unordered/unordered_flat_set.hpp>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <ios>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "absl/flags/flag.h"
#include "absl/log/log.h"
#include "fsdb/Path.hpp"
#include "fsdb/PathStat.hpp"
#include "fsdb/RecordCollector.hpp"

ABSL_FLAG(
    std::size_t,
    change_buffer_mb,
    32,
    "Maximum memory in MiB for the in-memory filesystem change buffer");

namespace fission_daemon {

namespace {

constexpr std::size_t kOverheadBytes = 64;
constexpr std::size_t kMaxDirCacheEntries = 8192;
constexpr std::size_t kReadBufferBytes = 65536;

struct UniqueFd {
  int fd = -1;

  UniqueFd() = default;
  explicit UniqueFd(int f)
      : fd(f) {
  }
  ~UniqueFd() {
    reset();
  }
  UniqueFd(UniqueFd const&) = delete;
  UniqueFd& operator=(UniqueFd const&) = delete;
  UniqueFd(UniqueFd&& other) noexcept
      : fd(std::exchange(other.fd, -1)) {
  }
  UniqueFd& operator=(UniqueFd&& other) noexcept {
    if(this != &other) {
      reset();
      fd = std::exchange(other.fd, -1);
    }
    return *this;
  }

  void reset(int f = -1) noexcept {
    if(fd >= 0) {
      ::close(fd);
    }
    fd = f;
  }

  explicit operator bool() const noexcept {
    return fd >= 0;
  }
};

struct FsidKey {
  std::int32_t v0 = 0;
  std::int32_t v1 = 0;

  bool operator==(FsidKey const&) const = default;
};

struct FsidKeyHash {
  std::size_t operator()(FsidKey const& k) const noexcept {
    auto const a = static_cast<std::uint64_t>(static_cast<std::uint32_t>(k.v0));
    auto const b = static_cast<std::uint64_t>(static_cast<std::uint32_t>(k.v1));
    return std::hash<std::uint64_t>{}((a << 32) | b);
  }
};

struct DirHandleKey {
  FsidKey fsid;
  int handle_type = 0;
  std::string handle_bytes;

  bool operator==(DirHandleKey const&) const = default;
};

struct DirHandleKeyHash {
  std::size_t operator()(DirHandleKey const& k) const noexcept {
    std::size_t seed = FsidKeyHash{}(k.fsid);
    boost::hash_combine(seed, k.handle_type);
    boost::hash_combine(seed, k.handle_bytes);
    return seed;
  }
};

struct BufferedEvent {
  std::uint64_t seq = 0;
  ChangeRecord::RecordChangeType change_type = ChangeRecord::RecordChangeType::Create;
  bool is_directory = false;
  std::string path;
  std::string old_path;

  std::size_t estimated_bytes() const noexcept {
    return sizeof(BufferedEvent) + path.size() + old_path.size() + kOverheadBytes;
  }
};

std::string format_history_id(dev_t dev) {
  static std::random_device rd;
  std::uint64_t const token =
      (static_cast<std::uint64_t>(rd()) << 32) | static_cast<std::uint64_t>(rd());
  std::array<char, 64> buf{};
  std::snprintf(
      buf.data(),
      buf.size(),
      "%u:%u:%016llx",
      major(dev),
      minor(dev),
      static_cast<unsigned long long>(token));
  return buf.data();
}

std::string join_path(std::string_view dir, std::string_view name) {
  if(name.empty() || name == ".") {
    return std::string(dir);
  }
  if(dir.empty() || dir == "/") {
    std::string out;
    out.reserve(1 + name.size());
    out.push_back('/');
    out.append(name);
    return out;
  }
  std::string out;
  out.reserve(dir.size() + 1 + name.size());
  out.append(dir);
  if(out.back() != '/') {
    out.push_back('/');
  }
  out.append(name);
  return out;
}

bool path_is_under(std::string_view path, std::string_view dir) {
  if(dir.empty()) {
    return false;
  }
  if(dir == "/") {
    return path.starts_with('/') && path.size() > 1;
  }
  return path.starts_with(dir) && path.size() > dir.size() &&
         path[dir.size()] == '/';
}

// Whether the scan of whichever mount point holds path, the longest that
// does, collects it, leaving out the excluded paths.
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

bool under_any_mount_point(
    std::vector<std::string> const& mount_points,
    std::string_view path) {
  for(std::string_view mount_point : mount_points) {
    while(mount_point.size() > 1 && mount_point.back() == '/') {
      mount_point.remove_suffix(1);
    }
    bool const contains = path.starts_with(mount_point) &&
                          (path.size() == mount_point.size() ||
                           mount_point.back() == '/' ||
                           path[mount_point.size()] == '/');
    if(contains) {
      return true;
    }
  }
  return false;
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
  if(!want_size && !want_created && !want_modified && !want_accessed) {
    return;
  }

  boost::system::error_code ec;
  if(!boost::filesystem::exists(rec.path, ec)) {
    return;
  }

  try {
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

struct ParsedFid {
  FsidKey fsid;
  int handle_type = 0;
  std::string handle_bytes;
  std::string name;
};

bool parse_fid_info(
    struct fanotify_event_info_header const* header,
    char const* record_end,
    ParsedFid& out) {
  if(header->len < sizeof(struct fanotify_event_info_fid) +
                       sizeof(struct file_handle)) {
    LOG_FIRST_N(WARNING, 10) << "fanotify info record too short: " << header->len;
    return false;
  }
  auto const* fid =
      reinterpret_cast<struct fanotify_event_info_fid const*>(header);
  auto const* fh = reinterpret_cast<struct file_handle const*>(fid->handle);
  char const* handle_data = reinterpret_cast<char const*>(fh->f_handle);
  char const* name_start = handle_data + fh->handle_bytes;
  if(name_start > record_end) {
    LOG_FIRST_N(WARNING, 10)
        << "fanotify handle_bytes out of bounds: " << fh->handle_bytes;
    return false;
  }

  out.fsid = FsidKey{.v0 = fid->fsid.val[0], .v1 = fid->fsid.val[1]};
  out.handle_type = fh->handle_type;
  out.handle_bytes.assign(handle_data, fh->handle_bytes);

  if(name_start < record_end) {
    auto const max_name_len = static_cast<std::size_t>(record_end - name_start);
    std::size_t const len = ::strnlen(name_start, max_name_len);
    out.name.assign(name_start, len);
  }
  else {
    out.name.clear();
  }
  return true;
}

} // namespace

class FsChangeReader::Impl {
 public:
  explicit Impl(std::size_t page_bytes)
      : page_bytes_(page_bytes)
      , max_buffer_bytes_(
            std::max<std::size_t>(1, absl::GetFlag(FLAGS_change_buffer_mb)) *
            1024 * 1024) {
    unsigned int const init_flags = FAN_CLASS_NOTIF | FAN_REPORT_DFID_NAME |
                                    FAN_NONBLOCK | FAN_CLOEXEC |
                                    FAN_UNLIMITED_QUEUE;
    int fd = ::fanotify_init(init_flags, O_RDONLY | O_CLOEXEC);
    if(fd < 0 && errno == EINVAL) {
      // Retry without FAN_UNLIMITED_QUEUE on restricted environments.
      fd = ::fanotify_init(
          FAN_CLASS_NOTIF | FAN_REPORT_DFID_NAME | FAN_NONBLOCK | FAN_CLOEXEC,
          O_RDONLY | O_CLOEXEC);
    }
    if(fd < 0) {
      LOG(WARNING) << "fanotify_init failed ("
                   << std::error_code(errno, std::generic_category()).message()
                   << "); live filesystem change monitoring is disabled.";
      return;
    }
    fanotify_fd_.reset(fd);

    int const wfd = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if(wfd < 0) {
      LOG(WARNING) << "eventfd failed ("
                   << std::error_code(errno, std::generic_category()).message()
                   << "); live filesystem change monitoring is disabled.";
      fanotify_fd_.reset();
      return;
    }
    wake_fd_.reset(wfd);

    reader_thread_ = std::thread([this] { reader_loop(); });
  }

  ~Impl() {
    if(reader_thread_.joinable()) {
      {
        std::scoped_lock const lock(mutex_);
        stopping_ = true;
      }
      std::uint64_t const one = 1;
      [[maybe_unused]] ssize_t const r = ::write(wake_fd_.fd, &one, sizeof(one));
      reader_thread_.join();
    }
  }

  std::uint64_t get_current_change_id(std::vector<std::string> const& paths) {
    if(!fanotify_fd_) {
      return 0;
    }
    ensure_watched(paths);
    drain_fanotify();
    std::scoped_lock const lock(mutex_);
    return current_seq_;
  }

  std::vector<std::string> history_ids(std::vector<std::string> const& paths) {
    if(!fanotify_fd_) {
      return {};
    }
    ensure_watched(paths);
    std::scoped_lock const lock(mutex_);
    std::vector<std::string> ids;
    for(auto const& path : paths) {
      struct stat st{};
      if(::stat(path.c_str(), &st) != 0) {
        continue;
      }
      if(auto it = dev_to_fs_.find(st.st_dev); it != dev_to_fs_.end()) {
        ids.push_back(it->second->history_id);
      }
    }
    std::ranges::sort(ids);
    ids.erase(std::ranges::unique(ids).begin(), ids.end());
    return ids;
  }

  Status get_changes_since(
      RequestChangesSince const& request,
      ChangesSinceResponse& response) {
    auto const start = std::chrono::steady_clock::now();
    response = ChangesSinceResponse();

    if(request.mount_points.empty()) {
      return {StatusCode::InvalidArgument, "mount_points cannot be empty"};
    }

    if(!fanotify_fd_) {
      return Status::ok_status();
    }

    ensure_watched(request.mount_points);
    drain_fanotify();

    response.footer.history_ids = history_ids(request.mount_points);

    std::uint64_t snapshot_current_seq = 0;
    std::vector<BufferedEvent> page_events;
    bool more = false;
    std::uint64_t page_last_id = 0;

    {
      std::scoped_lock const lock(mutex_);
      snapshot_current_seq = current_seq_;

      if(request.since != 0 && !request.history_ids.empty()) {
        for(auto const& id : response.footer.history_ids) {
          if(std::ranges::find(request.history_ids, id) ==
             request.history_ids.end()) {
            LOG(WARNING) << "Change history " << id << " is new since change "
                         << request.since;
            response.header.error_code =
                ChangesSinceHeader::ErrorCode::SinceTooOld;
            response.footer.last_change_id = snapshot_current_seq;
            return Status::ok_status();
          }
        }
      }

      if(request.since == 0) {
        response.footer.last_change_id = snapshot_current_seq;
        return Status::ok_status();
      }

      if(request.since < oldest_valid_since_ ||
         (overflow_seq_ != 0 && request.since < overflow_seq_)) {
        LOG(WARNING) << "Requested change id " << request.since
                     << " is older than available buffer (oldest valid: "
                     << oldest_valid_since_ << ", overflow: " << overflow_seq_
                     << ")";
        response.header.error_code = ChangesSinceHeader::ErrorCode::SinceTooOld;
        response.header.server_first_change_id = oldest_valid_since_;
        response.footer.last_change_id = snapshot_current_seq;
        return Status::ok_status();
      }

      auto it = std::ranges::upper_bound(
          events_,
          request.since,
          {},
          &BufferedEvent::seq);
      std::size_t bytes = 0;
      while(it != events_.end()) {
        std::size_t const cost =
            it->path.size() + it->old_path.size() + kOverheadBytes;
        if(!page_events.empty() && bytes + cost > page_bytes_) {
          more = true;
          break;
        }
        bytes += cost;
        page_last_id = it->seq;
        page_events.push_back(*it);
        ++it;
      }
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

    for(auto const& ev : page_events) {
      if(ev.change_type == ChangeRecord::RecordChangeType::Rename) {
        bool const old_in = under_any_mount_point(request.mount_points, ev.old_path);
        bool const new_collected =
            collected(request.mount_points, excluded, ev.path);
        if(new_collected && old_in) {
          ChangeRecord rec;
          rec.change_type = ChangeRecord::RecordChangeType::Rename;
          rec.is_directory = ev.is_directory;
          rec.old_path = ev.old_path;
          rec.path = ev.path;
          populate_stats(rec, request, stat_tool);
          response.changes.push_back(std::move(rec));
        }
        else if(new_collected) {
          ChangeRecord rec;
          rec.change_type = ChangeRecord::RecordChangeType::Create;
          rec.is_directory = ev.is_directory;
          rec.path = ev.path;
          populate_stats(rec, request, stat_tool);
          response.changes.push_back(std::move(rec));
        }
        else if(old_in) {
          ChangeRecord rec;
          rec.change_type = ChangeRecord::RecordChangeType::Delete;
          rec.is_directory = ev.is_directory;
          rec.path = ev.old_path;
          response.changes.push_back(std::move(rec));
        }
        continue;
      }

      if(ev.change_type == ChangeRecord::RecordChangeType::Delete) {
        if(!under_any_mount_point(request.mount_points, ev.path)) {
          continue;
        }
        ChangeRecord rec;
        rec.change_type = ChangeRecord::RecordChangeType::Delete;
        rec.is_directory = ev.is_directory;
        rec.path = ev.path;
        response.changes.push_back(std::move(rec));
        continue;
      }

      if(!collected(request.mount_points, excluded, ev.path)) {
        continue;
      }
      ChangeRecord rec;
      rec.change_type = ev.change_type;
      rec.is_directory = ev.is_directory;
      rec.path = ev.path;
      populate_stats(rec, request, stat_tool);
      response.changes.push_back(std::move(rec));
    }

    if(more) {
      response.footer.last_change_id = page_last_id;
      response.footer.more = true;
    }
    else {
      response.footer.last_change_id =
          std::max({page_last_id, snapshot_current_seq, request.since});
    }

    if(!page_events.empty()) {
      VLOG(2) << "Read " << page_events.size() << " events after "
              << request.since << " up to " << response.footer.last_change_id
              << " as " << response.changes.size() << " changes in "
              << std::chrono::duration<double>(
                     std::chrono::steady_clock::now() - start)
                     .count()
              << "s" << (response.footer.more ? ", with more to come" : "");
    }
    return Status::ok_status();
  }

 private:
  struct WatchedFs {
    dev_t dev = 0;
    FsidKey fsid;
    UniqueFd mount_fd;
    std::string history_id;
  };

  void ensure_watched(std::vector<std::string> const& paths) {
    if(!fanotify_fd_) {
      return;
    }
    for(auto const& path : paths) {
      struct stat st{};
      if(::stat(path.c_str(), &st) != 0) {
        LOG(WARNING) << "Failed to stat " << path << " for fanotify watch";
        continue;
      }
      {
        std::scoped_lock const lock(mutex_);
        if(dev_to_fs_.contains(st.st_dev) || unsupported_devs_.contains(st.st_dev)) {
          continue;
        }
      }

      struct statfs sfs{};
      if(::statfs(path.c_str(), &sfs) != 0) {
        LOG(WARNING) << "statfs failed for " << path << " ("
                     << std::error_code(errno, std::generic_category()).message()
                     << ")";
        continue;
      }

      UniqueFd mount_fd(::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
      if(!mount_fd) {
        LOG(WARNING) << "Failed to open mount path " << path << " ("
                     << std::error_code(errno, std::generic_category()).message()
                     << ")";
        continue;
      }

      std::uint64_t mask =
          FAN_CREATE | FAN_DELETE | FAN_CLOSE_WRITE | FAN_ATTRIB | FAN_ONDIR;
#ifdef FAN_RENAME
      mask |= FAN_RENAME;
#else
      mask |= FAN_MOVED_FROM | FAN_MOVED_TO;
#endif
      int rc = ::fanotify_mark(
          fanotify_fd_.fd,
          FAN_MARK_ADD | FAN_MARK_FILESYSTEM,
          mask,
          AT_FDCWD,
          path.c_str());
#ifdef FAN_RENAME
      if(rc < 0 && errno == EINVAL) {
        // Fallback for kernels < 5.17 without FAN_RENAME.
        mask = FAN_CREATE | FAN_DELETE | FAN_MOVED_FROM | FAN_MOVED_TO |
               FAN_CLOSE_WRITE | FAN_ATTRIB | FAN_ONDIR;
        rc = ::fanotify_mark(
            fanotify_fd_.fd,
            FAN_MARK_ADD | FAN_MARK_FILESYSTEM,
            mask,
            AT_FDCWD,
            path.c_str());
      }
#endif
      if(rc < 0) {
        LOG(WARNING) << "fanotify_mark failed for " << path << " ("
                     << std::error_code(errno, std::generic_category()).message()
                     << ")";
        std::scoped_lock const lock(mutex_);
        unsupported_devs_.insert(st.st_dev);
        continue;
      }

      auto watched = std::make_shared<WatchedFs>();
      watched->dev = st.st_dev;
      watched->fsid = FsidKey{.v0 = sfs.f_fsid.__val[0], .v1 = sfs.f_fsid.__val[1]};
      watched->mount_fd = std::move(mount_fd);
      watched->history_id = format_history_id(st.st_dev);

      std::scoped_lock const lock(mutex_);
      if(!dev_to_fs_.contains(st.st_dev)) {
        LOG(INFO) << "Watching filesystem at " << path << " (dev "
                  << major(st.st_dev) << ":" << minor(st.st_dev) << ", fsid "
                  << std::hex << static_cast<std::uint32_t>(watched->fsid.v0)
                  << ":" << static_cast<std::uint32_t>(watched->fsid.v1)
                  << std::dec << ", history " << watched->history_id << ")";
        fsid_to_fs_[watched->fsid] = watched;
        dev_to_fs_[st.st_dev] = std::move(watched);
      }
    }
  }

  void reader_loop() {
    std::array<struct pollfd, 2> fds{};
    fds[0].fd = fanotify_fd_.fd;
    fds[0].events = POLLIN;
    fds[1].fd = wake_fd_.fd;
    fds[1].events = POLLIN;

    while(true) {
      int const rc = ::poll(fds.data(), fds.size(), -1);
      if(rc < 0) {
        if(errno == EINTR) {
          continue;
        }
        LOG(ERROR) << "poll on fanotify fd failed ("
                   << std::error_code(errno, std::generic_category()).message()
                   << ")";
        break;
      }

      if(fds[0].revents & POLLIN) {
        drain_fanotify();
      }
      if(fds[1].revents & POLLIN) {
        std::uint64_t val = 0;
        [[maybe_unused]] ssize_t const r = ::read(wake_fd_.fd, &val, sizeof(val));
        std::scoped_lock const lock(mutex_);
        if(stopping_) {
          break;
        }
      }
    }
  }

  std::string resolve_dir_path(ParsedFid const& fid) {
    int mount_fd = -1;
    {
      std::scoped_lock const lock(mutex_);
      auto it = fsid_to_fs_.find(fid.fsid);
      if(it == fsid_to_fs_.end()) {
        LOG_FIRST_N(WARNING, 10)
            << "fanotify event for unknown fsid " << std::hex
            << static_cast<std::uint32_t>(fid.fsid.v0) << ":"
            << static_cast<std::uint32_t>(fid.fsid.v1) << std::dec;
        return {};
      }
      mount_fd = it->second->mount_fd.fd;
    }

    DirHandleKey cache_key{
        .fsid = fid.fsid,
        .handle_type = fid.handle_type,
        .handle_bytes = fid.handle_bytes,
    };

    // Build a stack-allocated file_handle buffer.
    alignas(struct file_handle) std::array<char, sizeof(struct file_handle) + MAX_HANDLE_SZ>
        fh_buf{};
    if(fid.handle_bytes.size() > MAX_HANDLE_SZ) {
      LOG_FIRST_N(WARNING, 10)
          << "fanotify file_handle too large: " << fid.handle_bytes.size();
      return {};
    }
    auto* fh = reinterpret_cast<struct file_handle*>(fh_buf.data());
    fh->handle_bytes = static_cast<unsigned int>(fid.handle_bytes.size());
    fh->handle_type = fid.handle_type;
    std::memcpy(fh->f_handle, fid.handle_bytes.data(), fid.handle_bytes.size());

    UniqueFd const dir_fd(::open_by_handle_at(mount_fd, fh, O_PATH | O_CLOEXEC));
    if(dir_fd) {
      std::array<char, 64> proc_path{};
      std::snprintf(proc_path.data(), proc_path.size(), "/proc/self/fd/%d", dir_fd.fd);
      std::string resolved(PATH_MAX, '\0');
      ssize_t const n = ::readlink(proc_path.data(), resolved.data(), resolved.size());
      if(n > 0) {
        resolved.resize(static_cast<std::size_t>(n));
        constexpr std::string_view kDeletedSuffix = " (deleted)";
        if(resolved.ends_with(kDeletedSuffix)) {
          resolved.erase(resolved.size() - kDeletedSuffix.size());
        }
        else {
          if(dir_cache_.size() >= kMaxDirCacheEntries) {
            dir_cache_.clear();
          }
          dir_cache_[std::move(cache_key)] = resolved;
        }
        return resolved;
      }
      LOG_FIRST_N(WARNING, 10)
          << "readlink(" << proc_path.data() << ") failed ("
          << std::error_code(errno, std::generic_category()).message() << ")";
    }
    else if(errno != ESTALE) {
      LOG_FIRST_N(WARNING, 10)
          << "open_by_handle_at failed ("
          << std::error_code(errno, std::generic_category()).message()
          << ", handle_bytes=" << fh->handle_bytes
          << ", handle_type=" << fh->handle_type << ")";
    }

    // Parent directory was already deleted (ESTALE); fall back to cached path.
    if(auto it = dir_cache_.find(cache_key); it != dir_cache_.end()) {
      return it->second;
    }
    return {};
  }

  void drain_fanotify() {
    std::scoped_lock const read_lock(read_mutex_);
    alignas(struct fanotify_event_metadata) std::array<char, kReadBufferBytes> buf{};
    std::vector<BufferedEvent> batch;
    bool saw_overflow = false;

    while(true) {
      ssize_t const len = ::read(fanotify_fd_.fd, buf.data(), buf.size());
      if(len <= 0) {
        if(len < 0 && errno == EINTR) {
          continue;
        }
        if(len < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
          LOG(WARNING) << "read(fanotify_fd) failed ("
                       << std::error_code(errno, std::generic_category()).message()
                       << ")";
        }
        break;
      }

      auto const* meta =
          reinterpret_cast<struct fanotify_event_metadata const*>(buf.data());
      ssize_t remaining = len;
      while(FAN_EVENT_OK(meta, remaining)) {
        if(meta->vers != FANOTIFY_METADATA_VERSION) {
          LOG(ERROR) << "Unsupported fanotify metadata version " << meta->vers;
          break;
        }

        if(meta->mask & FAN_Q_OVERFLOW) {
          saw_overflow = true;
          meta = FAN_EVENT_NEXT(meta, remaining);
          continue;
        }

        ParsedFid dfid;
        ParsedFid old_dfid;
        ParsedFid new_dfid;
        bool has_dfid = false;
        bool has_old_dfid = false;
        bool has_new_dfid = false;

        char const* event_end = reinterpret_cast<char const*>(meta) + meta->event_len;
        char const* info_ptr =
            reinterpret_cast<char const*>(meta) + meta->metadata_len;
        while(info_ptr + sizeof(struct fanotify_event_info_header) <= event_end) {
          auto const* hdr =
              reinterpret_cast<struct fanotify_event_info_header const*>(info_ptr);
          if(hdr->len < sizeof(struct fanotify_event_info_header) ||
             info_ptr + hdr->len > event_end) {
            break;
          }
          char const* rec_end = info_ptr + hdr->len;
          switch(hdr->info_type) {
            case FAN_EVENT_INFO_TYPE_DFID_NAME:
            case FAN_EVENT_INFO_TYPE_DFID:
              has_dfid = parse_fid_info(hdr, rec_end, dfid);
              break;
#ifdef FAN_EVENT_INFO_TYPE_OLD_DFID_NAME
            case FAN_EVENT_INFO_TYPE_OLD_DFID_NAME:
              has_old_dfid = parse_fid_info(hdr, rec_end, old_dfid);
              break;
#endif
#ifdef FAN_EVENT_INFO_TYPE_NEW_DFID_NAME
            case FAN_EVENT_INFO_TYPE_NEW_DFID_NAME:
              has_new_dfid = parse_fid_info(hdr, rec_end, new_dfid);
              break;
#endif
            default:
              break;
          }
          info_ptr += hdr->len;
        }

        bool const is_dir = (meta->mask & FAN_ONDIR) != 0;

#ifdef FAN_RENAME
        if((meta->mask & FAN_RENAME) && has_old_dfid && has_new_dfid) {
          std::string const old_dir = resolve_dir_path(old_dfid);
          std::string const new_dir = resolve_dir_path(new_dfid);
          if(!old_dir.empty() && !new_dir.empty()) {
            BufferedEvent ev;
            ev.change_type = ChangeRecord::RecordChangeType::Rename;
            ev.is_directory = is_dir;
            ev.old_path = join_path(old_dir, old_dfid.name);
            ev.path = join_path(new_dir, new_dfid.name);
            if(is_dir) {
              // Invalidate cached paths that may have moved under this rename.
              dir_cache_.clear();
            }
            batch.push_back(std::move(ev));
          }
          meta = FAN_EVENT_NEXT(meta, remaining);
          continue;
        }
#endif

        if(has_dfid) {
          std::string const dir = resolve_dir_path(dfid);
          if(!dir.empty()) {
            std::string const full_path = join_path(dir, dfid.name);
            if(meta->mask & (FAN_CREATE | FAN_MOVED_TO)) {
              batch.push_back(
                  BufferedEvent{
                      .change_type = ChangeRecord::RecordChangeType::Create,
                      .is_directory = is_dir,
                      .path = full_path});
            }
            if(meta->mask & (FAN_CLOSE_WRITE | FAN_ATTRIB)) {
              batch.push_back(
                  BufferedEvent{
                      .change_type = ChangeRecord::RecordChangeType::Modify,
                      .is_directory = is_dir,
                      .path = full_path});
            }
            if(meta->mask & (FAN_DELETE | FAN_MOVED_FROM)) {
              if(is_dir) {
                dir_cache_.clear();
              }
              batch.push_back(
                  BufferedEvent{
                      .change_type = ChangeRecord::RecordChangeType::Delete,
                      .is_directory = is_dir,
                      .path = full_path});
            }
          }
        }

        meta = FAN_EVENT_NEXT(meta, remaining);
      }
    }

    if(!saw_overflow && batch.empty()) {
      return;
    }

    // Because open_by_handle_at resolves parent handles to their current path
    // on disk, a Delete inside a directory that was subsequently renamed in the
    // same burst will resolve under the directory's new path. Rewrite such
    // earlier Deletes back to the pre-rename path so applying events in order
    // removes the entry before the directory rename moves it.
    for(std::size_t i = batch.size(); i-- > 0;) {
      auto const& ren = batch[i];
      if(ren.change_type != ChangeRecord::RecordChangeType::Rename ||
         !ren.is_directory) {
        continue;
      }
      for(std::size_t j = i; j-- > 0;) {
        auto& prev = batch[j];
        if((prev.change_type == ChangeRecord::RecordChangeType::Delete &&
            prev.path == ren.path) ||
           (prev.change_type == ChangeRecord::RecordChangeType::Rename &&
            prev.old_path == ren.path)) {
          break;
        }
        if(prev.change_type == ChangeRecord::RecordChangeType::Delete &&
           path_is_under(prev.path, ren.path)) {
          prev.path = ren.old_path + prev.path.substr(ren.path.size());
        }
      }
    }

    std::scoped_lock const lock(mutex_);
    if(saw_overflow) {
      overflow_seq_ = ++current_seq_;
      events_.clear();
      buffered_bytes_ = 0;
      oldest_valid_since_ = current_seq_;
      LOG(WARNING) << "fanotify queue overflowed; resetting change buffer at "
                   << current_seq_;
    }

    for(auto& ev : batch) {
      ev.seq = ++current_seq_;
      buffered_bytes_ += ev.estimated_bytes();
      events_.push_back(std::move(ev));
    }

    while(buffered_bytes_ > max_buffer_bytes_ && !events_.empty()) {
      oldest_valid_since_ = events_.front().seq;
      buffered_bytes_ -= events_.front().estimated_bytes();
      events_.pop_front();
    }
  }

  std::size_t page_bytes_;
  std::size_t max_buffer_bytes_;
  UniqueFd fanotify_fd_;
  UniqueFd wake_fd_;
  std::thread reader_thread_;

  // Serializes fanotify_fd_ reads and dir_cache_ access between reader_thread_
  // and synchronous drains from request threads.
  std::mutex read_mutex_;
  boost::unordered::unordered_flat_map<DirHandleKey, std::string, DirHandleKeyHash>
      dir_cache_;

  // Protects watched filesystem maps, ring buffer, and sequence counters.
  std::mutex mutex_;
  bool stopping_ = false;
  boost::unordered::unordered_flat_map<dev_t, std::shared_ptr<WatchedFs>> dev_to_fs_;
  boost::unordered::unordered_flat_map<FsidKey, std::shared_ptr<WatchedFs>, FsidKeyHash>
      fsid_to_fs_;
  boost::unordered::unordered_flat_set<dev_t> unsupported_devs_;
  std::deque<BufferedEvent> events_;
  std::size_t buffered_bytes_ = 0;
  std::uint64_t current_seq_ = 1;
  std::uint64_t oldest_valid_since_ = 1;
  std::uint64_t overflow_seq_ = 0;
};

FsChangeReader::FsChangeReader(std::size_t page_bytes)
    : impl_(std::make_unique<Impl>(page_bytes)) {
}
FsChangeReader::~FsChangeReader() = default;
FsChangeReader::FsChangeReader(FsChangeReader&&) noexcept = default;
FsChangeReader& FsChangeReader::operator=(FsChangeReader&&) noexcept = default;

std::uint64_t FsChangeReader::get_current_change_id(
    std::vector<std::string> const& paths) const {
  return impl_->get_current_change_id(paths);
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
