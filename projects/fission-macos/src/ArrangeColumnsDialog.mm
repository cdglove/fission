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
#include "ArrangeColumnsDialog.hpp"

#import <Cocoa/Cocoa.h>

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

#include "CallbackTarget.hpp"
#include "fission/ui/RecordListState.hpp"

namespace {

NSString* ColumnTitleNS(fsdb::RecordAttribute attribute) {
  return @(fission::ui::ColumnTitle(attribute));
}

class ArrangeColumnsImpl;

} // namespace

@interface FissionArrangeDelegate
    : NSObject <NSTableViewDataSource, NSTableViewDelegate, NSWindowDelegate> {
 @public
  ArrangeColumnsImpl* impl_;
}
@end

namespace {

class ArrangeColumnsImpl {
 public:
  explicit ArrangeColumnsImpl(fission::ui::RecordListLayout const& layout)
      : columns_(layout.columns()) {
    delegate_ = [[FissionArrangeDelegate alloc] init];
    delegate_->impl_ = this;

    panel_ = [[NSPanel alloc]
        initWithContentRect:NSMakeRect(0, 0, 360, 280)
                  styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
                    backing:NSBackingStoreBuffered
                      defer:NO];
    panel_.title = @"Arrange Columns";
    panel_.releasedWhenClosed = NO;
    panel_.delegate = delegate_;

    BuildUI();
  }

  ~ArrangeColumnsImpl() {
    delegate_->impl_ = nullptr;
    panel_.delegate = nil;
    table_view_.dataSource = nil;
    table_view_.delegate = nil;
  }

  std::optional<fission::ui::RecordListLayout> RunModal(NSWindow* parent) {
    if (parent) {
      NSRect const p = parent.frame;
      NSRect const w = panel_.frame;
      [panel_ setFrameOrigin:NSMakePoint(
                                 p.origin.x + (p.size.width - w.size.width) * 0.5,
                                 p.origin.y + (p.size.height - w.size.height) * 0.5)];
    } else {
      [panel_ center];
    }
    NSModalResponse const response = [NSApp runModalForWindow:panel_];
    [panel_ orderOut:nil];
    if (response == NSModalResponseOK) {
      return fission::ui::RecordListLayout(columns_);
    }
    return std::nullopt;
  }

  NSInteger RowCount() const {
    return static_cast<NSInteger>(columns_.size());
  }

  NSView* CellForRow(NSInteger row) {
    if (row < 0 || static_cast<std::size_t>(row) >= columns_.size()) {
      return nil;
    }
    auto const& col = columns_[static_cast<std::size_t>(row)];
    NSButton* checkbox =
        [NSButton checkboxWithTitle:ColumnTitleNS(col.attribute)
                             target:toggle_target_
                             action:@selector(invoke:)];
    checkbox.tag = row;
    checkbox.state =
        col.visible ? NSControlStateValueOn : NSControlStateValueOff;
    return checkbox;
  }

  void UpdateMoveButtons() {
    NSInteger const row = table_view_.selectedRow;
    move_up_.enabled = (row > 0);
    move_down_.enabled =
        (row >= 0 && static_cast<std::size_t>(row + 1) < columns_.size());
  }

  void OnWindowWillClose() {
    if ([NSApp modalWindow] == panel_) {
      [NSApp stopModalWithCode:NSModalResponseCancel];
    }
  }

 private:
  void BuildUI() {
    NSView* content = panel_.contentView;

    toggle_target_ = actions_.Make([this](id sender) {
      OnToggleCheckbox(static_cast<NSButton*>(sender));
    });

    NSTextField* prompt = [NSTextField
        labelWithString:@"Choose the columns to show, and their order:"];
    prompt.translatesAutoresizingMaskIntoConstraints = NO;
    [content addSubview:prompt];

    NSScrollView* scroll = [[NSScrollView alloc] init];
    scroll.hasVerticalScroller = YES;
    scroll.borderType = NSBezelBorder;
    scroll.translatesAutoresizingMaskIntoConstraints = NO;

    table_view_ = [[NSTableView alloc] init];
    table_view_.headerView = nil;
    table_view_.rowHeight = 22.0;
    table_view_.allowsMultipleSelection = NO;
    table_view_.allowsEmptySelection = NO;
    table_view_.dataSource = delegate_;
    table_view_.delegate = delegate_;

    NSTableColumn* col = [[NSTableColumn alloc] initWithIdentifier:@"Column"];
    col.width = 210.0;
    [table_view_ addTableColumn:col];
    scroll.documentView = table_view_;
    [content addSubview:scroll];

    move_up_ = [NSButton buttonWithTitle:@"Move Up"
                                  target:actions_.Make([this] { MoveRow(-1); })
                                  action:@selector(invoke:)];
    move_up_.translatesAutoresizingMaskIntoConstraints = NO;
    [content addSubview:move_up_];

    move_down_ =
        [NSButton buttonWithTitle:@"Move Down"
                           target:actions_.Make([this] { MoveRow(+1); })
                           action:@selector(invoke:)];
    move_down_.translatesAutoresizingMaskIntoConstraints = NO;
    [content addSubview:move_down_];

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
      [prompt.topAnchor constraintEqualToAnchor:content.topAnchor constant:14.0],
      [prompt.leadingAnchor constraintEqualToAnchor:content.leadingAnchor
                                           constant:14.0],
      [prompt.trailingAnchor constraintEqualToAnchor:content.trailingAnchor
                                            constant:-14.0],

      [scroll.topAnchor constraintEqualToAnchor:prompt.bottomAnchor
                                       constant:10.0],
      [scroll.leadingAnchor constraintEqualToAnchor:content.leadingAnchor
                                           constant:14.0],
      [scroll.bottomAnchor constraintEqualToAnchor:ok.topAnchor constant:-14.0],

      [move_up_.topAnchor constraintEqualToAnchor:scroll.topAnchor],
      [move_up_.leadingAnchor constraintEqualToAnchor:scroll.trailingAnchor
                                             constant:10.0],
      [move_up_.trailingAnchor constraintEqualToAnchor:content.trailingAnchor
                                              constant:-14.0],
      [move_up_.widthAnchor constraintEqualToConstant:96.0],

      [move_down_.topAnchor constraintEqualToAnchor:move_up_.bottomAnchor
                                           constant:8.0],
      [move_down_.leadingAnchor constraintEqualToAnchor:move_up_.leadingAnchor],
      [move_down_.trailingAnchor
          constraintEqualToAnchor:move_up_.trailingAnchor],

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

    if (!columns_.empty()) {
      [table_view_ selectRowIndexes:[NSIndexSet indexSetWithIndex:0]
               byExtendingSelection:NO];
    }
    UpdateMoveButtons();
  }

  void MoveRow(NSInteger delta) {
    NSInteger const row = table_view_.selectedRow;
    NSInteger const target = row + delta;
    if (row < 0 || target < 0 ||
        static_cast<std::size_t>(row) >= columns_.size() ||
        static_cast<std::size_t>(target) >= columns_.size()) {
      return;
    }
    std::swap(
        columns_[static_cast<std::size_t>(row)],
        columns_[static_cast<std::size_t>(target)]);
    [table_view_ reloadData];
    [table_view_ selectRowIndexes:[NSIndexSet indexSetWithIndex:target]
             byExtendingSelection:NO];
    UpdateMoveButtons();
  }

  void OnToggleCheckbox(NSButton* sender) {
    NSInteger const row = sender.tag;
    if (row < 0 || static_cast<std::size_t>(row) >= columns_.size()) {
      return;
    }
    bool const checked = (sender.state == NSControlStateValueOn);
    if (!checked) {
      auto const visible_count = std::ranges::count_if(
          columns_, [](auto const& c) { return c.visible; });
      if (visible_count <= 1) {
        sender.state = NSControlStateValueOn;
        return;
      }
    }
    columns_[static_cast<std::size_t>(row)].visible = checked;
  }

  std::vector<fission::ui::RecordListColumn> columns_;
  fission::macos::ActionRegistry actions_;
  FissionCallbackTarget* toggle_target_ = nil;
  FissionArrangeDelegate* delegate_ = nil;
  NSPanel* panel_ = nil;
  NSTableView* table_view_ = nil;
  NSButton* move_up_ = nil;
  NSButton* move_down_ = nil;
};

} // namespace

@implementation FissionArrangeDelegate
- (NSInteger)numberOfRowsInTableView:(NSTableView*)tableView {
  (void)tableView;
  return impl_->RowCount();
}
- (NSView*)tableView:(NSTableView*)tableView
    viewForTableColumn:(NSTableColumn*)tableColumn
                   row:(NSInteger)row {
  (void)tableView;
  (void)tableColumn;
  return impl_->CellForRow(row);
}
- (void)tableViewSelectionDidChange:(NSNotification*)notification {
  (void)notification;
  impl_->UpdateMoveButtons();
}
- (void)windowWillClose:(NSNotification*)notification {
  (void)notification;
  impl_->OnWindowWillClose();
}
@end

std::optional<fission::ui::RecordListLayout> ShowArrangeColumnsDialog(
    void* parent_window,
    fission::ui::RecordListLayout const& current) {
  ArrangeColumnsImpl dialog(current);
  return dialog.RunModal((__bridge NSWindow*)parent_window);
}
