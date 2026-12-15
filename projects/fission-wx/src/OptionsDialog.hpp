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
#ifndef FISSION_OPTIONSDIALOG_HPP
#define FISSION_OPTIONSDIALOG_HPP
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include <wx/dialog.h>

#include "ByteSize.hpp"
#include "fission/ui/IndexSettings.hpp"

class wxCheckBox;
class wxChoice;
class wxCommandEvent;
class wxListView;
class wxStaticText;
class wxWindow;
class VolumeInformation;

// The application's options, called what the platform calls them: Settings
// on macOS, Preferences on GTK and Options elsewhere. The volumes to index,
// what to store about each record and which attributes to keep sorted, how
// to show sizes, and resetting the record list's columns.
// MainFrame fills it in from the session before showing it, and reads it
// back if the user presses OK.
class OptionsDialog : public wxDialog {
 public:
  explicit OptionsDialog(wxWindow* parent);

  // What the platform calls an application's options, for the dialog's
  // title.
  static wxString Title();
  ~OptionsDialog() override;

  OptionsDialog(OptionsDialog const&) = delete;
  OptionsDialog& operator=(OptionsDialog const&) = delete;

  // Lists the system's volumes and cloud storage folders, internal volumes
  // first, ticking those selected. The dialog keeps the span of system
  // volumes, which has to outlive it.
  void SetVolumeInfo(
      std::span<VolumeInformation const> system_volumes,
      std::span<VolumeInformation const> selected_volumes);
  // The system volumes that are ticked, in the order they were given.
  std::vector<VolumeInformation> GetCheckedVolumes() const;

  // The record counts are for estimating the memory the settings take.
  void SetIndexSettings(
      fission::ui::IndexSettings const& settings,
      std::uint64_t files,
      std::uint64_t directories);
  fission::ui::IndexSettings GetIndexSettings() const;

  // Whether the user asked for the record list's columns to go back to
  // their defaults.
  bool ResetColumnsRequested() const {
    return reset_columns_;
  }

  // How the record list's Size column shows sizes.
  void SetSizeScale(ByteSizeScale scale);
  ByteSizeScale GetSizeScale() const;

 private:
  enum class VolumeIcon {
    InternalDrive = 0,
    RemovableDrive,
    ReadOnlyRemovableMedia,
    Folder,
  };

  wxWindow* CreateVolumesPage(wxWindow* parent);
  wxWindow* CreateIndexesPage(wxWindow* parent);
  wxWindow* CreateViewPage(wxWindow* parent);

  void PopulateVolumesCtrl();

  void OnIndexOptionChanged(wxCommandEvent& event);
  void ShowIndexSettings(fission::ui::IndexSettings const& settings);
  void UpdateMemoryEstimate();

  wxListView* list_ctrl_ = nullptr;
  std::span<VolumeInformation const> known_volumes_;

  wxCheckBox* file_size_ = nullptr;
  wxCheckBox* directory_size_ = nullptr;
  wxCheckBox* modified_date_ = nullptr;
  wxCheckBox* created_date_ = nullptr;
  wxCheckBox* accessed_date_ = nullptr;
  // In the order of fission::ui::kFastSortAttributes.
  std::array<wxCheckBox*, fission::ui::kFastSortAttributes.size()> fast_sorts_{};
  wxStaticText* memory_estimate_ = nullptr;
  std::uint64_t files_ = 0;
  std::uint64_t directories_ = 0;
  bool reset_columns_ = false;
  // Its items are in the order of ByteSizeScale's enumerators.
  wxChoice* size_scale_ = nullptr;
};

#endif // FISSION_OPTIONSDIALOG_HPP
