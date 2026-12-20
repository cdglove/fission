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

#include <Carbon/Carbon.h>

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

#include "absl/log/log.h"

namespace fission::ui {

namespace {

constexpr OSType kHotkeySignature = 'FSSN';
constexpr UInt32 kHotkeyId = 1;

struct KeyMapping {
  char const* name;
  UInt32 keycode;
};

constexpr std::array kKeyMappings = {
    KeyMapping{.name = "A", .keycode = kVK_ANSI_A},
    KeyMapping{.name = "B", .keycode = kVK_ANSI_B},
    KeyMapping{.name = "C", .keycode = kVK_ANSI_C},
    KeyMapping{.name = "D", .keycode = kVK_ANSI_D},
    KeyMapping{.name = "E", .keycode = kVK_ANSI_E},
    KeyMapping{.name = "F", .keycode = kVK_ANSI_F},
    KeyMapping{.name = "G", .keycode = kVK_ANSI_G},
    KeyMapping{.name = "H", .keycode = kVK_ANSI_H},
    KeyMapping{.name = "I", .keycode = kVK_ANSI_I},
    KeyMapping{.name = "J", .keycode = kVK_ANSI_J},
    KeyMapping{.name = "K", .keycode = kVK_ANSI_K},
    KeyMapping{.name = "L", .keycode = kVK_ANSI_L},
    KeyMapping{.name = "M", .keycode = kVK_ANSI_M},
    KeyMapping{.name = "N", .keycode = kVK_ANSI_N},
    KeyMapping{.name = "O", .keycode = kVK_ANSI_O},
    KeyMapping{.name = "P", .keycode = kVK_ANSI_P},
    KeyMapping{.name = "Q", .keycode = kVK_ANSI_Q},
    KeyMapping{.name = "R", .keycode = kVK_ANSI_R},
    KeyMapping{.name = "S", .keycode = kVK_ANSI_S},
    KeyMapping{.name = "T", .keycode = kVK_ANSI_T},
    KeyMapping{.name = "U", .keycode = kVK_ANSI_U},
    KeyMapping{.name = "V", .keycode = kVK_ANSI_V},
    KeyMapping{.name = "W", .keycode = kVK_ANSI_W},
    KeyMapping{.name = "X", .keycode = kVK_ANSI_X},
    KeyMapping{.name = "Y", .keycode = kVK_ANSI_Y},
    KeyMapping{.name = "Z", .keycode = kVK_ANSI_Z},
    KeyMapping{.name = "0", .keycode = kVK_ANSI_0},
    KeyMapping{.name = "1", .keycode = kVK_ANSI_1},
    KeyMapping{.name = "2", .keycode = kVK_ANSI_2},
    KeyMapping{.name = "3", .keycode = kVK_ANSI_3},
    KeyMapping{.name = "4", .keycode = kVK_ANSI_4},
    KeyMapping{.name = "5", .keycode = kVK_ANSI_5},
    KeyMapping{.name = "6", .keycode = kVK_ANSI_6},
    KeyMapping{.name = "7", .keycode = kVK_ANSI_7},
    KeyMapping{.name = "8", .keycode = kVK_ANSI_8},
    KeyMapping{.name = "9", .keycode = kVK_ANSI_9},
    KeyMapping{.name = "F1", .keycode = kVK_F1},
    KeyMapping{.name = "F2", .keycode = kVK_F2},
    KeyMapping{.name = "F3", .keycode = kVK_F3},
    KeyMapping{.name = "F4", .keycode = kVK_F4},
    KeyMapping{.name = "F5", .keycode = kVK_F5},
    KeyMapping{.name = "F6", .keycode = kVK_F6},
    KeyMapping{.name = "F7", .keycode = kVK_F7},
    KeyMapping{.name = "F8", .keycode = kVK_F8},
    KeyMapping{.name = "F9", .keycode = kVK_F9},
    KeyMapping{.name = "F10", .keycode = kVK_F10},
    KeyMapping{.name = "F11", .keycode = kVK_F11},
    KeyMapping{.name = "F12", .keycode = kVK_F12},
    KeyMapping{.name = "Space", .keycode = kVK_Space},
    KeyMapping{.name = "Tab", .keycode = kVK_Tab},
    KeyMapping{.name = "Enter", .keycode = kVK_Return},
    KeyMapping{.name = "Backspace", .keycode = kVK_Delete},
    KeyMapping{.name = "Delete", .keycode = kVK_ForwardDelete},
    KeyMapping{.name = "Home", .keycode = kVK_Home},
    KeyMapping{.name = "End", .keycode = kVK_End},
    KeyMapping{.name = "PageUp", .keycode = kVK_PageUp},
    KeyMapping{.name = "PageDown", .keycode = kVK_PageDown},
    KeyMapping{.name = "Up", .keycode = kVK_UpArrow},
    KeyMapping{.name = "Down", .keycode = kVK_DownArrow},
    KeyMapping{.name = "Left", .keycode = kVK_LeftArrow},
    KeyMapping{.name = "Right", .keycode = kVK_RightArrow},
    KeyMapping{.name = "-", .keycode = kVK_ANSI_Minus},
    KeyMapping{.name = "=", .keycode = kVK_ANSI_Equal},
    KeyMapping{.name = "[", .keycode = kVK_ANSI_LeftBracket},
    KeyMapping{.name = "]", .keycode = kVK_ANSI_RightBracket},
    KeyMapping{.name = "\\", .keycode = kVK_ANSI_Backslash},
    KeyMapping{.name = ";", .keycode = kVK_ANSI_Semicolon},
    KeyMapping{.name = "'", .keycode = kVK_ANSI_Quote},
    KeyMapping{.name = ",", .keycode = kVK_ANSI_Comma},
    KeyMapping{.name = ".", .keycode = kVK_ANSI_Period},
    KeyMapping{.name = "/", .keycode = kVK_ANSI_Slash},
    KeyMapping{.name = "`", .keycode = kVK_ANSI_Grave},
};

std::optional<UInt32> CarbonKeyCodeForName(std::string_view name) {
  for (auto const& entry : kKeyMappings) {
    if (name == entry.name) {
      return entry.keycode;
    }
  }
  return std::nullopt;
}

} // namespace

class GlobalHotkey::Impl {
 public:
  Impl() = default;

  ~Impl() {
    Unregister();
    if (handler_ref_) {
      RemoveEventHandler(handler_ref_);
      handler_ref_ = nullptr;
    }
  }

  bool Register(Hotkey const& hotkey, std::function<void()> callback) {
    Unregister();
    if (!hotkey.valid()) {
      return true;
    }

    auto const keycode = CarbonKeyCodeForName(hotkey.key);
    if (!keycode) {
      LOG(WARNING) << "Unsupported macOS hotkey key: " << hotkey.key;
      return false;
    }

    if (!handler_ref_) {
      EventTypeSpec const spec = {
          .eventClass = kEventClassKeyboard,
          .eventKind = kEventHotKeyPressed,
      };
      OSStatus const status = InstallEventHandler(
          GetApplicationEventTarget(),
          &Impl::OnHotKeyEvent,
          1,
          &spec,
          this,
          &handler_ref_);
      if (status != noErr) {
        LOG(WARNING) << "InstallEventHandler failed: " << status;
        return false;
      }
    }

    UInt32 modifiers = 0;
    if (hotkey.ctrl) {
      modifiers |= controlKey;
    }
    if (hotkey.alt) {
      modifiers |= optionKey;
    }
    if (hotkey.shift) {
      modifiers |= shiftKey;
    }
    if (hotkey.super) {
      modifiers |= cmdKey;
    }

    callback_ = std::move(callback);
    EventHotKeyID const id = {
        .signature = kHotkeySignature,
        .id = kHotkeyId,
    };
    OSStatus const status = RegisterEventHotKey(
        *keycode,
        modifiers,
        id,
        GetApplicationEventTarget(),
        0,
        &hotkey_ref_);
    if (status != noErr) {
      LOG(WARNING) << "RegisterEventHotKey(" << hotkey.ToString()
                   << ") failed: " << status;
      callback_ = nullptr;
      hotkey_ref_ = nullptr;
      return false;
    }
    return true;
  }

  void Unregister() {
    if (hotkey_ref_) {
      UnregisterEventHotKey(hotkey_ref_);
      hotkey_ref_ = nullptr;
    }
    callback_ = nullptr;
  }

 private:
  static OSStatus OnHotKeyEvent(
      EventHandlerCallRef /*next_handler*/,
      EventRef event,
      void* user_data) {
    auto* self = static_cast<Impl*>(user_data);
    EventHotKeyID id = {};
    if (GetEventParameter(
            event,
            kEventParamDirectObject,
            typeEventHotKeyID,
            nullptr,
            sizeof(id),
            nullptr,
            &id) != noErr) {
      return eventNotHandledErr;
    }
    if (id.signature == kHotkeySignature && id.id == kHotkeyId &&
        self->callback_) {
      self->callback_();
      return noErr;
    }
    return eventNotHandledErr;
  }

  EventHandlerRef handler_ref_ = nullptr;
  EventHotKeyRef hotkey_ref_ = nullptr;
  std::function<void()> callback_;
};

GlobalHotkey::GlobalHotkey() : impl_(std::make_unique<Impl>()) {
}

GlobalHotkey::~GlobalHotkey() = default;

bool GlobalHotkey::Register(
    Hotkey const& hotkey,
    std::function<void()> callback) {
  return impl_->Register(hotkey, std::move(callback));
}

void GlobalHotkey::Unregister() {
  impl_->Unregister();
}

} // namespace fission::ui
