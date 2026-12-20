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
#include "fission/ui/GlobalHotkey.hpp"

#include <windows.h>

#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "absl/log/log.h"

namespace fission::ui {

namespace {

constexpr wchar_t const* kHelperClassName = L"FissionGlobalHotkeyHelper";
constexpr int kHotkeyId = 1;

std::optional<UINT> VkFromCanonicalKey(std::string_view key) {
  if(key.size() == 1) {
    char const c = key[0];
    if((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
      return static_cast<UINT>(c);
    }
    switch(c) {
      case '-': return VK_OEM_MINUS;
      case '=': return VK_OEM_PLUS;
      case '[': return VK_OEM_4;
      case ']': return VK_OEM_6;
      case '\\': return VK_OEM_5;
      case ';': return VK_OEM_1;
      case '\'': return VK_OEM_7;
      case ',': return VK_OEM_COMMA;
      case '.': return VK_OEM_PERIOD;
      case '/': return VK_OEM_2;
      case '`': return VK_OEM_3;
      default: return std::nullopt;
    }
  }
  if(key.size() >= 2 && key[0] == 'F') {
    int const num = std::atoi(std::string(key.substr(1)).c_str());
    if(num >= 1 && num <= 12) {
      return static_cast<UINT>(VK_F1 + (num - 1));
    }
  }
  if(key == "Space") return VK_SPACE;
  if(key == "Tab") return VK_TAB;
  if(key == "Enter") return VK_RETURN;
  if(key == "Backspace") return VK_BACK;
  if(key == "Delete") return VK_DELETE;
  if(key == "Insert") return VK_INSERT;
  if(key == "Home") return VK_HOME;
  if(key == "End") return VK_END;
  if(key == "PageUp") return VK_PRIOR;
  if(key == "PageDown") return VK_NEXT;
  if(key == "Up") return VK_UP;
  if(key == "Down") return VK_DOWN;
  if(key == "Left") return VK_LEFT;
  if(key == "Right") return VK_RIGHT;
  return std::nullopt;
}

} // namespace

class GlobalHotkey::Impl {
 public:
  Impl() = default;

  ~Impl() {
    Unregister();
    if(hwnd_) {
      DestroyWindow(hwnd_);
      hwnd_ = nullptr;
    }
  }

  bool Register(Hotkey const& hotkey, std::function<void()> callback) {
    Unregister();
    if(!hotkey.valid()) {
      return true;
    }

    auto const vk = VkFromCanonicalKey(hotkey.key);
    if(!vk) {
      LOG(WARNING) << "Unsupported Win32 hotkey key: " << hotkey.key;
      return false;
    }

    if(!EnsureHelperWindow()) {
      return false;
    }

    UINT mods = MOD_NOREPEAT;
    if(hotkey.ctrl) mods |= MOD_CONTROL;
    if(hotkey.alt) mods |= MOD_ALT;
    if(hotkey.shift) mods |= MOD_SHIFT;
    if(hotkey.super) mods |= MOD_WIN;

    if(!RegisterHotKey(hwnd_, kHotkeyId, mods, *vk)) {
      LOG(WARNING) << "RegisterHotKey(" << hotkey.ToString()
                   << ") failed: " << GetLastError();
      return false;
    }
    registered_ = true;
    callback_ = std::move(callback);
    return true;
  }

  void Unregister() {
    if(registered_ && hwnd_) {
      UnregisterHotKey(hwnd_, kHotkeyId);
      registered_ = false;
    }
    callback_ = nullptr;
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
      wc.lpszClassName = kHelperClassName;
      RegisterClassExW(&wc);
      class_registered = true;
    }
    hwnd_ = CreateWindowExW(
        0,
        kHelperClassName,
        L"",
        0,
        0,
        0,
        0,
        0,
        HWND_MESSAGE,
        nullptr,
        inst,
        this);
    return hwnd_ != nullptr;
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
    if(self && msg == WM_HOTKEY && wparam == kHotkeyId && self->callback_) {
      self->callback_();
      return 0;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
  }

  HWND hwnd_ = nullptr;
  bool registered_ = false;
  std::function<void()> callback_;
};

GlobalHotkey::GlobalHotkey()
    : impl_(std::make_unique<Impl>()) {
}

GlobalHotkey::~GlobalHotkey() = default;

bool GlobalHotkey::Register(Hotkey const& hotkey, std::function<void()> callback) {
  return impl_->Register(hotkey, std::move(callback));
}

void GlobalHotkey::Unregister() {
  impl_->Unregister();
}

} // namespace fission::ui
