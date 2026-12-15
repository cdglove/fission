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
#ifndef NOMINMAX
#  define NOMINMAX 1
#endif
#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN 1
#endif

#include "WindowsService.hpp"

#include <condition_variable>
#include <exception>
#include <mutex>
#include <string>

#include "FsReaderServer.hpp"
#include "FsReaderServiceImpl.hpp"
#include "absl/log/log.h"
#include "fission_daemon/Config.hpp"

#include <windows.h>

#include <winsvc.h>

namespace fission_daemon {
namespace {

class DaemonService {
 public:
  explicit DaemonService(std::string const& socket_path)
      : socket_path_(socket_path) {
  }

  DaemonService(DaemonService const&) = delete;
  DaemonService& operator=(DaemonService const&) = delete;

  // Called on the thread the service control manager starts the service on.
  void run() {
    status_handle_ =
        RegisterServiceCtrlHandlerExW(WindowsServiceName, control_handler, this);
    if(!status_handle_) {
      LOG(ERROR) << "Failed to register service control handler. code="
                 << GetLastError();
      result_ = ServiceResult::Failed;
      return;
    }

    status_.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    set_state(SERVICE_START_PENDING, 0);

    try {
      FsReaderServiceImpl service;
      FsReaderServer server(service, socket_path_);
      if(!server.start()) {
        LOG(ERROR) << "Failed to start server on " << socket_path_;
        stop_with_error();
        return;
      }
      LOG(INFO) << "Server listening on " << server.socket_path();
      set_state(SERVICE_RUNNING, SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN);

      {
        std::unique_lock lock(mutex_);
        stop_requested_cv_.wait(lock, [this] { return stop_requested_; });
      }

      LOG(INFO) << "Stopping service";
      server.stop();
    }
    catch(std::exception const& ex) {
      LOG(ERROR) << "Exception in service: " << ex.what();
      stop_with_error();
      return;
    }

    result_ = ServiceResult::Stopped;
    set_state(SERVICE_STOPPED, 0);
  }

  ServiceResult result() const noexcept {
    return result_;
  }

 private:
  static DWORD WINAPI control_handler(
      DWORD control,
      DWORD /*event_type*/,
      LPVOID /*event_data*/,
      LPVOID context) {
    return static_cast<DaemonService*>(context)->handle_control(control);
  }

  DWORD handle_control(DWORD control) {
    switch(control) {
      case SERVICE_CONTROL_STOP:
      case SERVICE_CONTROL_SHUTDOWN: {
        LOG(INFO) << "Stop requested";
        std::lock_guard lock(mutex_);
        if(status_.dwCurrentState != SERVICE_RUNNING) {
          return ERROR_SERVICE_NOT_ACTIVE;
        }
        set_state(SERVICE_STOP_PENDING, 0);
        stop_requested_ = true;
        stop_requested_cv_.notify_one();
        return NO_ERROR;
      }
      case SERVICE_CONTROL_INTERROGATE:
        return NO_ERROR;
      default:
        return ERROR_CALL_NOT_IMPLEMENTED;
    }
  }

  void set_state(DWORD state, DWORD controls_accepted) {
    bool const pending = state == SERVICE_START_PENDING ||
                         state == SERVICE_STOP_PENDING;
    status_.dwCurrentState = state;
    status_.dwControlsAccepted = controls_accepted;
    status_.dwCheckPoint = pending ? status_.dwCheckPoint + 1 : 0;
    status_.dwWaitHint = pending ? 10000 : 0;
    if(!SetServiceStatus(status_handle_, &status_)) {
      LOG(ERROR) << "Failed to set service status. code=" << GetLastError();
    }
  }

  void stop_with_error() {
    result_ = ServiceResult::Failed;
    status_.dwWin32ExitCode = ERROR_SERVICE_SPECIFIC_ERROR;
    status_.dwServiceSpecificExitCode = 1;
    set_state(SERVICE_STOPPED, 0);
  }

  std::string socket_path_;
  SERVICE_STATUS_HANDLE status_handle_ = nullptr;
  SERVICE_STATUS status_ = {};
  ServiceResult result_ = ServiceResult::Failed;
  std::mutex mutex_;
  std::condition_variable stop_requested_cv_;
  bool stop_requested_ = false;
};

// service_main takes no context, so the service it runs is set before the
// dispatcher starts it.
DaemonService* g_service = nullptr;

VOID WINAPI service_main(DWORD /*argc*/, LPWSTR* /*argv*/) {
  g_service->run();
}

} // namespace

ServiceResult run_windows_service(std::string const& socket_path) {
  DaemonService service(socket_path);
  g_service = &service;

  SERVICE_TABLE_ENTRYW service_table[] = {
      {const_cast<wchar_t*>(WindowsServiceName), service_main},
      {nullptr, nullptr}};

  // Blocks until the service stops.
  if(!StartServiceCtrlDispatcherW(service_table)) {
    auto const ec = GetLastError();
    g_service = nullptr;
    if(ec == ERROR_FAILED_SERVICE_CONTROLLER_CONNECT) {
      return ServiceResult::NotAService;
    }
    LOG(ERROR) << "Failed to start service control dispatcher. code=" << ec;
    return ServiceResult::Failed;
  }

  g_service = nullptr;
  return service.result();
}

} // namespace fission_daemon
