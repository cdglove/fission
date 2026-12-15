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
#include "AppSettings.hpp"

#include <wx/arrstr.h>
#include <wx/config.h>
#include <wx/string.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/log/log.h"

namespace {

constexpr char const* kAppName = "Fission";
constexpr char const* kVolumeCount = "/Volumes/Count";
constexpr char const* kVolumePrefix = "/Volumes/MountPoint";

// Named for the attribute they hold, so that reordering IndexSettings doesn't
// change what's read back.
struct IndexKey {
  char const* key;
  bool fission::ui::IndexSettings::* member;
};

constexpr std::array kIndexKeys = {
    IndexKey{.key = "/Index/FileSize", .member = &fission::ui::IndexSettings::file_size},
    IndexKey{
        .key = "/Index/DirectorySize",
        .member = &fission::ui::IndexSettings::directory_size},
    IndexKey{
        .key = "/Index/ModifiedDate",
        .member = &fission::ui::IndexSettings::modified_date},
    IndexKey{
        .key = "/Index/CreatedDate",
        .member = &fission::ui::IndexSettings::created_date},
    IndexKey{
        .key = "/Index/AccessedDate",
        .member = &fission::ui::IndexSettings::accessed_date},
    IndexKey{
        .key = "/Index/FastNameSort",
        .member = &fission::ui::IndexSettings::fast_name_sort},
    IndexKey{
        .key = "/Index/FastSizeSort",
        .member = &fission::ui::IndexSettings::fast_size_sort},
    IndexKey{
        .key = "/Index/FastModifiedSort",
        .member = &fission::ui::IndexSettings::fast_modified_sort},
    IndexKey{
        .key = "/Index/FastCreatedSort",
        .member = &fission::ui::IndexSettings::fast_created_sort},
    IndexKey{
        .key = "/Index/FastAccessedSort",
        .member = &fission::ui::IndexSettings::fast_accessed_sort},
};

constexpr char const* kColumnOrder = "/Columns/Order";
constexpr char const* kHiddenColumns = "/Columns/Hidden";
constexpr char const* kColumnWidthPrefix = "/Columns/Width/";
constexpr char const* kSizeScale = "/Columns/SizeScale";

// The names scales are saved under, which stay the same if the enumerators
// are renamed.
constexpr char const* kKibibytesName = "KiB";
constexpr char const* kLargestUnitName = "LargestUnit";

ByteSizeScale LoadSizeScale(wxConfigBase& config) {
  wxString name;
  config.Read(kSizeScale, &name);
  return name == kLargestUnitName ? ByteSizeScale::LargestUnit
                                  : ByteSizeScale::Kibibytes;
}

void SaveSizeScale(wxConfigBase& config, ByteSizeScale scale) {
  config.Write(
      kSizeScale,
      scale == ByteSizeScale::LargestUnit ? kLargestUnitName : kKibibytesName);
}

// The names columns are saved under, which stay the same if the attributes
// are renamed.
struct ColumnKey {
  fsdb::RecordAttribute attribute;
  char const* name;
};

constexpr std::array kColumnKeys = {
    ColumnKey{.attribute = fsdb::RecordAttribute::Name, .name = "Name"},
    ColumnKey{.attribute = fsdb::RecordAttribute::Path, .name = "Path"},
    ColumnKey{.attribute = fsdb::RecordAttribute::Size, .name = "Size"},
    ColumnKey{.attribute = fsdb::RecordAttribute::ModifiedDate, .name = "Modified"},
    ColumnKey{.attribute = fsdb::RecordAttribute::CreatedDate, .name = "Created"},
    ColumnKey{.attribute = fsdb::RecordAttribute::AccessedDate, .name = "Accessed"},
};

char const* ColumnName(fsdb::RecordAttribute attribute) {
  auto const it = std::ranges::find(kColumnKeys, attribute, &ColumnKey::attribute);
  return it == kColumnKeys.end() ? nullptr : it->name;
}

std::optional<fsdb::RecordAttribute> ColumnAttribute(wxString const& name) {
  auto const it = std::ranges::find_if(kColumnKeys, [&](ColumnKey const& key) {
    return name == key.name;
  });
  if(it == kColumnKeys.end()) {
    return std::nullopt;
  }
  return it->attribute;
}

fission::ui::RecordListLayout LoadColumns(wxConfigBase& config) {
  wxString order;
  if(!config.Read(kColumnOrder, &order)) {
    return {};
  }
  wxString hidden;
  config.Read(kHiddenColumns, &hidden);
  wxArrayString const hidden_names = wxSplit(hidden, ',', '\0');
  fission::ui::RecordListLayout const defaults;

  std::vector<fission::ui::RecordListColumn> columns;
  for(wxString const& name : wxSplit(order, ',', '\0')) {
    auto const attribute = ColumnAttribute(name);
    if(!attribute) {
      continue;
    }
    fission::ui::RecordListColumn column = *std::ranges::find(
        defaults.columns(),
        *attribute,
        &fission::ui::RecordListColumn::attribute);
    column.visible = hidden_names.Index(name) == wxNOT_FOUND;
    long width = 0;
    if(config.Read(kColumnWidthPrefix + name, &width)) {
      column.width = static_cast<int>(width);
    }
    columns.push_back(column);
  }
  return fission::ui::RecordListLayout(columns);
}

void SaveColumns(wxConfigBase& config, fission::ui::RecordListLayout const& layout) {
  wxArrayString order;
  wxArrayString hidden;
  for(fission::ui::RecordListColumn const& column : layout.columns()) {
    char const* name = ColumnName(column.attribute);
    if(!name) {
      continue;
    }
    order.push_back(name);
    if(!column.visible) {
      hidden.push_back(name);
    }
    config.Write(kColumnWidthPrefix + wxString(name), static_cast<long>(column.width));
  }
  config.Write(kColumnOrder, wxJoin(order, ',', '\0'));
  config.Write(kHiddenColumns, wxJoin(hidden, ',', '\0'));
}

constexpr char const* kWindowGroup = "/Window";

std::map<std::string, int> LoadWindowGeometry(wxConfigBase& config) {
  std::map<std::string, int> geometry;
  wxConfigPathChanger const path(&config, wxString(kWindowGroup) + "/");
  wxString name;
  long cookie = 0;
  for(bool more = config.GetFirstEntry(name, cookie); more;
      more = config.GetNextEntry(name, cookie)) {
    long value = 0;
    if(config.Read(name, &value)) {
      geometry[name.utf8_string()] = static_cast<int>(value);
    }
  }
  return geometry;
}

void SaveWindowGeometry(wxConfigBase& config, std::map<std::string, int> const& geometry) {
  // Replaced as a whole, so that values a platform no longer gives don't
  // linger.
  config.DeleteGroup(kWindowGroup);
  for(auto const& [name, value] : geometry) {
    config.Write(
        wxString(kWindowGroup) + "/" + wxString::FromUTF8(name),
        static_cast<long>(value));
  }
}

std::unique_ptr<wxConfigBase> OpenConfig() {
  // wxCONFIG_USE_XDG only affects file based configs, which are used on
  // macOS and Linux. The app name is given here rather than set on wxApp,
  // which on GTK would change how the window is matched to fission.desktop.
  return std::make_unique<wxConfig>(
      kAppName,
      wxEmptyString,
      wxEmptyString,
      wxEmptyString,
      wxCONFIG_USE_LOCAL_FILE | wxCONFIG_USE_XDG);
}

wxString VolumeKey(long index) {
  return wxString::Format("%s%ld", kVolumePrefix, index);
}

} // namespace

AppSettings AppSettings::Load() {
  AppSettings settings;
  auto const config = OpenConfig();

  long count = 0;
  if(config->Read(kVolumeCount, &count) && count >= 0) {
    std::vector<std::string> mount_points;
    for(long i = 0; i < count; ++i) {
      wxString mount_point;
      if(config->Read(VolumeKey(i), &mount_point)) {
        mount_points.push_back(mount_point.utf8_string());
      }
    }
    settings.mount_points = std::move(mount_points);
  }

  for(auto const& [key, member] : kIndexKeys) {
    bool value = settings.index.*member;
    config->Read(key, &value);
    settings.index.*member = value;
  }
  settings.index = settings.index.normalised();
  settings.columns = LoadColumns(*config);
  settings.size_scale = LoadSizeScale(*config);
  settings.window_geometry = LoadWindowGeometry(*config);
  return settings;
}

void AppSettings::Save() const {
  auto const config = OpenConfig();

  if(mount_points) {
    config->DeleteGroup("/Volumes");
    config->Write(kVolumeCount, static_cast<long>(mount_points->size()));
    for(std::size_t i = 0; i < mount_points->size(); ++i) {
      config->Write(
          VolumeKey(static_cast<long>(i)),
          wxString::FromUTF8((*mount_points)[i]));
    }
  }

  for(auto const& [key, member] : kIndexKeys) {
    config->Write(key, index.*member);
  }

  SaveColumns(*config, columns);
  SaveSizeScale(*config, size_scale);
  if(!window_geometry.empty()) {
    SaveWindowGeometry(*config, window_geometry);
  }

  if(!config->Flush()) {
    LOG(WARNING) << "Couldn't save settings.";
  }
}
