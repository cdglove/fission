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
#include "Application.hpp"

#include <windows.h>

#include <commctrl.h>
#include <ole2.h>
#include <shellapi.h>

#include <memory>
#include <string>
#include <string_view>

#include <boost/nowide/filesystem.hpp>

#include "MainWindow.hpp"
#include "Win32Util.hpp"
#include "absl/log/log.h"
#include "fission/ui/MemoryCategory.hpp"
#include "fission/ui/SessionLog.hpp"

class Application::Impl {
 public:
  int Run(int show_cmd) {
    fission::ui::MemoryCategoryScope const scope(fission::ui::MemoryCategory::Ui);

    HRESULT const ole_hr = OleInitialize(nullptr);

    HANDLE instance_mutex = CreateMutexW(
        nullptr,
        FALSE,
        fission::win32::kSingleInstanceMutexName);
    if(instance_mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
      if(HWND existing = FindWindowW(
             fission::win32::kMainWindowClassName,
             nullptr)) {
        DWORD pid = 0;
        GetWindowThreadProcessId(existing, &pid);
        if(pid != 0) {
          AllowSetForegroundWindow(pid);
        }
        UINT const wm_activate =
            RegisterWindowMessageW(fission::win32::kActivateMessageName);
        PostMessageW(existing, wm_activate, 0, 0);
      }
      CloseHandle(instance_mutex);
      if(SUCCEEDED(ole_hr)) {
        OleUninitialize();
      }
      return 0;
    }

    INITCOMMONCONTROLSEX icc = {};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES | ICC_TAB_CLASSES |
                ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES;
    InitCommonControlsEx(&icc);

    ParseCommandLine();
    boost::nowide::nowide_filesystem();
    fission::ui::SessionLog session_log(verbose_);

    {
      MainWindow main_window;
      main_window.Show(show_cmd);

      if(!session_log.error().empty()) {
        LOG(WARNING) << session_log.error();
      }

      HWND hwnd = static_cast<HWND>(main_window.NativeHandle());
      HACCEL accel = static_cast<HACCEL>(main_window.AcceleratorTable());

      MSG msg = {};
      while(GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if(!accel || !TranslateAcceleratorW(hwnd, accel, &msg)) {
          TranslateMessage(&msg);
          DispatchMessageW(&msg);
        }
      }
    }

    if(instance_mutex) {
      CloseHandle(instance_mutex);
    }
    if(SUCCEEDED(ole_hr)) {
      OleUninitialize();
    }
    return 0;
  }

 private:
  void ParseCommandLine() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if(!argv) {
      return;
    }
    for(int i = 1; i < argc; ++i) {
      std::wstring_view const arg(argv[i]);
      if(arg == L"--verbose" || arg == L"-v") {
        verbose_ = true;
      }
    }
    LocalFree(argv);
  }

  bool verbose_ = false;
};

Application::Application()
    : impl_(std::make_unique<Impl>()) {
}

Application::~Application() = default;

int Application::Run(int show_cmd) {
  return impl_->Run(show_cmd);
}
