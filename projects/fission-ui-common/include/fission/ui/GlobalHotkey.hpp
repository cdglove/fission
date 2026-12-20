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
#ifndef FISSION_UI_GLOBALHOTKEY_HPP
#define FISSION_UI_GLOBALHOTKEY_HPP
#pragma once

#include <functional>
#include <memory>

#include "fission/ui/Hotkey.hpp"

namespace fission::ui {

// Registers a single system-wide hotkey using each platform's native API:
// - macOS: Carbon RegisterEventHotKey (no Accessibility permissions needed)
// - Windows: RegisterHotKey on a message-only helper window
// - Linux: XDG GlobalShortcuts portal on Wayland, X11 XGrabKey on X11
class GlobalHotkey {
 public:
  GlobalHotkey();
  ~GlobalHotkey();

  GlobalHotkey(GlobalHotkey const&) = delete;
  GlobalHotkey& operator=(GlobalHotkey const&) = delete;

  // Registers `hotkey` and invokes `callback` on the UI thread when pressed.
  // Passing an empty/invalid hotkey unregisters any existing hotkey and returns
  // true. Returns false if the OS rejected the registration.
  bool Register(Hotkey const& hotkey, std::function<void()> callback);

  void Unregister();

  class Impl;

 private:
  std::unique_ptr<Impl> impl_;
};

} // namespace fission::ui

#endif // FISSION_UI_GLOBALHOTKEY_HPP
