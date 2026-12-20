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
#ifndef FISSION_UI_TRAYICON_HPP
#define FISSION_UI_TRAYICON_HPP
#pragma once

#include <functional>
#include <memory>
#include <string_view>

namespace fission::ui {

// System tray / menu bar icon using each platform's native mechanism:
// - macOS: NSStatusItem
// - Windows: Shell_NotifyIconW (NOTIFYICON_VERSION_4) with TaskbarCreated recovery
// - Linux: org.kde.StatusNotifierItem + com.canonical.dbusmenu over GDBus
class TrayIcon {
 public:
  struct Callbacks {
    std::function<bool()> is_visible;
    std::function<void()> on_toggle;
    std::function<void()> on_preferences;
    std::function<void()> on_quit;
  };

  TrayIcon();
  ~TrayIcon();

  TrayIcon(TrayIcon const&) = delete;
  TrayIcon& operator=(TrayIcon const&) = delete;

  // `icon_name` is used on Linux (XDG icon theme name); ignored on macOS and
  // Windows which use their built-in SF Symbol / embedded resource icon.
  void Show(Callbacks callbacks, std::string_view icon_name = "fission");
  void Hide();

  class Impl;

 private:
  std::unique_ptr<Impl> impl_;
};

} // namespace fission::ui

#endif // FISSION_UI_TRAYICON_HPP
