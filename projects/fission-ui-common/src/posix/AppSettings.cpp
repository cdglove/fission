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
#include "fission/ui/AppSettings.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "absl/log/log.h"
#include "fission/ui/RecordListState.hpp"

namespace fission::ui {

namespace {

struct IndexKey {
  char const* name;
  bool IndexSettings::* member;
};

constexpr std::array kIndexKeys = {
    IndexKey{"FileSize", &IndexSettings::file_size},
    IndexKey{"DirectorySize", &IndexSettings::directory_size},
    IndexKey{"ModifiedDate", &IndexSettings::modified_date},
    IndexKey{"CreatedDate", &IndexSettings::created_date},
    IndexKey{"AccessedDate", &IndexSettings::accessed_date},
    IndexKey{"FastNameSort", &IndexSettings::fast_name_sort},
    IndexKey{"FastSizeSort", &IndexSettings::fast_size_sort},
    IndexKey{"FastModifiedSort", &IndexSettings::fast_modified_sort},
    IndexKey{"FastCreatedSort", &IndexSettings::fast_created_sort},
    IndexKey{"FastAccessedSort", &IndexSettings::fast_accessed_sort},
};

std::filesystem::path SettingsFilePath() {
  std::filesystem::path base;
  if(char const* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && xdg[0] != '\0') {
    base = xdg;
  }
  else if(char const* home = std::getenv("HOME"); home && home[0] != '\0') {
    base = std::filesystem::path(home) / ".config";
  }
  else {
    base = ".";
  }
  return base / "Fission" / "settings.ini";
}

std::vector<std::string> Split(std::string_view text, char sep) {
  std::vector<std::string> parts;
  std::size_t pos = 0;
  while(pos <= text.size()) {
    std::size_t const next = text.find(sep, pos);
    std::string_view const part = (next == std::string_view::npos)
                                      ? text.substr(pos)
                                      : text.substr(pos, next - pos);
    if(!part.empty()) {
      parts.emplace_back(part);
    }
    if(next == std::string_view::npos) {
      break;
    }
    pos = next + 1;
  }
  return parts;
}

std::string Join(std::vector<std::string> const& parts, char sep) {
  std::string out;
  for(std::size_t i = 0; i < parts.size(); ++i) {
    if(i > 0) {
      out += sep;
    }
    out += parts[i];
  }
  return out;
}

using IniMap = std::map<std::string, std::map<std::string, std::string>>;

IniMap ReadIni(std::filesystem::path const& path) {
  IniMap data;
  std::ifstream in(path);
  if(!in) {
    return data;
  }
  std::string section;
  std::string line;
  while(std::getline(in, line)) {
    if(!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    if(line.empty() || line[0] == '#' || line[0] == ';') {
      continue;
    }
    if(line.front() == '[' && line.back() == ']') {
      section = line.substr(1, line.size() - 2);
      continue;
    }
    std::size_t const eq = line.find('=');
    if(eq != std::string::npos) {
      data[section][line.substr(0, eq)] = line.substr(eq + 1);
    }
  }
  return data;
}

} // namespace

AppSettings AppSettings::Load() {
  AppSettings settings;
  IniMap const ini = ReadIni(SettingsFilePath());

  if(auto sec = ini.find("Volumes"); sec != ini.end()) {
    if(auto it = sec->second.find("Count"); it != sec->second.end()) {
      int const count = std::atoi(it->second.c_str());
      if(count >= 0) {
        std::vector<std::string> mounts;
        for(int i = 0; i < count; ++i) {
          if(auto mit = sec->second.find("MountPoint" + std::to_string(i));
             mit != sec->second.end()) {
            mounts.push_back(mit->second);
          }
        }
        settings.mount_points = std::move(mounts);
      }
    }
  }

  if(auto sec = ini.find("Index"); sec != ini.end()) {
    for(auto const& [name, member] : kIndexKeys) {
      if(auto it = sec->second.find(name); it != sec->second.end()) {
        settings.index.*member = (it->second == "true" || it->second == "1");
      }
    }
  }
  settings.index = settings.index.normalised();

  if(auto sec = ini.find("Columns"); sec != ini.end()) {
    if(auto it = sec->second.find("Order"); it != sec->second.end()) {
      std::vector<std::string> hidden;
      if(auto hit = sec->second.find("Hidden"); hit != sec->second.end()) {
        hidden = Split(hit->second, ',');
      }
      RecordListLayout const defaults;
      std::vector<RecordListColumn> columns;
      for(std::string const& name : Split(it->second, ',')) {
        auto const attr = ColumnAttributeFromKey(name);
        if(!attr) {
          continue;
        }
        RecordListColumn col = *std::ranges::find(
            defaults.columns(),
            *attr,
            &RecordListColumn::attribute);
        col.visible = std::ranges::find(hidden, name) == hidden.end();
        if(auto wit = sec->second.find("Width_" + name); wit != sec->second.end()) {
          col.width = std::atoi(wit->second.c_str());
        }
        columns.push_back(col);
      }
      settings.columns = RecordListLayout(columns);
    }
    if(auto it = sec->second.find("SizeScale"); it != sec->second.end()) {
      settings.size_scale = (it->second == "LargestUnit")
                                ? ByteSizeScale::LargestUnit
                                : ByteSizeScale::Kibibytes;
    }
  }

  if(auto sec = ini.find("Window"); sec != ini.end()) {
    auto wit = sec->second.find("Width");
    auto hit = sec->second.find("Height");
    if(wit != sec->second.end() && hit != sec->second.end()) {
      WindowBounds b;
      b.width = std::atoi(wit->second.c_str());
      b.height = std::atoi(hit->second.c_str());
      if(auto mit = sec->second.find("Maximized"); mit != sec->second.end()) {
        b.maximized = (mit->second == "true" || mit->second == "1");
      }
      if(b.width > 0 && b.height > 0) {
        settings.window_bounds = b;
      }
    }
  }

  if(auto sec = ini.find("General"); sec != ini.end()) {
    if(auto it = sec->second.find("ShowTrayIcon"); it != sec->second.end()) {
      settings.show_tray_icon = (it->second == "true" || it->second == "1");
    }
    if(auto it = sec->second.find("CloseToTray"); it != sec->second.end()) {
      settings.close_to_tray = (it->second == "true" || it->second == "1");
    }
    if(auto it = sec->second.find("ToggleHotkey"); it != sec->second.end()) {
      settings.toggle_hotkey = Hotkey::Parse(it->second);
    }
  }

  return settings;
}

void AppSettings::Save() const {
  std::filesystem::path const path = SettingsFilePath();
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);

  std::ofstream out(path, std::ios::trunc);
  if(!out) {
    LOG(WARNING) << "Couldn't save settings to " << path.string();
    return;
  }

  if(mount_points) {
    out << "[Volumes]\n";
    out << "Count=" << mount_points->size() << "\n";
    for(std::size_t i = 0; i < mount_points->size(); ++i) {
      out << "MountPoint" << i << "=" << (*mount_points)[i] << "\n";
    }
    out << "\n";
  }

  out << "[Index]\n";
  for(auto const& [name, member] : kIndexKeys) {
    out << name << "=" << ((index.*member) ? "true" : "false") << "\n";
  }
  out << "\n";

  out << "[Columns]\n";
  std::vector<std::string> order;
  std::vector<std::string> hidden;
  for(auto const& col : columns.columns()) {
    char const* name = ColumnKeyName(col.attribute);
    if(!name) {
      continue;
    }
    order.emplace_back(name);
    if(!col.visible) {
      hidden.emplace_back(name);
    }
    out << "Width_" << name << "=" << col.width << "\n";
  }
  out << "Order=" << Join(order, ',') << "\n";
  out << "Hidden=" << Join(hidden, ',') << "\n";
  out << "SizeScale="
      << (size_scale == ByteSizeScale::LargestUnit ? "LargestUnit" : "KiB")
      << "\n";

  if(window_bounds) {
    out << "\n[Window]\n";
    out << "Width=" << window_bounds->width << "\n";
    out << "Height=" << window_bounds->height << "\n";
    out << "Maximized=" << (window_bounds->maximized ? "true" : "false") << "\n";
  }

  out << "\n[General]\n";
  out << "ShowTrayIcon=" << (show_tray_icon ? "true" : "false") << "\n";
  out << "CloseToTray=" << (close_to_tray ? "true" : "false") << "\n";
  out << "ToggleHotkey=" << toggle_hotkey.ToString() << "\n";
}

} // namespace fission::ui
