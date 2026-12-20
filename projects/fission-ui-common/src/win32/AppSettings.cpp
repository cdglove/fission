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

#include <windows.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "fission/ui/RecordListState.hpp"

namespace fission::ui {

namespace {

constexpr wchar_t const* kVolumesKey = L"Software\\Fission\\Volumes";
constexpr wchar_t const* kIndexKey = L"Software\\Fission\\Index";
constexpr wchar_t const* kColumnsKey = L"Software\\Fission\\Columns";
constexpr wchar_t const* kWindowKey = L"Software\\Fission\\Window";
constexpr wchar_t const* kGeneralKey = L"Software\\Fission\\General";

std::wstring Utf8ToWide(std::string_view utf8) {
  if(utf8.empty()) {
    return {};
  }
  int const needed = MultiByteToWideChar(
      CP_UTF8,
      0,
      utf8.data(),
      static_cast<int>(utf8.size()),
      nullptr,
      0);
  if(needed <= 0) {
    return {};
  }
  std::wstring result(static_cast<std::size_t>(needed), L'\0');
  MultiByteToWideChar(
      CP_UTF8,
      0,
      utf8.data(),
      static_cast<int>(utf8.size()),
      result.data(),
      needed);
  return result;
}

std::string WideToUtf8(std::wstring_view wide) {
  if(wide.empty()) {
    return {};
  }
  int const needed = WideCharToMultiByte(
      CP_UTF8,
      0,
      wide.data(),
      static_cast<int>(wide.size()),
      nullptr,
      0,
      nullptr,
      nullptr);
  if(needed <= 0) {
    return {};
  }
  std::string result(static_cast<std::size_t>(needed), '\0');
  WideCharToMultiByte(
      CP_UTF8,
      0,
      wide.data(),
      static_cast<int>(wide.size()),
      result.data(),
      needed,
      nullptr,
      nullptr);
  return result;
}

struct IndexKey {
  wchar_t const* name;
  bool IndexSettings::* member;
};

constexpr std::array kIndexKeys = {
    IndexKey{L"FileSize", &IndexSettings::file_size},
    IndexKey{L"DirectorySize", &IndexSettings::directory_size},
    IndexKey{L"ModifiedDate", &IndexSettings::modified_date},
    IndexKey{L"CreatedDate", &IndexSettings::created_date},
    IndexKey{L"AccessedDate", &IndexSettings::accessed_date},
    IndexKey{L"FastNameSort", &IndexSettings::fast_name_sort},
    IndexKey{L"FastSizeSort", &IndexSettings::fast_size_sort},
    IndexKey{L"FastModifiedSort", &IndexSettings::fast_modified_sort},
    IndexKey{L"FastCreatedSort", &IndexSettings::fast_created_sort},
    IndexKey{L"FastAccessedSort", &IndexSettings::fast_accessed_sort},
};

std::optional<DWORD> ReadDword(HKEY key, wchar_t const* value_name) {
  DWORD val = 0;
  DWORD size = sizeof(val);
  DWORD type = 0;
  if(RegQueryValueExW(key, value_name, nullptr, &type, reinterpret_cast<LPBYTE>(&val), &size) ==
         ERROR_SUCCESS &&
     type == REG_DWORD) {
    return val;
  }
  return std::nullopt;
}

std::optional<std::wstring> ReadString(HKEY key, wchar_t const* value_name) {
  DWORD size = 0;
  DWORD type = 0;
  if(RegQueryValueExW(key, value_name, nullptr, &type, nullptr, &size) !=
         ERROR_SUCCESS ||
     type != REG_SZ || size < sizeof(wchar_t)) {
    return std::nullopt;
  }
  std::wstring value(size / sizeof(wchar_t), L'\0');
  if(RegQueryValueExW(
         key,
         value_name,
         nullptr,
         &type,
         reinterpret_cast<LPBYTE>(value.data()),
         &size) != ERROR_SUCCESS) {
    return std::nullopt;
  }
  while(!value.empty() && value.back() == L'\0') {
    value.pop_back();
  }
  return value;
}

void WriteDword(HKEY key, wchar_t const* value_name, DWORD value) {
  RegSetValueExW(
      key,
      value_name,
      0,
      REG_DWORD,
      reinterpret_cast<BYTE const*>(&value),
      sizeof(value));
}

void WriteString(HKEY key, wchar_t const* value_name, std::wstring const& value) {
  RegSetValueExW(
      key,
      value_name,
      0,
      REG_SZ,
      reinterpret_cast<BYTE const*>(value.c_str()),
      static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
}

std::vector<std::string> SplitComma(std::string_view text) {
  std::vector<std::string> parts;
  std::size_t pos = 0;
  while(pos <= text.size()) {
    std::size_t const comma = text.find(',', pos);
    std::string_view const part = (comma == std::string_view::npos)
                                      ? text.substr(pos)
                                      : text.substr(pos, comma - pos);
    if(!part.empty()) {
      parts.emplace_back(part);
    }
    if(comma == std::string_view::npos) {
      break;
    }
    pos = comma + 1;
  }
  return parts;
}

std::string JoinComma(std::vector<std::string> const& parts) {
  std::string result;
  for(std::size_t i = 0; i < parts.size(); ++i) {
    if(i > 0) {
      result += ',';
    }
    result += parts[i];
  }
  return result;
}

} // namespace

AppSettings AppSettings::Load() {
  AppSettings settings;
  HKEY key = nullptr;

  if(RegOpenKeyExW(HKEY_CURRENT_USER, kVolumesKey, 0, KEY_READ, &key) ==
     ERROR_SUCCESS) {
    if(auto const count = ReadDword(key, L"Count")) {
      std::vector<std::string> mounts;
      for(DWORD i = 0; i < *count; ++i) {
        std::wstring const val_name = L"MountPoint" + std::to_wstring(i);
        if(auto mount = ReadString(key, val_name.c_str())) {
          mounts.push_back(WideToUtf8(*mount));
        }
      }
      settings.mount_points = std::move(mounts);
    }
    RegCloseKey(key);
  }

  if(RegOpenKeyExW(HKEY_CURRENT_USER, kIndexKey, 0, KEY_READ, &key) ==
     ERROR_SUCCESS) {
    for(auto const& [name, member] : kIndexKeys) {
      if(auto const val = ReadDword(key, name)) {
        settings.index.*member = (*val != 0);
      }
    }
    RegCloseKey(key);
  }
  settings.index = settings.index.normalised();

  if(RegOpenKeyExW(HKEY_CURRENT_USER, kColumnsKey, 0, KEY_READ, &key) ==
     ERROR_SUCCESS) {
    if(auto const order_w = ReadString(key, L"Order")) {
      auto const hidden_list = SplitComma(
          WideToUtf8(ReadString(key, L"Hidden").value_or(L"")));
      RecordListLayout const defaults;
      std::vector<RecordListColumn> columns;
      for(std::string const& name : SplitComma(WideToUtf8(*order_w))) {
        auto const attr = ColumnAttributeFromKey(name);
        if(!attr) {
          continue;
        }
        RecordListColumn col = *std::ranges::find(
            defaults.columns(),
            *attr,
            &RecordListColumn::attribute);
        col.visible = std::ranges::find(hidden_list, name) == hidden_list.end();
        std::wstring const width_name = L"Width_" + Utf8ToWide(name);
        if(auto const w = ReadDword(key, width_name.c_str())) {
          col.width = static_cast<int>(*w);
        }
        columns.push_back(col);
      }
      settings.columns = RecordListLayout(columns);
    }
    if(auto const scale = ReadString(key, L"SizeScale")) {
      settings.size_scale = (*scale == L"LargestUnit")
                                ? ByteSizeScale::LargestUnit
                                : ByteSizeScale::Kibibytes;
    }
    RegCloseKey(key);
  }

  if(RegOpenKeyExW(HKEY_CURRENT_USER, kWindowKey, 0, KEY_READ, &key) ==
     ERROR_SUCCESS) {
    auto const left = ReadDword(key, L"Left");
    auto const top = ReadDword(key, L"Top");
    auto const right = ReadDword(key, L"Right");
    auto const bottom = ReadDword(key, L"Bottom");
    if(left && top && right && bottom) {
      WindowBounds b;
      b.left = static_cast<int>(static_cast<std::int32_t>(*left));
      b.top = static_cast<int>(static_cast<std::int32_t>(*top));
      b.width = static_cast<int>(static_cast<std::int32_t>(*right)) - b.left;
      b.height = static_cast<int>(static_cast<std::int32_t>(*bottom)) - b.top;
      b.has_position = true;
      b.maximized = ReadDword(key, L"Maximized").value_or(0) != 0;
      if(b.width > 0 && b.height > 0) {
        settings.window_bounds = b;
      }
    }
    RegCloseKey(key);
  }

  if(RegOpenKeyExW(HKEY_CURRENT_USER, kGeneralKey, 0, KEY_READ, &key) ==
     ERROR_SUCCESS) {
    if(auto const val = ReadDword(key, L"ShowTrayIcon")) {
      settings.show_tray_icon = (*val != 0);
    }
    if(auto const val = ReadDword(key, L"CloseToTray")) {
      settings.close_to_tray = (*val != 0);
    }
    if(auto const hk = ReadString(key, L"ToggleHotkey")) {
      settings.toggle_hotkey = Hotkey::Parse(WideToUtf8(*hk));
    }
    RegCloseKey(key);
  }

  return settings;
}

void AppSettings::Save() const {
  HKEY key = nullptr;

  if(mount_points) {
    RegDeleteTreeW(HKEY_CURRENT_USER, kVolumesKey);
    if(RegCreateKeyExW(
           HKEY_CURRENT_USER,
           kVolumesKey,
           0,
           nullptr,
           0,
           KEY_WRITE,
           nullptr,
           &key,
           nullptr) == ERROR_SUCCESS) {
      WriteDword(key, L"Count", static_cast<DWORD>(mount_points->size()));
      for(std::size_t i = 0; i < mount_points->size(); ++i) {
        std::wstring const val_name = L"MountPoint" + std::to_wstring(i);
        WriteString(key, val_name.c_str(), Utf8ToWide((*mount_points)[i]));
      }
      RegCloseKey(key);
    }
  }

  if(RegCreateKeyExW(HKEY_CURRENT_USER, kIndexKey, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) ==
     ERROR_SUCCESS) {
    for(auto const& [name, member] : kIndexKeys) {
      WriteDword(key, name, (index.*member) ? 1 : 0);
    }
    RegCloseKey(key);
  }

  if(RegCreateKeyExW(
         HKEY_CURRENT_USER,
         kColumnsKey,
         0,
         nullptr,
         0,
         KEY_WRITE,
         nullptr,
         &key,
         nullptr) == ERROR_SUCCESS) {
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
      std::wstring const width_name = L"Width_" + Utf8ToWide(name);
      WriteDword(key, width_name.c_str(), static_cast<DWORD>(col.width));
    }
    WriteString(key, L"Order", Utf8ToWide(JoinComma(order)));
    WriteString(key, L"Hidden", Utf8ToWide(JoinComma(hidden)));
    WriteString(
        key,
        L"SizeScale",
        size_scale == ByteSizeScale::LargestUnit ? L"LargestUnit" : L"KiB");
    RegCloseKey(key);
  }

  if(window_bounds) {
    if(RegCreateKeyExW(
           HKEY_CURRENT_USER,
           kWindowKey,
           0,
           nullptr,
           0,
           KEY_WRITE,
           nullptr,
           &key,
           nullptr) == ERROR_SUCCESS) {
      WriteDword(key, L"Left", static_cast<DWORD>(window_bounds->left));
      WriteDword(key, L"Top", static_cast<DWORD>(window_bounds->top));
      WriteDword(
          key,
          L"Right",
          static_cast<DWORD>(window_bounds->left + window_bounds->width));
      WriteDword(
          key,
          L"Bottom",
          static_cast<DWORD>(window_bounds->top + window_bounds->height));
      WriteDword(key, L"Maximized", window_bounds->maximized ? 1 : 0);
      RegCloseKey(key);
    }
  }

  if(RegCreateKeyExW(
         HKEY_CURRENT_USER,
         kGeneralKey,
         0,
         nullptr,
         0,
         KEY_WRITE,
         nullptr,
         &key,
         nullptr) == ERROR_SUCCESS) {
    WriteDword(key, L"ShowTrayIcon", show_tray_icon ? 1 : 0);
    WriteDword(key, L"CloseToTray", close_to_tray ? 1 : 0);
    WriteString(key, L"ToggleHotkey", Utf8ToWide(toggle_hotkey.ToString()));
    RegCloseKey(key);
  }
}

} // namespace fission::ui
