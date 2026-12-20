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

#import <Carbon/Carbon.h>
#import <Cocoa/Cocoa.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <functional>
#include <numeric>
#include <string>
#include <vector>

#include "CallbackTarget.hpp"
#include "fission/ui/Formatting.hpp"
#include "fission/ui/StatusFormatting.hpp"

namespace {

using fission::macos::ToNSString;

NSString* StoreDateTip(NSString* date) {
  return [NSString
      stringWithFormat:@"Store the %@ date of every file and folder.\n"
                        "Uses 8 bytes per file or folder.",
                       date];
}

NSString* FastSortDateTip(NSString* date) {
  return [NSString
      stringWithFormat:
          @"Keep every file and folder in order of %@ date, so that sorting by "
           "it is immediate.\n"
           "Uses 4 bytes per file or folder, and needs the %@ date stored: 12 "
           "bytes per file or folder in all.",
          date,
          date];
}

NSImage* VolumeIconImage(VolumeInformation const& volume) {
  NSWorkspace* ws = [NSWorkspace sharedWorkspace];
  NSImage* img = nil;
  switch (volume.kind()) {
    case VolumeKind::Internal:
      img = [NSImage imageNamed:NSImageNameComputer];
      break;
    case VolumeKind::External:
      img = [ws iconForContentType:UTTypeVolume];
      break;
    case VolumeKind::Network:
      img = [NSImage imageNamed:NSImageNameNetwork];
      break;
    case VolumeKind::CloudStorage:
      img = [ws iconForContentType:UTTypeFolder];
      break;
  }
  if (!img) {
    img = [ws iconForContentType:UTTypeVolume];
  }
  img = [img copy];
  img.size = NSMakeSize(16.0, 16.0);
  return img;
}

NSTextField* MakeWrappingLabel(NSString* text) {
  NSTextField* label = [NSTextField wrappingLabelWithString:text];
  label.font = [NSFont systemFontOfSize:11.0];
  label.textColor = [NSColor secondaryLabelColor];
  label.translatesAutoresizingMaskIntoConstraints = NO;
  return label;
}

std::string_view CanonicalKeyFromKeyCode(unsigned short key_code) {
  switch (key_code) {
    case kVK_ANSI_A: return "A";
    case kVK_ANSI_B: return "B";
    case kVK_ANSI_C: return "C";
    case kVK_ANSI_D: return "D";
    case kVK_ANSI_E: return "E";
    case kVK_ANSI_F: return "F";
    case kVK_ANSI_G: return "G";
    case kVK_ANSI_H: return "H";
    case kVK_ANSI_I: return "I";
    case kVK_ANSI_J: return "J";
    case kVK_ANSI_K: return "K";
    case kVK_ANSI_L: return "L";
    case kVK_ANSI_M: return "M";
    case kVK_ANSI_N: return "N";
    case kVK_ANSI_O: return "O";
    case kVK_ANSI_P: return "P";
    case kVK_ANSI_Q: return "Q";
    case kVK_ANSI_R: return "R";
    case kVK_ANSI_S: return "S";
    case kVK_ANSI_T: return "T";
    case kVK_ANSI_U: return "U";
    case kVK_ANSI_V: return "V";
    case kVK_ANSI_W: return "W";
    case kVK_ANSI_X: return "X";
    case kVK_ANSI_Y: return "Y";
    case kVK_ANSI_Z: return "Z";
    case kVK_ANSI_0: return "0";
    case kVK_ANSI_1: return "1";
    case kVK_ANSI_2: return "2";
    case kVK_ANSI_3: return "3";
    case kVK_ANSI_4: return "4";
    case kVK_ANSI_5: return "5";
    case kVK_ANSI_6: return "6";
    case kVK_ANSI_7: return "7";
    case kVK_ANSI_8: return "8";
    case kVK_ANSI_9: return "9";
    case kVK_F1: return "F1";
    case kVK_F2: return "F2";
    case kVK_F3: return "F3";
    case kVK_F4: return "F4";
    case kVK_F5: return "F5";
    case kVK_F6: return "F6";
    case kVK_F7: return "F7";
    case kVK_F8: return "F8";
    case kVK_F9: return "F9";
    case kVK_F10: return "F10";
    case kVK_F11: return "F11";
    case kVK_F12: return "F12";
    case kVK_Space: return "Space";
    case kVK_Tab: return "Tab";
    case kVK_Return: return "Enter";
    case kVK_Delete: return "Backspace";
    case kVK_ForwardDelete: return "Delete";
    case kVK_Home: return "Home";
    case kVK_End: return "End";
    case kVK_PageUp: return "PageUp";
    case kVK_PageDown: return "PageDown";
    case kVK_UpArrow: return "Up";
    case kVK_DownArrow: return "Down";
    case kVK_LeftArrow: return "Left";
    case kVK_RightArrow: return "Right";
    case kVK_ANSI_Minus: return "-";
    case kVK_ANSI_Equal: return "=";
    case kVK_ANSI_LeftBracket: return "[";
    case kVK_ANSI_RightBracket: return "]";
    case kVK_ANSI_Backslash: return "\\";
    case kVK_ANSI_Semicolon: return ";";
    case kVK_ANSI_Quote: return "'";
    case kVK_ANSI_Comma: return ",";
    case kVK_ANSI_Period: return ".";
    case kVK_ANSI_Slash: return "/";
    case kVK_ANSI_Grave: return "`";
    default: return {};
  }
}

} // namespace

@interface FissionHotkeyField : NSTextField {
 @public
  fission::ui::Hotkey hotkey_;
  bool recording_;
  std::function<void()> on_change_;
}
- (void)refreshDisplay;
- (void)clearHotkey;
@end

@implementation FissionHotkeyField
- (BOOL)acceptsFirstResponder {
  return YES;
}
- (BOOL)becomeFirstResponder {
  recording_ = true;
  [self refreshDisplay];
  return YES;
}
- (BOOL)resignFirstResponder {
  recording_ = false;
  [self refreshDisplay];
  return YES;
}
- (void)mouseDown:(NSEvent*)event {
  (void)event;
  [self.window makeFirstResponder:self];
}
- (void)keyDown:(NSEvent*)event {
  if (!recording_) {
    [super keyDown:event];
    return;
  }
  unsigned short const code = event.keyCode;
  if (code == kVK_Escape) {
    [self.window makeFirstResponder:nil];
    return;
  }
  NSEventModifierFlags const mods =
      event.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
  bool const ctrl = (mods & NSEventModifierFlagControl) != 0;
  bool const alt = (mods & NSEventModifierFlagOption) != 0;
  bool const shift = (mods & NSEventModifierFlagShift) != 0;
  bool const super = (mods & NSEventModifierFlagCommand) != 0;
  if (!ctrl && !alt && !shift && !super) {
    if (code == kVK_Delete || code == kVK_ForwardDelete) {
      [self clearHotkey];
      [self.window makeFirstResponder:nil];
    }
    return;
  }
  std::string_view const key = CanonicalKeyFromKeyCode(code);
  if (key.empty()) {
    return;
  }
  hotkey_.ctrl = ctrl;
  hotkey_.alt = alt;
  hotkey_.shift = shift;
  hotkey_.super = super;
  hotkey_.key = std::string(key);
  recording_ = false;
  [self refreshDisplay];
  if (on_change_) {
    on_change_();
  }
  [self.window makeFirstResponder:nil];
}
- (void)clearHotkey {
  hotkey_ = {};
  recording_ = false;
  [self refreshDisplay];
  if (on_change_) {
    on_change_();
  }
}
- (void)refreshDisplay {
  if (recording_) {
    self.stringValue = @"Press shortcut\u2026";
    self.textColor = [NSColor systemBlueColor];
  } else {
    self.stringValue = ToNSString(hotkey_.FormatForDisplay(true));
    self.textColor =
        hotkey_.valid() ? [NSColor labelColor] : [NSColor secondaryLabelColor];
  }
}
@end

@interface FissionOptionsDelegate
    : NSObject <NSTableViewDataSource, NSTableViewDelegate, NSWindowDelegate> {
 @public
  OptionsDialog::Impl* impl_;
}
@end

class OptionsDialog::Impl {
 public:
  Impl() {
    fast_sort_boxes_.fill(nil);
    delegate_ = [[FissionOptionsDelegate alloc] init];
    delegate_->impl_ = this;

    panel_ = [[NSPanel alloc]
        initWithContentRect:NSMakeRect(0, 0, 620, 450)
                  styleMask:NSWindowStyleMaskTitled |
                            NSWindowStyleMaskClosable |
                            NSWindowStyleMaskResizable
                    backing:NSBackingStoreBuffered
                      defer:NO];
    panel_.title = @"Settings";
    panel_.releasedWhenClosed = NO;
    panel_.minSize = NSMakeSize(520, 360);
    panel_.delegate = delegate_;

    BuildUI();
  }

  ~Impl() {
    panel_.delegate = nil;
    volumes_table_.dataSource = nil;
    volumes_table_.delegate = nil;
  }

  void SetVolumeInfo(
      std::span<VolumeInformation const> system_volumes,
      std::span<VolumeInformation const> selected_volumes) {
    known_volumes_ = system_volumes;
    volume_order_ = fission::ui::OrderVolumesByKind(system_volumes);

    volume_checked_.assign(system_volumes.size(), false);
    for (std::size_t i = 0; i < system_volumes.size(); ++i) {
      if (std::ranges::find(selected_volumes, system_volumes[i]) !=
          selected_volumes.end()) {
        volume_checked_[i] = true;
      }
    }
    [volumes_table_ reloadData];
  }

  std::vector<VolumeInformation> GetCheckedVolumes() const {
    std::vector<VolumeInformation> result;
    for (std::size_t i = 0; i < known_volumes_.size(); ++i) {
      if (volume_checked_[i]) {
        result.push_back(known_volumes_[i]);
      }
    }
    return result;
  }

  void SetIndexSettings(
      fission::ui::IndexSettings const& settings,
      std::uint64_t files,
      std::uint64_t directories) {
    files_ = files;
    directories_ = directories;
    ShowIndexSettings(settings.normalised());
  }

  fission::ui::IndexSettings GetIndexSettings() const {
    fission::ui::IndexSettings s;
    s.file_size = (file_size_box_.state == NSControlStateValueOn);
    s.directory_size = (directory_size_box_.state == NSControlStateValueOn);
    s.modified_date = (modified_date_box_.state == NSControlStateValueOn);
    s.created_date = (created_date_box_.state == NSControlStateValueOn);
    s.accessed_date = (accessed_date_box_.state == NSControlStateValueOn);
    for (std::size_t i = 0; i < fast_sort_boxes_.size(); ++i) {
      s.set_fast_sort(
          fission::ui::kFastSortAttributes[i],
          fast_sort_boxes_[i].state == NSControlStateValueOn);
    }
    return s;
  }

  bool RescanRequested() const {
    return rescan_requested_;
  }

  bool ResetColumnsRequested() const {
    return reset_columns_;
  }

  void SetSizeScale(fission::ui::ByteSizeScale scale) {
    [size_scale_popup_ selectItemAtIndex:static_cast<NSInteger>(scale)];
  }

  fission::ui::ByteSizeScale GetSizeScale() const {
    return size_scale_popup_.indexOfSelectedItem ==
                   static_cast<NSInteger>(fission::ui::ByteSizeScale::LargestUnit)
               ? fission::ui::ByteSizeScale::LargestUnit
               : fission::ui::ByteSizeScale::Kibibytes;
  }

  void SetShowTrayIcon(bool show) {
    show_tray_box_.state = show ? NSControlStateValueOn : NSControlStateValueOff;
    close_to_tray_box_.enabled = show;
  }

  bool GetShowTrayIcon() const {
    return show_tray_box_.state == NSControlStateValueOn;
  }

  void SetCloseToTray(bool close_to_tray) {
    close_to_tray_box_.state =
        close_to_tray ? NSControlStateValueOn : NSControlStateValueOff;
  }

  bool GetCloseToTray() const {
    return close_to_tray_box_.state == NSControlStateValueOn;
  }

  void SetToggleHotkey(fission::ui::Hotkey const& hotkey) {
    hotkey_field_->hotkey_ = hotkey;
    [hotkey_field_ refreshDisplay];
  }

  fission::ui::Hotkey GetToggleHotkey() const {
    return hotkey_field_->hotkey_;
  }

  bool ShowModal(NSWindow* parent) {
    if (parent) {
      NSRect const p = parent.frame;
      NSRect const w = panel_.frame;
      [panel_
          setFrameOrigin:NSMakePoint(
                             p.origin.x + (p.size.width - w.size.width) * 0.5,
                             p.origin.y + (p.size.height - w.size.height) * 0.5)];
    } else {
      [panel_ center];
    }
    NSModalResponse const response = [NSApp runModalForWindow:panel_];
    [panel_ orderOut:nil];
    return response == NSModalResponseOK;
  }

  NSInteger VolumeRowCount() const {
    return static_cast<NSInteger>(volume_order_.size());
  }

  NSView* VolumeCellFor(NSTableColumn* column, NSInteger row) {
    if (row < 0 || static_cast<std::size_t>(row) >= volume_order_.size()) {
      return nil;
    }
    std::size_t const vol_idx = volume_order_[static_cast<std::size_t>(row)];
    VolumeInformation const& volume = known_volumes_[vol_idx];

    if ([column.identifier isEqualToString:@"Check"]) {
      NSButton* box = [NSButton checkboxWithTitle:@""
                                           target:volume_check_target_
                                           action:@selector(invoke:)];
      box.tag = row;
      box.state = volume_checked_[vol_idx] ? NSControlStateValueOn
                                           : NSControlStateValueOff;
      return box;
    }

    if ([column.identifier isEqualToString:@"Name"]) {
      NSTableCellView* cell = [[NSTableCellView alloc] initWithFrame:NSZeroRect];
      NSImageView* icon = [[NSImageView alloc] init];
      icon.image = VolumeIconImage(volume);
      icon.translatesAutoresizingMaskIntoConstraints = NO;
      [cell addSubview:icon];

      NSTextField* text =
          [NSTextField labelWithString:ToNSString(volume.name().string())];
      text.lineBreakMode = NSLineBreakByTruncatingTail;
      text.translatesAutoresizingMaskIntoConstraints = NO;
      [cell addSubview:text];

      [NSLayoutConstraint activateConstraints:@[
        [icon.leadingAnchor constraintEqualToAnchor:cell.leadingAnchor
                                           constant:2.0],
        [icon.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor],
        [icon.widthAnchor constraintEqualToConstant:16.0],
        [icon.heightAnchor constraintEqualToConstant:16.0],
        [text.leadingAnchor constraintEqualToAnchor:icon.trailingAnchor
                                           constant:4.0],
        [text.trailingAnchor constraintEqualToAnchor:cell.trailingAnchor
                                            constant:-2.0],
        [text.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor],
      ]];
      return cell;
    }

    NSString* value = @"";
    if ([column.identifier isEqualToString:@"Kind"]) {
      value = @(fission::ui::VolumeKindLabel(volume.kind()));
    } else if ([column.identifier isEqualToString:@"Path"]) {
      value = ToNSString(volume.mount_point().string());
    }

    NSTableCellView* cell = [[NSTableCellView alloc] initWithFrame:NSZeroRect];
    NSTextField* text = [NSTextField labelWithString:value];
    text.lineBreakMode = NSLineBreakByTruncatingTail;
    text.translatesAutoresizingMaskIntoConstraints = NO;
    [cell addSubview:text];
    [NSLayoutConstraint activateConstraints:@[
      [text.leadingAnchor constraintEqualToAnchor:cell.leadingAnchor
                                         constant:2.0],
      [text.trailingAnchor constraintEqualToAnchor:cell.trailingAnchor
                                          constant:-2.0],
      [text.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor],
    ]];
    return cell;
  }

  void OnWindowWillClose() {
    if ([NSApp modalWindow] == panel_) {
      [NSApp stopModalWithCode:NSModalResponseCancel];
    }
  }

 private:
  void BuildUI() {
    NSView* content = panel_.contentView;

    NSTabView* tab_view = [[NSTabView alloc] init];
    tab_view.translatesAutoresizingMaskIntoConstraints = NO;

    NSTabViewItem* general_tab =
        [[NSTabViewItem alloc] initWithIdentifier:@"General"];
    general_tab.label = @"General";
    general_tab.view = CreateGeneralPage();
    [tab_view addTabViewItem:general_tab];

    NSTabViewItem* volumes_tab =
        [[NSTabViewItem alloc] initWithIdentifier:@"Volumes"];
    volumes_tab.label = @"Volumes";
    volumes_tab.view = CreateVolumesPage();
    [tab_view addTabViewItem:volumes_tab];

    NSTabViewItem* indexes_tab =
        [[NSTabViewItem alloc] initWithIdentifier:@"Indexes"];
    indexes_tab.label = @"Indexes";
    indexes_tab.view = CreateIndexesPage();
    [tab_view addTabViewItem:indexes_tab];

    NSTabViewItem* view_tab = [[NSTabViewItem alloc] initWithIdentifier:@"View"];
    view_tab.label = @"View";
    view_tab.view = CreateViewPage();
    [tab_view addTabViewItem:view_tab];

    [content addSubview:tab_view];

    NSButton* cancel = [NSButton
        buttonWithTitle:@"Cancel"
                 target:actions_.Make([] {
                   [NSApp stopModalWithCode:NSModalResponseCancel];
                 })
                 action:@selector(invoke:)];
    cancel.keyEquivalent = @"\033";
    cancel.translatesAutoresizingMaskIntoConstraints = NO;
    [content addSubview:cancel];

    NSButton* ok =
        [NSButton buttonWithTitle:@"OK"
                           target:actions_.Make([] {
                             [NSApp stopModalWithCode:NSModalResponseOK];
                           })
                           action:@selector(invoke:)];
    ok.keyEquivalent = @"\r";
    ok.translatesAutoresizingMaskIntoConstraints = NO;
    [content addSubview:ok];

    [NSLayoutConstraint activateConstraints:@[
      [tab_view.topAnchor constraintEqualToAnchor:content.topAnchor
                                         constant:12.0],
      [tab_view.leadingAnchor constraintEqualToAnchor:content.leadingAnchor
                                             constant:12.0],
      [tab_view.trailingAnchor constraintEqualToAnchor:content.trailingAnchor
                                              constant:-12.0],
      [tab_view.bottomAnchor constraintEqualToAnchor:ok.topAnchor
                                            constant:-12.0],

      [ok.trailingAnchor constraintEqualToAnchor:content.trailingAnchor
                                        constant:-14.0],
      [ok.bottomAnchor constraintEqualToAnchor:content.bottomAnchor
                                      constant:-14.0],
      [ok.widthAnchor constraintEqualToConstant:80.0],

      [cancel.trailingAnchor constraintEqualToAnchor:ok.leadingAnchor
                                            constant:-8.0],
      [cancel.bottomAnchor constraintEqualToAnchor:ok.bottomAnchor],
      [cancel.widthAnchor constraintEqualToConstant:80.0],
    ]];
  }

  NSView* CreateVolumesPage() {
    NSView* page = [[NSView alloc] init];

    volume_check_target_ = actions_.Make([this](id sender) {
      auto* box = static_cast<NSButton*>(sender);
      NSInteger const row = box.tag;
      if (row >= 0 && static_cast<std::size_t>(row) < volume_order_.size()) {
        std::size_t const idx = volume_order_[static_cast<std::size_t>(row)];
        volume_checked_[idx] = (box.state == NSControlStateValueOn);
      }
    });

    NSScrollView* scroll = [[NSScrollView alloc] init];
    scroll.hasVerticalScroller = YES;
    scroll.hasHorizontalScroller = YES;
    scroll.borderType = NSBezelBorder;
    scroll.autohidesScrollers = YES;
    scroll.translatesAutoresizingMaskIntoConstraints = NO;

    volumes_table_ = [[NSTableView alloc] init];
    volumes_table_.style = NSTableViewStylePlain;
    volumes_table_.usesAlternatingRowBackgroundColors = YES;
    volumes_table_.rowHeight = 22.0;
    volumes_table_.dataSource = delegate_;
    volumes_table_.delegate = delegate_;

    NSTableColumn* check_col =
        [[NSTableColumn alloc] initWithIdentifier:@"Check"];
    check_col.title = @"";
    check_col.width = 28.0;
    check_col.minWidth = 28.0;
    check_col.maxWidth = 28.0;
    [volumes_table_ addTableColumn:check_col];

    NSTableColumn* name_col = [[NSTableColumn alloc] initWithIdentifier:@"Name"];
    name_col.title = @"Name";
    name_col.width = 180.0;
    [volumes_table_ addTableColumn:name_col];

    NSTableColumn* kind_col = [[NSTableColumn alloc] initWithIdentifier:@"Kind"];
    kind_col.title = @"Kind";
    kind_col.width = 110.0;
    [volumes_table_ addTableColumn:kind_col];

    NSTableColumn* path_col = [[NSTableColumn alloc] initWithIdentifier:@"Path"];
    path_col.title = @"Path";
    path_col.width = 240.0;
    [volumes_table_ addTableColumn:path_col];

    scroll.documentView = volumes_table_;
    [page addSubview:scroll];

    NSTextField* note = MakeWrappingLabel(
        @"Internal volumes are indexed unless you untick them. External "
         "volumes, network shares and cloud storage are only indexed if you "
         "tick them. Network shares only show changes made on this computer "
         "until they're scanned again.");
    [page addSubview:note];

    [NSLayoutConstraint activateConstraints:@[
      [scroll.topAnchor constraintEqualToAnchor:page.topAnchor constant:8.0],
      [scroll.leadingAnchor constraintEqualToAnchor:page.leadingAnchor
                                           constant:8.0],
      [scroll.trailingAnchor constraintEqualToAnchor:page.trailingAnchor
                                            constant:-8.0],
      [scroll.bottomAnchor constraintEqualToAnchor:note.topAnchor
                                          constant:-8.0],

      [note.leadingAnchor constraintEqualToAnchor:page.leadingAnchor
                                         constant:8.0],
      [note.trailingAnchor constraintEqualToAnchor:page.trailingAnchor
                                          constant:-8.0],
      [note.bottomAnchor constraintEqualToAnchor:page.bottomAnchor
                                        constant:-8.0],
    ]];

    return page;
  }

  NSView* CreateIndexesPage() {
    NSView* page = [[NSView alloc] init];

    FissionCallbackTarget* index_target = actions_.Make([this](id sender) {
      OnIndexOptionChanged(static_cast<NSButton*>(sender));
    });

    auto make_box = [&](NSString* tip) {
      NSButton* box = [NSButton checkboxWithTitle:@""
                                           target:index_target
                                           action:@selector(invoke:)];
      box.toolTip = tip;
      return box;
    };
    auto make_label = [](NSString* text, NSString* tip) {
      NSTextField* label = [NSTextField labelWithString:text];
      label.toolTip = tip;
      return label;
    };
    auto fast_sort_index = [](fsdb::RecordAttribute attribute) {
      auto const it =
          std::ranges::find(fission::ui::kFastSortAttributes, attribute);
      return static_cast<std::size_t>(
          it - fission::ui::kFastSortAttributes.begin());
    };

    NSString* name_tip =
        @"Names are always stored.\n"
         "A fast sort keeps every file and folder in name order, so that "
         "sorting by name is immediate. It uses 4 bytes per file or folder.";
    NSButton* name_store =
        [NSButton checkboxWithTitle:@"" target:nil action:nil];
    name_store.state = NSControlStateValueOn;
    name_store.enabled = NO;
    name_store.toolTip = name_tip;
    fast_sort_boxes_[fast_sort_index(fsdb::RecordAttribute::Name)] =
        make_box(name_tip);

    NSString* file_size_tip =
        @"Store the size of every file.\nUses 8 bytes per file.";
    NSString* size_sort_tip =
        @"Keep every file and folder in size order, so that sorting by size is "
         "immediate.\n"
         "Uses 4 bytes per file or folder, and needs file sizes stored: 12 "
         "bytes per file in all. Without folder sizes, folders sort before "
         "files.";
    file_size_box_ = make_box(file_size_tip);
    fast_sort_boxes_[fast_sort_index(fsdb::RecordAttribute::Size)] =
        make_box(size_sort_tip);

    NSString* dir_size_tip =
        @"Store the total size of the files below every folder.\n"
         "Uses 8 bytes per folder, and needs file sizes stored. Folder sizes "
         "are calculated from the file sizes, which takes extra time after "
         "scanning and when files change.";
    directory_size_box_ = make_box(dir_size_tip);

    NSString* mod_store_tip = StoreDateTip(@"modified");
    NSString* mod_sort_tip = FastSortDateTip(@"modified");
    modified_date_box_ = make_box(mod_store_tip);
    fast_sort_boxes_[fast_sort_index(fsdb::RecordAttribute::ModifiedDate)] =
        make_box(mod_sort_tip);

    NSString* cre_store_tip = StoreDateTip(@"created");
    NSString* cre_sort_tip = FastSortDateTip(@"created");
    created_date_box_ = make_box(cre_store_tip);
    fast_sort_boxes_[fast_sort_index(fsdb::RecordAttribute::CreatedDate)] =
        make_box(cre_sort_tip);

    NSString* acc_store_tip = StoreDateTip(@"accessed");
    NSString* acc_sort_tip = FastSortDateTip(@"accessed");
    accessed_date_box_ = make_box(acc_store_tip);
    fast_sort_boxes_[fast_sort_index(fsdb::RecordAttribute::AccessedDate)] =
        make_box(acc_sort_tip);

    NSTextField* store_hdr = [NSTextField labelWithString:@"Store"];
    store_hdr.font = [NSFont boldSystemFontOfSize:12.0];
    NSTextField* sort_hdr = [NSTextField labelWithString:@"Fast sort"];
    sort_hdr.font = [NSFont boldSystemFontOfSize:12.0];

    NSGridView* grid = [NSGridView gridViewWithViews:@[
      @[ [NSGridCell emptyContentView], store_hdr, sort_hdr ],
      @[
        make_label(@"Name", name_tip),
        name_store,
        fast_sort_boxes_[fast_sort_index(fsdb::RecordAttribute::Name)],
      ],
      @[
        make_label(@"File size", file_size_tip),
        file_size_box_,
        fast_sort_boxes_[fast_sort_index(fsdb::RecordAttribute::Size)],
      ],
      @[
        make_label(@"Folder size", dir_size_tip),
        directory_size_box_,
        [NSGridCell emptyContentView],
      ],
      @[
        make_label(@"Date modified", mod_store_tip),
        modified_date_box_,
        fast_sort_boxes_[fast_sort_index(fsdb::RecordAttribute::ModifiedDate)],
      ],
      @[
        make_label(@"Date created", cre_store_tip),
        created_date_box_,
        fast_sort_boxes_[fast_sort_index(fsdb::RecordAttribute::CreatedDate)],
      ],
      @[
        make_label(@"Date accessed", acc_store_tip),
        accessed_date_box_,
        fast_sort_boxes_[fast_sort_index(fsdb::RecordAttribute::AccessedDate)],
      ],
    ]];
    grid.rowSpacing = 8.0;
    grid.columnSpacing = 24.0;
    [grid columnAtIndex:1].xPlacement = NSGridCellPlacementCenter;
    [grid columnAtIndex:2].xPlacement = NSGridCellPlacementCenter;
    grid.translatesAutoresizingMaskIntoConstraints = NO;
    [page addSubview:grid];

    memory_estimate_label_ = [NSTextField wrappingLabelWithString:@""];
    memory_estimate_label_.font = [NSFont systemFontOfSize:12.0];
    memory_estimate_label_.translatesAutoresizingMaskIntoConstraints = NO;
    [page addSubview:memory_estimate_label_];

    NSTextField* notes = MakeWrappingLabel(
        @"Without a fast sort, results are sorted when you sort by the "
         "column, which takes longer the more results there are.\n"
         "Storing something new rescans the selected volumes. Removing "
         "things and changing fast sorts doesn't.");
    [page addSubview:notes];

    NSButton* rescan_button = [NSButton
        buttonWithTitle:@"Rescan Now"
                 target:actions_.Make([this](id sender) {
                   rescan_requested_ = true;
                   auto* btn = static_cast<NSButton*>(sender);
                   btn.title = @"Index Will Be Rescanned";
                   btn.enabled = NO;
                 })
                 action:@selector(invoke:)];
    rescan_button.toolTip =
        @"Rebuild the index from scratch for the selected volumes when you "
         "press OK.";
    rescan_button.translatesAutoresizingMaskIntoConstraints = NO;
    [page addSubview:rescan_button];

    [NSLayoutConstraint activateConstraints:@[
      [grid.topAnchor constraintEqualToAnchor:page.topAnchor constant:14.0],
      [grid.leadingAnchor constraintEqualToAnchor:page.leadingAnchor
                                         constant:14.0],

      [memory_estimate_label_.topAnchor
          constraintEqualToAnchor:grid.bottomAnchor
                         constant:16.0],
      [memory_estimate_label_.leadingAnchor
          constraintEqualToAnchor:page.leadingAnchor
                         constant:14.0],
      [memory_estimate_label_.trailingAnchor
          constraintEqualToAnchor:page.trailingAnchor
                         constant:-14.0],

      [notes.topAnchor
          constraintEqualToAnchor:memory_estimate_label_.bottomAnchor
                         constant:12.0],
      [notes.leadingAnchor constraintEqualToAnchor:page.leadingAnchor
                                          constant:14.0],
      [notes.trailingAnchor constraintEqualToAnchor:page.trailingAnchor
                                           constant:-14.0],

      [rescan_button.topAnchor constraintEqualToAnchor:notes.bottomAnchor
                                              constant:12.0],
      [rescan_button.leadingAnchor constraintEqualToAnchor:page.leadingAnchor
                                                  constant:14.0],
    ]];

    ShowIndexSettings(fission::ui::IndexSettings());
    return page;
  }

  NSView* CreateGeneralPage() {
    NSView* page = [[NSView alloc] init];

    show_tray_box_ = [NSButton
        checkboxWithTitle:@"Show menu bar icon"
                   target:actions_.Make([this](id sender) {
                     close_to_tray_box_.enabled =
                         static_cast<NSButton*>(sender).state ==
                         NSControlStateValueOn;
                   })
                   action:@selector(invoke:)];
    show_tray_box_.state = NSControlStateValueOn;
    show_tray_box_.translatesAutoresizingMaskIntoConstraints = NO;
    [page addSubview:show_tray_box_];

    close_to_tray_box_ = [NSButton
        checkboxWithTitle:@"Keep running in background when window is closed"
                   target:nil
                   action:nil];
    close_to_tray_box_.state = NSControlStateValueOn;
    close_to_tray_box_.translatesAutoresizingMaskIntoConstraints = NO;
    [page addSubview:close_to_tray_box_];

    NSTextField* hotkey_label =
        [NSTextField labelWithString:@"Toggle window hotkey:"];
    hotkey_label.translatesAutoresizingMaskIntoConstraints = NO;
    [page addSubview:hotkey_label];

    hotkey_field_ = [[FissionHotkeyField alloc] init];
    hotkey_field_.editable = NO;
    hotkey_field_.selectable = NO;
    hotkey_field_.bezeled = YES;
    hotkey_field_.bezelStyle = NSTextFieldRoundedBezel;
    hotkey_field_.alignment = NSTextAlignmentCenter;
    hotkey_field_.translatesAutoresizingMaskIntoConstraints = NO;
    [hotkey_field_ refreshDisplay];
    [page addSubview:hotkey_field_];

    NSButton* clear_button = [NSButton
        buttonWithTitle:@"Clear"
                 target:actions_.Make([this] { [hotkey_field_ clearHotkey]; })
                 action:@selector(invoke:)];
    clear_button.translatesAutoresizingMaskIntoConstraints = NO;
    [page addSubview:clear_button];

    NSTextField* hotkey_hint = MakeWrappingLabel(
        @"Click the field and press a key combination with at least one "
         "modifier (for example \u2303\u2325Space or \u2318\u21E7F). "
         "Press Escape to cancel.");
    [page addSubview:hotkey_hint];

    [NSLayoutConstraint activateConstraints:@[
      [show_tray_box_.topAnchor constraintEqualToAnchor:page.topAnchor
                                               constant:16.0],
      [show_tray_box_.leadingAnchor constraintEqualToAnchor:page.leadingAnchor
                                                   constant:14.0],

      [close_to_tray_box_.topAnchor
          constraintEqualToAnchor:show_tray_box_.bottomAnchor
                         constant:8.0],
      [close_to_tray_box_.leadingAnchor
          constraintEqualToAnchor:page.leadingAnchor
                         constant:34.0],

      [hotkey_label.topAnchor
          constraintEqualToAnchor:close_to_tray_box_.bottomAnchor
                         constant:22.0],
      [hotkey_label.leadingAnchor constraintEqualToAnchor:page.leadingAnchor
                                                 constant:14.0],

      [hotkey_field_.centerYAnchor
          constraintEqualToAnchor:hotkey_label.centerYAnchor],
      [hotkey_field_.leadingAnchor
          constraintEqualToAnchor:hotkey_label.trailingAnchor
                         constant:8.0],
      [hotkey_field_.widthAnchor constraintEqualToConstant:160.0],

      [clear_button.centerYAnchor
          constraintEqualToAnchor:hotkey_label.centerYAnchor],
      [clear_button.leadingAnchor
          constraintEqualToAnchor:hotkey_field_.trailingAnchor
                         constant:8.0],

      [hotkey_hint.topAnchor
          constraintEqualToAnchor:hotkey_field_.bottomAnchor
                         constant:8.0],
      [hotkey_hint.leadingAnchor constraintEqualToAnchor:page.leadingAnchor
                                                constant:14.0],
      [hotkey_hint.trailingAnchor constraintEqualToAnchor:page.trailingAnchor
                                                 constant:-14.0],
    ]];

    return page;
  }

  NSView* CreateViewPage() {
    NSView* page = [[NSView alloc] init];

    NSTextField* text = [NSTextField
        wrappingLabelWithString:
            @"Right-click a column heading in the results to show, hide or "
             "arrange the columns."];
    text.translatesAutoresizingMaskIntoConstraints = NO;
    [page addSubview:text];

    NSButton* reset_button = [NSButton
        buttonWithTitle:@"Reset Columns"
                 target:actions_.Make([this](id sender) {
                   reset_columns_ = true;
                   auto* btn = static_cast<NSButton*>(sender);
                   btn.title = @"Columns Will Be Reset";
                   btn.enabled = NO;
                 })
                 action:@selector(invoke:)];
    reset_button.toolTip =
        @"Show every column again, in the default order and widths, when you "
         "press OK.";
    reset_button.translatesAutoresizingMaskIntoConstraints = NO;
    [page addSubview:reset_button];

    NSTextField* size_label = [NSTextField labelWithString:@"Show sizes:"];
    size_label.translatesAutoresizingMaskIntoConstraints = NO;
    [page addSubview:size_label];

    size_scale_popup_ = [[NSPopUpButton alloc] initWithFrame:NSZeroRect
                                                   pullsDown:NO];
    [size_scale_popup_ addItemsWithTitles:@[
      @"In KiB, so that they line up",
      @"In KiB, MiB or GiB, whichever fits",
    ]];
    [size_scale_popup_
        selectItemAtIndex:static_cast<NSInteger>(
                              fission::ui::ByteSizeScale::Kibibytes)];
    size_scale_popup_.translatesAutoresizingMaskIntoConstraints = NO;
    [page addSubview:size_scale_popup_];

    [NSLayoutConstraint activateConstraints:@[
      [text.topAnchor constraintEqualToAnchor:page.topAnchor constant:14.0],
      [text.leadingAnchor constraintEqualToAnchor:page.leadingAnchor
                                         constant:14.0],
      [text.trailingAnchor constraintEqualToAnchor:page.trailingAnchor
                                          constant:-14.0],

      [reset_button.topAnchor constraintEqualToAnchor:text.bottomAnchor
                                             constant:12.0],
      [reset_button.leadingAnchor constraintEqualToAnchor:page.leadingAnchor
                                                 constant:14.0],

      [size_label.topAnchor constraintEqualToAnchor:reset_button.bottomAnchor
                                           constant:18.0],
      [size_label.leadingAnchor constraintEqualToAnchor:page.leadingAnchor
                                               constant:14.0],

      [size_scale_popup_.centerYAnchor
          constraintEqualToAnchor:size_label.centerYAnchor],
      [size_scale_popup_.leadingAnchor
          constraintEqualToAnchor:size_label.trailingAnchor
                         constant:8.0],
    ]];

    return page;
  }

  void ShowIndexSettings(fission::ui::IndexSettings const& settings) {
    file_size_box_.state =
        settings.file_size ? NSControlStateValueOn : NSControlStateValueOff;
    directory_size_box_.state =
        settings.directory_size ? NSControlStateValueOn : NSControlStateValueOff;
    modified_date_box_.state =
        settings.modified_date ? NSControlStateValueOn : NSControlStateValueOff;
    created_date_box_.state =
        settings.created_date ? NSControlStateValueOn : NSControlStateValueOff;
    accessed_date_box_.state =
        settings.accessed_date ? NSControlStateValueOn : NSControlStateValueOff;
    for (std::size_t i = 0; i < fast_sort_boxes_.size(); ++i) {
      fast_sort_boxes_[i].state =
          settings.fast_sorts(fission::ui::kFastSortAttributes[i])
              ? NSControlStateValueOn
              : NSControlStateValueOff;
    }
    UpdateMemoryEstimate();
  }

  void OnIndexOptionChanged(NSButton* sender) {
    auto s = GetIndexSettings();
    if (sender.state != NSControlStateValueOn) {
      if (sender == file_size_box_) {
        s.directory_size = false;
        s.fast_size_sort = false;
      } else if (sender == modified_date_box_) {
        s.fast_modified_sort = false;
      } else if (sender == created_date_box_) {
        s.fast_created_sort = false;
      } else if (sender == accessed_date_box_) {
        s.fast_accessed_sort = false;
      }
    }
    ShowIndexSettings(s.normalised());
  }

  void UpdateMemoryEstimate() {
    memory_estimate_label_.stringValue = ToNSString(
        fission::ui::FormatIndexMemoryEstimate(
            GetIndexSettings(), files_, directories_));
  }

  fission::macos::ActionRegistry actions_;
  FissionOptionsDelegate* delegate_ = nil;
  NSPanel* panel_ = nil;

  // Volumes tab
  NSTableView* volumes_table_ = nil;
  FissionCallbackTarget* volume_check_target_ = nil;
  std::span<VolumeInformation const> known_volumes_;
  std::vector<std::size_t> volume_order_;
  std::vector<bool> volume_checked_;

  // Indexes tab
  NSButton* file_size_box_ = nil;
  NSButton* directory_size_box_ = nil;
  NSButton* modified_date_box_ = nil;
  NSButton* created_date_box_ = nil;
  NSButton* accessed_date_box_ = nil;
  std::array<NSButton*, fission::ui::kFastSortAttributes.size()>
      fast_sort_boxes_{};
  NSTextField* memory_estimate_label_ = nil;
  std::uint64_t files_ = 0;
  std::uint64_t directories_ = 0;

  // General tab
  NSButton* show_tray_box_ = nil;
  NSButton* close_to_tray_box_ = nil;
  FissionHotkeyField* hotkey_field_ = nil;

  // View tab
  bool rescan_requested_ = false;
  bool reset_columns_ = false;
  NSPopUpButton* size_scale_popup_ = nil;
};

@implementation FissionOptionsDelegate
- (NSInteger)numberOfRowsInTableView:(NSTableView*)tableView {
  (void)tableView;
  return impl_->VolumeRowCount();
}
- (NSView*)tableView:(NSTableView*)tableView
    viewForTableColumn:(NSTableColumn*)tableColumn
                   row:(NSInteger)row {
  (void)tableView;
  return impl_->VolumeCellFor(tableColumn, row);
}
- (void)windowWillClose:(NSNotification*)notification {
  (void)notification;
  impl_->OnWindowWillClose();
}
@end

// ----------------------------------------------------------------------------
// OptionsDialog public C++ API
// ----------------------------------------------------------------------------

OptionsDialog::OptionsDialog() : impl_(std::make_unique<Impl>()) {
}

OptionsDialog::~OptionsDialog() = default;

void OptionsDialog::SetVolumeInfo(
    std::span<VolumeInformation const> system_volumes,
    std::span<VolumeInformation const> selected_volumes) {
  impl_->SetVolumeInfo(system_volumes, selected_volumes);
}

std::vector<VolumeInformation> OptionsDialog::GetCheckedVolumes() const {
  return impl_->GetCheckedVolumes();
}

void OptionsDialog::SetIndexSettings(
    fission::ui::IndexSettings const& settings,
    std::uint64_t files,
    std::uint64_t directories) {
  impl_->SetIndexSettings(settings, files, directories);
}

fission::ui::IndexSettings OptionsDialog::GetIndexSettings() const {
  return impl_->GetIndexSettings();
}

bool OptionsDialog::RescanRequested() const {
  return impl_->RescanRequested();
}

bool OptionsDialog::ResetColumnsRequested() const {
  return impl_->ResetColumnsRequested();
}

void OptionsDialog::SetSizeScale(fission::ui::ByteSizeScale scale) {
  impl_->SetSizeScale(scale);
}

fission::ui::ByteSizeScale OptionsDialog::GetSizeScale() const {
  return impl_->GetSizeScale();
}

void OptionsDialog::SetShowTrayIcon(bool show) {
  impl_->SetShowTrayIcon(show);
}

bool OptionsDialog::GetShowTrayIcon() const {
  return impl_->GetShowTrayIcon();
}

void OptionsDialog::SetCloseToTray(bool close_to_tray) {
  impl_->SetCloseToTray(close_to_tray);
}

bool OptionsDialog::GetCloseToTray() const {
  return impl_->GetCloseToTray();
}

void OptionsDialog::SetToggleHotkey(fission::ui::Hotkey const& hotkey) {
  impl_->SetToggleHotkey(hotkey);
}

fission::ui::Hotkey OptionsDialog::GetToggleHotkey() const {
  return impl_->GetToggleHotkey();
}

bool OptionsDialog::ShowModal(void* parent_window) {
  return impl_->ShowModal((__bridge NSWindow*)parent_window);
}
