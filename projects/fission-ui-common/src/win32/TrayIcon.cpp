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
#include "fission/ui/TrayIcon.hpp"

#include <windows.h>

#include <shellapi.h>

#include <utility>

namespace fission::ui {

namespace {

constexpr wchar_t const* kTrayHelperClassName = L"FissionTrayIconHelper";
constexpr UINT kWmTrayIcon = WM_APP + 1;
constexpr UINT kTrayIconId = 1;

enum TrayMenuId : UINT {
  kIdToggle = 1,
  kIdPreferences = 2,
  kIdQuit = 3,
};

} // namespace

class TrayIcon::Impl {
 public:
  Impl() : wm_taskbar_created_(RegisterWindowMessageW(L"TaskbarCreated")) {
  }

  ~Impl() {
    Hide();
    if(hwnd_) {
      DestroyWindow(hwnd_);
      hwnd_ = nullptr;
    }
  }

  void Show(Callbacks callbacks, std::string_view /*icon_name*/) {
    callbacks_ = std::move(callbacks);
    if(!EnsureHelperWindow()) {
      return;
    }
    AddNotifyIcon();
  }

  void Hide() {
    if(added_ && hwnd_) {
      NOTIFYICONDATAW nid = {};
      nid.cbSize = sizeof(nid);
      nid.hWnd = hwnd_;
      nid.uID = kTrayIconId;
      Shell_NotifyIconW(NIM_DELETE, &nid);
      added_ = false;
    }
    if(icon_ && icon_owned_) {
      DestroyIcon(icon_);
      icon_ = nullptr;
      icon_owned_ = false;
    }
    callbacks_ = {};
  }

 private:
  bool EnsureHelperWindow() {
    if(hwnd_) {
      return true;
    }
    HINSTANCE inst = GetModuleHandleW(nullptr);
    static bool class_registered = false;
    if(!class_registered) {
      WNDCLASSEXW wc = {};
      wc.cbSize = sizeof(wc);
      wc.lpfnWndProc = &Impl::WndProc;
      wc.hInstance = inst;
      wc.lpszClassName = kTrayHelperClassName;
      RegisterClassExW(&wc);
      class_registered = true;
    }
    // Hidden top-level window (not HWND_MESSAGE) so we receive the broadcast
    // TaskbarCreated message when explorer.exe restarts.
    hwnd_ = CreateWindowExW(
        0,
        kTrayHelperClassName,
        L"",
        WS_OVERLAPPED,
        0,
        0,
        0,
        0,
        nullptr,
        nullptr,
        inst,
        this);
    return hwnd_ != nullptr;
  }

  void AddNotifyIcon() {
    if(added_ || !hwnd_) {
      return;
    }
    if(!icon_) {
      HINSTANCE inst = GetModuleHandleW(nullptr);
      icon_ = static_cast<HICON>(LoadImageW(
          inst,
          L"aaaaaaaa",
          IMAGE_ICON,
          GetSystemMetrics(SM_CXSMICON),
          GetSystemMetrics(SM_CYSMICON),
          LR_DEFAULTCOLOR));
      if(!icon_) {
        icon_ = LoadIconW(nullptr, MAKEINTRESOURCEW(32512));
        icon_owned_ = false;
      }
      else {
        icon_owned_ = true;
      }
    }
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.uCallbackMessage = kWmTrayIcon;
    nid.hIcon = icon_;
    wcscpy_s(nid.szTip, L"Fission");
    if(Shell_NotifyIconW(NIM_ADD, &nid)) {
      nid.uVersion = NOTIFYICON_VERSION_4;
      Shell_NotifyIconW(NIM_SETVERSION, &nid);
      added_ = true;
    }
  }

  void OnTrayEvent(LPARAM lparam) {
    UINT const evt = LOWORD(lparam);
    if(evt == WM_LBUTTONUP || evt == NIN_SELECT) {
      if(callbacks_.on_toggle) {
        callbacks_.on_toggle();
      }
    }
    else if(evt == WM_RBUTTONUP || evt == WM_CONTEXTMENU) {
      ShowMenu();
    }
  }

  void ShowMenu() {
    HMENU menu = CreatePopupMenu();
    if(!menu) {
      return;
    }
    bool const visible = callbacks_.is_visible && callbacks_.is_visible();
    AppendMenuW(
        menu,
        MF_STRING,
        kIdToggle,
        visible ? L"Hide Fission" : L"Show Fission");
    SetMenuDefaultItem(menu, kIdToggle, FALSE);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kIdPreferences, L"Options...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kIdQuit, L"Exit");

    POINT pt = {};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd_);
    UINT const cmd = TrackPopupMenu(
        menu,
        TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
        pt.x,
        pt.y,
        0,
        hwnd_,
        nullptr);
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    DestroyMenu(menu);

    if(cmd == kIdToggle && callbacks_.on_toggle) {
      callbacks_.on_toggle();
    }
    else if(cmd == kIdPreferences && callbacks_.on_preferences) {
      callbacks_.on_preferences();
    }
    else if(cmd == kIdQuit && callbacks_.on_quit) {
      callbacks_.on_quit();
    }
  }

  static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    Impl* self = nullptr;
    if(msg == WM_NCCREATE) {
      auto const* cs = reinterpret_cast<CREATESTRUCTW const*>(lparam);
      self = static_cast<Impl*>(cs->lpCreateParams);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    else {
      self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if(self) {
      if(msg == kWmTrayIcon) {
        self->OnTrayEvent(lparam);
        return 0;
      }
      if(self->wm_taskbar_created_ != 0 && msg == self->wm_taskbar_created_) {
        bool const was_added = self->added_;
        self->added_ = false;
        if(was_added) {
          self->AddNotifyIcon();
        }
        return 0;
      }
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
  }

  UINT wm_taskbar_created_ = 0;
  HWND hwnd_ = nullptr;
  HICON icon_ = nullptr;
  bool icon_owned_ = false;
  bool added_ = false;
  Callbacks callbacks_;
};

TrayIcon::TrayIcon()
    : impl_(std::make_unique<Impl>()) {
}

TrayIcon::~TrayIcon() = default;

void TrayIcon::Show(Callbacks callbacks, std::string_view icon_name) {
  impl_->Show(std::move(callbacks), icon_name);
}

void TrayIcon::Hide() {
  impl_->Hide();
}

} // namespace fission::ui
