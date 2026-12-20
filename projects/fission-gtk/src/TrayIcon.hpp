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
#ifndef FISSION_GTK_TRAYICON_HPP
#define FISSION_GTK_TRAYICON_HPP
#pragma once

#include <functional>
#include <memory>
#include <string>

// System tray icon implemented via org.kde.StatusNotifierItem and
// com.canonical.dbusmenu over GDBus (no extra system dependencies).
class TrayIcon {
 public:
  struct Callbacks {
    std::function<void()> on_toggle;
    std::function<void()> on_preferences;
    std::function<void()> on_quit;
  };

  TrayIcon();
  ~TrayIcon();

  TrayIcon(TrayIcon const&) = delete;
  TrayIcon& operator=(TrayIcon const&) = delete;

  void Show(std::string icon_name, Callbacks callbacks);
  void Hide();

  class Impl;

 private:
  std::unique_ptr<Impl> impl_;
};

#endif // FISSION_GTK_TRAYICON_HPP
