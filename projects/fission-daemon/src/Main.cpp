//
//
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

// fission-daemon is the background service that reads the filesystem for the
// application. It runs as root, or as a Windows service, so that it can read
// every drive, and serves requests on a local domain socket, as described in
// Protocol.hpp. FsReaderServer accepts the connections and runs the requests
// on its threads, and FsReaderServiceImpl carries them out.
//
// The scripts in config/ install it as a launchd daemon on macOS, a systemd
// service on Linux, or a Windows service. Run from a terminal, it serves
// until it's stopped.
#include <memory>
#include <string>

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX 1
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN 1
#  endif
#  include <process.h>
#  include <windows.h>
#  define getpid _getpid
#else
#  include <unistd.h>
#endif

#include <boost/filesystem/path.hpp>

#include "FsReaderServer.hpp"
#include "FsReaderServiceImpl.hpp"
#include "absl/flags/commandlineflag.h"
#include "absl/flags/flag.h"
#include "absl/flags/parse.h"
#include "absl/flags/reflection.h"
#include "absl/log/globals.h"
#include "absl/log/initialize.h"
#include "absl/log/log.h"
#include "absl/log/log_sink_registry.h"
#include "absl/strings/str_format.h"
#include "fission/logging/RotatingFileSink.hpp"
#include "fission_daemon/Protocol.hpp"

#ifdef _WIN32
#  include "win32/WindowsService.hpp"
#endif

ABSL_FLAG(
    std::string,
    socket_path,
    fission_daemon::default_socket_path(),
    "Path to the local domain socket for the service");
ABSL_FLAG(
    std::string,
    log_dir,
    "",
    "Directory for the daemon's log files. Defaults to the system log "
    "directory for Fission when running as root, otherwise the user's.");

namespace {

bool running_as_root() {
#ifdef _WIN32
  SID_IDENTIFIER_AUTHORITY nt_authority = SECURITY_NT_AUTHORITY;
  PSID system_sid = nullptr;
  if(!AllocateAndInitializeSid(
         &nt_authority,
         1,
         SECURITY_LOCAL_SYSTEM_RID,
         0,
         0,
         0,
         0,
         0,
         0,
         0,
         &system_sid)) {
    return false;
  }
  BOOL is_system = FALSE;
  BOOL const ok = CheckTokenMembership(nullptr, system_sid, &is_system);
  FreeSid(system_sid);
  return ok && is_system;
#else
  return geteuid() == 0;
#endif
}

// Registers sink if its file opened, otherwise says why there's no log.
void add_file_sink(RotatingFileSink* sink) {
  if(sink->IsOpen()) {
    absl::AddLogSink(sink);
  }
  else {
    LOG(WARNING) << "Couldn't open log file " << sink->Path().string()
                 << "; not logging to it.";
  }
}

// Log files for the life of the process. Unlike the UI, the daemon keeps
// running, so these roll by size across restarts rather than per session.
struct DaemonLogging {
  // INFO and above, without VLOG detail.
  std::unique_ptr<RotatingFileSink> summary;
  // Everything, including VLOG.
  std::unique_ptr<RotatingFileSink> verbose;

  void start() {
    absl::InitializeLog();

    // VLOG(1) goes to the verbose log unless --v says otherwise.
    if(auto const* v = absl::FindCommandLineFlag("v");
       !v || v->CurrentValue() == v->DefaultValue()) {
      absl::SetGlobalVLogLevel(1);
    }

    boost::filesystem::path dir = absl::GetFlag(FLAGS_log_dir);
    if(dir.empty()) {
      // As root, don't create files in a user's home directory, which sudo
      // leaves in HOME; the user couldn't write there afterwards.
      dir = running_as_root() ? DefaultSystemLogDirectory("Fission")
                              : DefaultLogDirectory("Fission");
    }
    if(dir.empty()) {
      LOG(WARNING) << "Couldn't determine a log directory; not logging to "
                      "files.";
      return;
    }

    summary = std::make_unique<RotatingFileSink>(
        dir / "fission-daemon.log",
        RotatingFileSink::Options{
            .max_file_bytes = std::size_t{10} * 1024 * 1024,
            .max_files = 3,
            .max_verbosity = 0});
    verbose = std::make_unique<RotatingFileSink>(
        dir / "fission-daemon-verbose.log",
        RotatingFileSink::Options{
            .max_file_bytes = std::size_t{20} * 1024 * 1024,
            .max_files = 3});
    add_file_sink(summary.get());
    add_file_sink(verbose.get());
  }

  ~DaemonLogging() {
    for(auto* sink : {summary.get(), verbose.get()}) {
      if(sink && sink->IsOpen()) {
        absl::RemoveLogSink(sink);
      }
    }
  }
};

bool run_server(std::string const& socket_path) {
  fission_daemon::FsReaderServiceImpl service;
  fission_daemon::FsReaderServer server(service, socket_path);
  if(!server.start()) {
    LOG(ERROR) << "Failed to start server on " << socket_path;
    return false;
  }
  LOG(INFO) << "Server listening on " << server.socket_path();

  // Wait for the server to shutdown. Note that some other thread must be
  // responsible for shutting down the server for this call to ever return.
  server.wait();
  return true;
}

} // namespace

int main(int argc, char** argv) {
  absl::ParseCommandLine(argc, argv);
  DaemonLogging logging;
  logging.start();
  LOG(INFO) << "fission-daemon starting (pid " << getpid() << ")";
  std::string const socket_path = absl::GetFlag(FLAGS_socket_path);
#ifdef _WIN32
  // Run from the console when not started by the service control manager.
  switch(fission_daemon::run_windows_service(socket_path)) {
    case fission_daemon::ServiceResult::NotAService:
      break;
    case fission_daemon::ServiceResult::Stopped:
      return 0;
    case fission_daemon::ServiceResult::Failed:
      return 1;
  }
#endif
  return run_server(socket_path) ? 0 : 1;
}
