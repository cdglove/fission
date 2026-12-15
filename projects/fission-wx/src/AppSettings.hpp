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
#ifndef FISSION_APPSETTINGS_HPP
#define FISSION_APPSETTINGS_HPP
#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "ByteSize.hpp"

#include "fission/ui/IndexSettings.hpp"
#include "fission/ui/RecordListColumns.hpp"

// The user's choices that outlive a session, kept where the platform keeps
// application settings: the registry on Windows, ~/Library/Preferences on
// macOS and $XDG_CONFIG_HOME (~/.config) elsewhere. The database file only
// describes the database it holds.
struct AppSettings {
  // The volumes to index, by mount point. Unset until the user first chooses,
  // which leaves the session to choose the internal volumes.
  std::optional<std::vector<std::string>> mount_points;
  fission::ui::IndexSettings index;
  // The record list's columns.
  fission::ui::RecordListLayout columns;
  // How the record list's Size column shows sizes.
  ByteSizeScale size_scale = ByteSizeScale::Kibibytes;
  // The main window's position, size and state, as
  // wxTopLevelWindow::SaveGeometry gives them. Which values there are depends
  // on the platform. Empty until the window is first closed.
  std::map<std::string, int> window_geometry;

  // Settings that were never saved, or can't be read, have their defaults.
  static AppSettings Load();
  void Save() const;
};

#endif // FISSION_APPSETTINGS_HPP
