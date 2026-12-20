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
#ifndef FISSION_GTK_OPTIONSDIALOG_HPP
#define FISSION_GTK_OPTIONSDIALOG_HPP
#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "fission/ui/Formatting.hpp"
#include "fission/ui/Hotkey.hpp"
#include "fission/ui/IndexSettings.hpp"
#include "fission/ui/VolumeInformation.hpp"

// Native GTK 4 Preferences dialog: Volumes checklist, Indexes attributes &
// fast sorts, and View settings.
class OptionsDialog {
 public:
  OptionsDialog();
  ~OptionsDialog();

  OptionsDialog(OptionsDialog const&) = delete;
  OptionsDialog& operator=(OptionsDialog const&) = delete;

  void SetVolumeInfo(
      std::span<VolumeInformation const> system_volumes,
      std::span<VolumeInformation const> selected_volumes);
  std::vector<VolumeInformation> GetCheckedVolumes() const;

  void SetIndexSettings(
      fission::ui::IndexSettings const& settings,
      std::uint64_t files,
      std::uint64_t directories);
  fission::ui::IndexSettings GetIndexSettings() const;

  bool RescanRequested() const;
  bool ResetColumnsRequested() const;

  void SetSizeScale(fission::ui::ByteSizeScale scale);
  fission::ui::ByteSizeScale GetSizeScale() const;

  void SetShowTrayIcon(bool show);
  bool GetShowTrayIcon() const;

  void SetCloseToTray(bool close_to_tray);
  bool GetCloseToTray() const;

  void SetToggleHotkey(fission::ui::Hotkey const& hotkey);
  fission::ui::Hotkey GetToggleHotkey() const;

  bool ShowModal(void* parent_window);

  class Impl;

 private:
  std::unique_ptr<Impl> impl_;
};

#endif // FISSION_GTK_OPTIONSDIALOG_HPP
