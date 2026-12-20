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

#import <Foundation/Foundation.h>

#include <algorithm>
#include <array>
#include <string>
#include <vector>

#include "fission/ui/RecordListState.hpp"

namespace fission::ui {

namespace {

NSString* const kMountPointsKey = @"Volumes.MountPoints";
NSString* const kColumnOrderKey = @"Columns.Order";
NSString* const kHiddenColumnsKey = @"Columns.Hidden";
NSString* const kColumnWidthsKey = @"Columns.Widths";
NSString* const kSizeScaleKey = @"Columns.SizeScale";
NSString* const kWindowFrameKey = @"Window.Frame";
NSString* const kShowTrayIconKey = @"General.ShowTrayIcon";
NSString* const kCloseToTrayKey = @"General.CloseToTray";
NSString* const kToggleHotkeyKey = @"General.ToggleHotkey";

NSString* const kKibibytesName = @"KiB";
NSString* const kLargestUnitName = @"LargestUnit";

struct IndexKey {
  NSString* key;
  bool IndexSettings::* member;
};

std::array<IndexKey, 10> IndexKeys() {
  return {{
      {.key = @"Index.FileSize", .member = &IndexSettings::file_size},
      {.key = @"Index.DirectorySize", .member = &IndexSettings::directory_size},
      {.key = @"Index.ModifiedDate", .member = &IndexSettings::modified_date},
      {.key = @"Index.CreatedDate", .member = &IndexSettings::created_date},
      {.key = @"Index.AccessedDate", .member = &IndexSettings::accessed_date},
      {.key = @"Index.FastNameSort", .member = &IndexSettings::fast_name_sort},
      {.key = @"Index.FastSizeSort", .member = &IndexSettings::fast_size_sort},
      {.key = @"Index.FastModifiedSort",
       .member = &IndexSettings::fast_modified_sort},
      {.key = @"Index.FastCreatedSort",
       .member = &IndexSettings::fast_created_sort},
      {.key = @"Index.FastAccessedSort",
       .member = &IndexSettings::fast_accessed_sort},
  }};
}

RecordListLayout LoadColumns(NSUserDefaults* defaults) {
  NSArray<NSString*>* order = [defaults stringArrayForKey:kColumnOrderKey];
  if (!order || order.count == 0) {
    return {};
  }
  NSArray<NSString*>* hidden_array =
      [defaults stringArrayForKey:kHiddenColumnsKey];
  NSSet<NSString*>* hidden =
      hidden_array ? [NSSet setWithArray:hidden_array] : [NSSet set];
  NSDictionary<NSString*, NSNumber*>* widths =
      [defaults dictionaryForKey:kColumnWidthsKey];

  RecordListLayout const defaults_layout;
  std::vector<RecordListColumn> columns;
  for (NSString* name in order) {
    auto const attribute = ColumnAttributeFromKey(name.UTF8String);
    if (!attribute) {
      continue;
    }
    RecordListColumn column = *std::ranges::find(
        defaults_layout.columns(), *attribute, &RecordListColumn::attribute);
    column.visible = ![hidden containsObject:name];
    if (NSNumber* width = widths[name]; [width isKindOfClass:[NSNumber class]]) {
      column.width = width.intValue;
    }
    columns.push_back(column);
  }
  return RecordListLayout(columns);
}

void SaveColumns(NSUserDefaults* defaults, RecordListLayout const& layout) {
  NSMutableArray<NSString*>* order = [NSMutableArray array];
  NSMutableArray<NSString*>* hidden = [NSMutableArray array];
  NSMutableDictionary<NSString*, NSNumber*>* widths =
      [NSMutableDictionary dictionary];
  for (RecordListColumn const& column : layout.columns()) {
    char const* key = ColumnKeyName(column.attribute);
    if (!key) {
      continue;
    }
    NSString* name = @(key);
    [order addObject:name];
    if (!column.visible) {
      [hidden addObject:name];
    }
    widths[name] = @(column.width);
  }
  [defaults setObject:order forKey:kColumnOrderKey];
  [defaults setObject:hidden forKey:kHiddenColumnsKey];
  [defaults setObject:widths forKey:kColumnWidthsKey];
}

} // namespace

AppSettings AppSettings::Load() {
  AppSettings settings;
  NSUserDefaults* defaults = [NSUserDefaults standardUserDefaults];

  if (NSArray<NSString*>* saved_mounts =
          [defaults stringArrayForKey:kMountPointsKey]) {
    std::vector<std::string> mount_points;
    mount_points.reserve(saved_mounts.count);
    for (NSString* mount in saved_mounts) {
      mount_points.emplace_back(mount.UTF8String);
    }
    settings.mount_points = std::move(mount_points);
  }

  for (auto const& [key, member] : IndexKeys()) {
    if ([defaults objectForKey:key] != nil) {
      settings.index.*member = [defaults boolForKey:key];
    }
  }
  settings.index = settings.index.normalised();
  settings.columns = LoadColumns(defaults);

  if (NSString* scale = [defaults stringForKey:kSizeScaleKey]) {
    settings.size_scale = [scale isEqualToString:kLargestUnitName]
                              ? ByteSizeScale::LargestUnit
                              : ByteSizeScale::Kibibytes;
  }

  if (NSString* frame = [defaults stringForKey:kWindowFrameKey]) {
    settings.window_frame = frame.UTF8String;
  }

  if ([defaults objectForKey:kShowTrayIconKey] != nil) {
    settings.show_tray_icon = [defaults boolForKey:kShowTrayIconKey];
  }
  if ([defaults objectForKey:kCloseToTrayKey] != nil) {
    settings.close_to_tray = [defaults boolForKey:kCloseToTrayKey];
  }
  if (NSString* hk = [defaults stringForKey:kToggleHotkeyKey]) {
    settings.toggle_hotkey = Hotkey::Parse(hk.UTF8String);
  }

  return settings;
}

void AppSettings::Save() const {
  NSUserDefaults* defaults = [NSUserDefaults standardUserDefaults];

  if (mount_points) {
    NSMutableArray<NSString*>* mounts =
        [NSMutableArray arrayWithCapacity:mount_points->size()];
    for (std::string const& mount : *mount_points) {
      [mounts addObject:@(mount.c_str())];
    }
    [defaults setObject:mounts forKey:kMountPointsKey];
  }

  for (auto const& [key, member] : IndexKeys()) {
    [defaults setBool:index.*member forKey:key];
  }

  SaveColumns(defaults, columns);
  [defaults setObject:(size_scale == ByteSizeScale::LargestUnit
                           ? kLargestUnitName
                           : kKibibytesName)
               forKey:kSizeScaleKey];

  if (!window_frame.empty()) {
    [defaults setObject:@(window_frame.c_str()) forKey:kWindowFrameKey];
  }

  [defaults setBool:show_tray_icon forKey:kShowTrayIconKey];
  [defaults setBool:close_to_tray forKey:kCloseToTrayKey];
  std::string const hk = toggle_hotkey.ToString();
  [defaults setObject:@(hk.c_str()) forKey:kToggleHotkeyKey];

  [defaults synchronize];
}

} // namespace fission::ui
