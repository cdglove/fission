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
#include "OptionsDialog.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <numeric>
#include <vector>

#include <wx/artprov.h>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/intl.h>
#include <wx/listctrl.h>
#include <wx/notebook.h>
#include <wx/numformatter.h>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/stattext.h>

#include "ByteSize.hpp"
#include "fission/ui/Utility.hpp"
#include "fission/ui/VolumeInformation.hpp"

namespace {
// Helper function to get a wxBitmapBundle for a given wxArtID
wxBitmapBundle GetVolumeBitmapBundle(const wxArtID& artID) {
  return wxArtProvider::GetBitmapBundle(artID, wxART_OTHER);
}

wxString StoreDateTip(wxString const& date) {
  return wxString::Format(
      _("Store the %s date of every file and folder.\n"
        "Uses 8 bytes per file or folder."),
      date);
}

wxString FastSortDateTip(wxString const& date) {
  return wxString::Format(
      _("Keep every file and folder in order of %s date, so that sorting by "
        "it is immediate.\n"
        "Uses 4 bytes per file or folder, and needs the %s date stored: 12 "
        "bytes per file or folder in all."),
      date,
      date);
}

wxString FormatCount(std::uint64_t n) {
  return wxNumberFormatter::ToString(
      static_cast<wxLongLong_t>(n),
      wxNumberFormatter::Style_WithThousandsSep);
}
} // namespace

OptionsDialog::OptionsDialog(wxWindow* parent)
    : wxDialog(
          parent,
          wxID_ANY,
          Title(),
          wxDefaultPosition,
          wxDefaultSize,
          wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER) {
  auto* notebook = new wxNotebook(this, wxID_ANY);
  notebook->AddPage(CreateVolumesPage(notebook), _("Volumes"), true);
  notebook->AddPage(CreateIndexesPage(notebook), _("Indexes"));
  notebook->AddPage(CreateViewPage(notebook), _("View"));

  auto* ok_button = new wxButton(this, wxID_OK, _("OK"));
  auto* cancel_button = new wxButton(this, wxID_CLOSE, _("Cancel"));

  auto* button_sizer = new wxBoxSizer(wxHORIZONTAL);
  button_sizer->AddStretchSpacer();
  button_sizer->Add(ok_button, 0, wxALL, 5);
  button_sizer->Add(cancel_button, 0, wxALL, 5);

  auto* main_sizer = new wxBoxSizer(wxVERTICAL);
  main_sizer->Add(notebook, wxSizerFlags(1).Expand().Border(wxALL));
  main_sizer->Add(button_sizer, wxSizerFlags(0).Expand().Border(wxALL));

  SetSizerAndFit(main_sizer);
  SetEscapeId(wxID_CLOSE);
}

wxWindow* OptionsDialog::CreateVolumesPage(wxWindow* parent) {
  auto* page = new wxPanel(parent);
  wxVector<wxBitmapBundle> icons{
      GetVolumeBitmapBundle(wxART_HARDDISK),  // InternalDrive
      GetVolumeBitmapBundle(wxART_REMOVABLE), // RemovableDrive
      GetVolumeBitmapBundle(wxART_CDROM),     // ReadOnlyRemovableMedia
      GetVolumeBitmapBundle(wxART_FOLDER)};   // Folder

  list_ctrl_ = new wxListView(page, wxID_ANY);

  list_ctrl_->SetSmallImages(icons);
  list_ctrl_->EnableCheckBoxes();

  auto* note = new wxStaticText(
      page,
      wxID_ANY,
      _("Internal volumes are indexed unless you untick them. External "
        "volumes, network shares and cloud storage are only indexed if you "
        "tick them. Network shares only show changes made on this computer "
        "until they're scanned again."));
  note->Wrap(FromDIP(560));

  auto* sizer = new wxBoxSizer(wxVERTICAL);
  sizer->Add(list_ctrl_, wxSizerFlags(1).Expand().Border(wxALL));
  sizer->Add(note, wxSizerFlags(0).Expand().Border(wxLEFT | wxRIGHT | wxBOTTOM));
  page->SetSizer(sizer);
  return page;
}

wxWindow* OptionsDialog::CreateIndexesPage(wxWindow* parent) {
  auto* page = new wxPanel(parent);

  // One row per attribute: whether it's stored, and whether it has a fast
  // sort. Each tip is on the row's label as well as its boxes.
  auto* grid = new wxFlexGridSizer(3, FromDIP(wxSize(16, 6)));
  grid->Add(new wxStaticText(page, wxID_ANY, wxEmptyString));
  grid->Add(new wxStaticText(page, wxID_ANY, _("Store")), wxSizerFlags().Center());
  grid->Add(
      new wxStaticText(page, wxID_ANY, _("Fast sort")),
      wxSizerFlags().Center());

  auto const add_box = [&](wxString const& tip) {
    auto* box = new wxCheckBox(page, wxID_ANY, wxEmptyString);
    box->SetToolTip(tip);
    box->Bind(wxEVT_CHECKBOX, &OptionsDialog::OnIndexOptionChanged, this);
    grid->Add(box, wxSizerFlags().Center());
    return box;
  };
  auto const add_label = [&](wxString const& label, wxString const& tip) {
    auto* text = new wxStaticText(page, wxID_ANY, label);
    text->SetToolTip(tip);
    grid->Add(text, wxSizerFlags().CenterVertical());
  };
  auto const add_fast_sort = [&](fsdb::RecordAttribute attribute,
                                 wxString const& tip) {
    auto const it = std::ranges::find(fission::ui::kFastSortAttributes, attribute);
    auto const index = static_cast<std::size_t>(
        it - fission::ui::kFastSortAttributes.begin());
    fast_sorts_[index] = add_box(tip);
  };

  wxString const name_tip = _(
      "Names are always stored.\n"
      "A fast sort keeps every file and folder in name order, so that sorting "
      "by name is immediate. It uses 4 bytes per file or folder.");
  add_label(_("Name"), name_tip);
  auto* name_store = new wxCheckBox(page, wxID_ANY, wxEmptyString);
  name_store->SetValue(true);
  name_store->Disable();
  grid->Add(name_store, wxSizerFlags().Center());
  add_fast_sort(fsdb::RecordAttribute::Name, name_tip);

  wxString const file_size_tip = _(
      "Store the size of every file.\n"
      "Uses 8 bytes per file.");
  wxString const size_sort_tip = _(
      "Keep every file and folder in size order, so that sorting by size is "
      "immediate.\n"
      "Uses 4 bytes per file or folder, and needs file sizes stored: 12 bytes "
      "per file in all. Without folder sizes, folders sort before files.");
  add_label(_("File size"), file_size_tip);
  file_size_ = add_box(file_size_tip);
  add_fast_sort(fsdb::RecordAttribute::Size, size_sort_tip);

  wxString const directory_size_tip = _(
      "Store the total size of the files below every folder.\n"
      "Uses 8 bytes per folder, and needs file sizes stored. Folder sizes are "
      "calculated from the file sizes, which takes extra time after scanning "
      "and when files change.");
  add_label(_("Folder size"), directory_size_tip);
  directory_size_ = add_box(directory_size_tip);
  grid->AddSpacer(0);

  add_label(_("Date modified"), StoreDateTip(_("modified")));
  modified_date_ = add_box(StoreDateTip(_("modified")));
  add_fast_sort(fsdb::RecordAttribute::ModifiedDate, FastSortDateTip(_("modified")));

  add_label(_("Date created"), StoreDateTip(_("created")));
  created_date_ = add_box(StoreDateTip(_("created")));
  add_fast_sort(fsdb::RecordAttribute::CreatedDate, FastSortDateTip(_("created")));

  add_label(_("Date accessed"), StoreDateTip(_("accessed")));
  accessed_date_ = add_box(StoreDateTip(_("accessed")));
  add_fast_sort(fsdb::RecordAttribute::AccessedDate, FastSortDateTip(_("accessed")));

  memory_estimate_ = new wxStaticText(page, wxID_ANY, wxEmptyString);
  auto* notes = new wxStaticText(
      page,
      wxID_ANY,
      _("Without a fast sort, results are sorted when you sort by the "
        "column, which takes longer the more results there are.\n"
        "Storing something new rescans the selected volumes. Removing "
        "things and changing fast sorts doesn't."));

  auto* sizer = new wxBoxSizer(wxVERTICAL);
  sizer->Add(grid, wxSizerFlags().Border(wxALL, FromDIP(12)));
  sizer->Add(
      memory_estimate_,
      wxSizerFlags().Expand().Border(wxLEFT | wxRIGHT, FromDIP(12)));
  sizer->Add(notes, wxSizerFlags().Expand().Border(wxALL, FromDIP(12)));
  page->SetSizer(sizer);

  ShowIndexSettings(fission::ui::IndexSettings());
  return page;
}

wxWindow* OptionsDialog::CreateViewPage(wxWindow* parent) {
  auto* page = new wxPanel(parent);
  auto* text = new wxStaticText(
      page,
      wxID_ANY,
      _("Right-click a column heading in the results to show, hide or "
        "arrange the columns."));
  auto* reset = new wxButton(page, wxID_ANY, _("Reset Columns"));
  reset->SetToolTip(
      _("Show every column again, in the default order and widths, when you "
        "press OK."));
  reset->Bind(wxEVT_BUTTON, [this, reset](wxCommandEvent&) {
    reset_columns_ = true;
    reset->SetLabel(_("Columns Will Be Reset"));
    reset->Disable();
  });

  auto* size_label = new wxStaticText(page, wxID_ANY, _("Show sizes:"));
  wxString const size_choices[] = {
      _("In KiB, so that they line up"),
      _("In KiB, MiB or GiB, whichever fits"),
  };
  size_scale_ = new wxChoice(
      page,
      wxID_ANY,
      wxDefaultPosition,
      wxDefaultSize,
      static_cast<int>(std::size(size_choices)),
      size_choices);
  size_scale_->SetSelection(static_cast<int>(ByteSizeScale::Kibibytes));
  auto* size_row = new wxBoxSizer(wxHORIZONTAL);
  size_row->Add(size_label, wxSizerFlags().CenterVertical());
  size_row->Add(size_scale_, wxSizerFlags().CenterVertical().Border(wxLEFT));

  auto* sizer = new wxBoxSizer(wxVERTICAL);
  sizer->Add(text, wxSizerFlags().Expand().Border(wxALL, FromDIP(12)));
  sizer->Add(reset, wxSizerFlags().Border(wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(12)));
  sizer->Add(
      size_row,
      wxSizerFlags().Border(wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(12)));
  page->SetSizer(sizer);
  return page;
}

OptionsDialog::~OptionsDialog() = default;

wxString OptionsDialog::Title() {
#if defined(__WXOSX__)
  return _("Settings");
#elif defined(__WXGTK__)
  return _("Preferences");
#else
  return _("Options");
#endif
}

void OptionsDialog::SetSizeScale(ByteSizeScale scale) {
  size_scale_->SetSelection(static_cast<int>(scale));
}

ByteSizeScale OptionsDialog::GetSizeScale() const {
  return size_scale_->GetSelection() == static_cast<int>(ByteSizeScale::LargestUnit)
             ? ByteSizeScale::LargestUnit
             : ByteSizeScale::Kibibytes;
}

void OptionsDialog::SetVolumeInfo(
    std::span<VolumeInformation const> system_volumes,
    std::span<VolumeInformation const> selected_volumes) {
  known_volumes_ = system_volumes;
  PopulateVolumesCtrl();
  for(long item = 0; item < list_ctrl_->GetItemCount(); ++item) {
    auto const& volume = known_volumes_[list_ctrl_->GetItemData(item)];
    if(std::ranges::find(selected_volumes, volume) != selected_volumes.end()) {
      list_ctrl_->CheckItem(item, true);
    }
  }
}

std::vector<VolumeInformation> OptionsDialog::GetCheckedVolumes() const {
  std::vector<bool> checked(known_volumes_.size());
  for(long item = 0; item < list_ctrl_->GetItemCount(); ++item) {
    checked[list_ctrl_->GetItemData(item)] = list_ctrl_->IsItemChecked(item);
  }
  std::vector<VolumeInformation> volumes;
  for(std::size_t i = 0; i < known_volumes_.size(); ++i) {
    if(checked[i]) {
      volumes.push_back(known_volumes_[i]);
    }
  }
  return volumes;
}

void OptionsDialog::PopulateVolumesCtrl() {
  list_ctrl_->AppendColumn(_("Name"), wxLIST_FORMAT_LEFT, FromDIP(200));
  list_ctrl_->AppendColumn(_("Kind"), wxLIST_FORMAT_LEFT, FromDIP(110));
  list_ctrl_->AppendColumn(_("Path"), wxLIST_FORMAT_LEFT, FromDIP(250));

  // Grouped by kind, in the order of VolumeKind, so internal volumes come
  // first. Each item's data is its volume's index in known_volumes_.
  std::vector<std::size_t> order(known_volumes_.size());
  std::iota(order.begin(), order.end(), std::size_t{0});
  std::ranges::stable_sort(order, {}, [this](std::size_t i) {
    return util::to_underlying(known_volumes_[i].kind());
  });

  for(std::size_t const index : order) {
    auto const& volume = known_volumes_[index];
    VolumeIcon icon = VolumeIcon::Folder;
    wxString kind;
    switch(volume.kind()) {
      case VolumeKind::Internal:
        icon = VolumeIcon::InternalDrive;
        kind = _("Internal");
        break;
      case VolumeKind::External:
        icon = (volume.flags() & VolumeFlags::ReadOnly)
                   ? VolumeIcon::ReadOnlyRemovableMedia
                   : VolumeIcon::RemovableDrive;
        kind = _("External");
        break;
      case VolumeKind::Network:
        kind = _("Network share");
        break;
      case VolumeKind::CloudStorage:
        kind = _("Cloud storage");
        break;
    }

    auto const item = list_ctrl_->InsertItem(
        list_ctrl_->GetItemCount(),
        wxString(volume.name().wstring()));
    list_ctrl_->SetItem(item, 1, kind);
    list_ctrl_->SetItem(item, 2, wxString(volume.mount_point().wstring()));
    list_ctrl_->SetItemImage(item, util::to_underlying(icon));
    list_ctrl_->SetItemPtrData(item, static_cast<wxUIntPtr>(index));
  }
}

void OptionsDialog::SetIndexSettings(
    fission::ui::IndexSettings const& settings,
    std::uint64_t files,
    std::uint64_t directories) {
  files_ = files;
  directories_ = directories;
  ShowIndexSettings(settings.normalised());
}

fission::ui::IndexSettings OptionsDialog::GetIndexSettings() const {
  fission::ui::IndexSettings s;
  s.file_size = file_size_->GetValue();
  s.directory_size = directory_size_->GetValue();
  s.modified_date = modified_date_->GetValue();
  s.created_date = created_date_->GetValue();
  s.accessed_date = accessed_date_->GetValue();
  for(std::size_t i = 0; i < fast_sorts_.size(); ++i) {
    s.set_fast_sort(fission::ui::kFastSortAttributes[i], fast_sorts_[i]->GetValue());
  }
  return s;
}

// Ticking a box ticks what it needs. Unticking one unticks what needs it.
void OptionsDialog::OnIndexOptionChanged(wxCommandEvent& event) {
  auto s = GetIndexSettings();
  if(!event.IsChecked()) {
    auto const* source = event.GetEventObject();
    if(source == file_size_) {
      s.directory_size = false;
      s.fast_size_sort = false;
    }
    else if(source == modified_date_) {
      s.fast_modified_sort = false;
    }
    else if(source == created_date_) {
      s.fast_created_sort = false;
    }
    else if(source == accessed_date_) {
      s.fast_accessed_sort = false;
    }
  }
  ShowIndexSettings(s.normalised());
}

void OptionsDialog::ShowIndexSettings(fission::ui::IndexSettings const& settings) {
  file_size_->SetValue(settings.file_size);
  directory_size_->SetValue(settings.directory_size);
  modified_date_->SetValue(settings.modified_date);
  created_date_->SetValue(settings.created_date);
  accessed_date_->SetValue(settings.accessed_date);
  for(std::size_t i = 0; i < fast_sorts_.size(); ++i) {
    fast_sorts_[i]->SetValue(
        settings.fast_sorts(fission::ui::kFastSortAttributes[i]));
  }
  UpdateMemoryEstimate();
}

void OptionsDialog::UpdateMemoryEstimate() {
  auto const s = GetIndexSettings().normalised();
  auto const per_file = s.memory_bytes(1, 0);
  auto const per_directory = s.memory_bytes(0, 1);
  wxString text = wxString::Format(
      _("Memory used: %llu bytes per file and %llu bytes per folder"),
      static_cast<unsigned long long>(per_file),
      static_cast<unsigned long long>(per_directory));
  if(files_ + directories_ > 0) {
    text += wxString::Format(
        _(", %s for %s files and %s folders."),
        FormatByteSize(s.memory_bytes(files_, directories_)),
        FormatCount(files_),
        FormatCount(directories_));
  }
  else {
    text += ".";
  }
  memory_estimate_->SetLabel(text);
  if(auto* page = memory_estimate_->GetParent()) {
    page->Layout();
  }
}
