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
#ifndef FISSION_UI_APPSETTINGS_HPP
#define FISSION_UI_APPSETTINGS_HPP
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "fission/ui/Formatting.hpp"
#include "fission/ui/Hotkey.hpp"
#include "fission/ui/IndexSettings.hpp"
#include "fission/ui/RecordListColumns.hpp"

namespace fission::ui {

// The user's choices that outlive a session, stored using each platform's
// native settings store (NSUserDefaults on macOS, Registry on Windows,
// $XDG_CONFIG_HOME/Fission/settings.ini on Linux).
struct AppSettings {
  struct WindowBounds {
    int left = 0;
    int top = 0;
    int width = 960;
    int height = 540;
    bool has_position = false;
    bool maximized = false;
  };

  // The volumes to index, by mount point. Unset until the user first chooses,
  // which leaves the session to choose the internal volumes.
  std::optional<std::vector<std::string>> mount_points;
  IndexSettings index;
  RecordListLayout columns;
  ByteSizeScale size_scale = ByteSizeScale::Kibibytes;

  // Platform-specific window placement: macOS stores NSWindow's saved frame
  // string in window_frame; Windows and Linux store window_bounds.
  std::string window_frame;
  std::optional<WindowBounds> window_bounds;

  // Tray / menu bar icon and global toggle hotkey.
  bool show_tray_icon = true;
  bool close_to_tray = true;
  Hotkey toggle_hotkey;

  // Settings that were never saved, or can't be read, have their defaults.
  static AppSettings Load();
  void Save() const;
};

} // namespace fission::ui

#endif // FISSION_UI_APPSETTINGS_HPP
