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
#include "MainWindow.hpp"

#import <Cocoa/Cocoa.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include <boost/filesystem/operations.hpp>
#include <boost/system/error_code.hpp>

#include "CallbackTarget.hpp"
#include "GlobalHotkey.hpp"
#include "OptionsDialog.hpp"
#include "RecordListView.hpp"
#include "absl/log/log.h"
#include "fission/ui/AppSettings.hpp"
#include "fission/ui/DatabaseOperator.hpp"
#include "fission/ui/LogWindowSink.hpp"
#include "fission/ui/ProcessMemory.hpp"
#include "fission/ui/SessionLog.hpp"
#include "fission/ui/StatusFormatting.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/SynchronisedDatabase.hpp"

namespace {

using fission::macos::ToNSString;

constexpr NSTimeInterval kMemoryUpdateIntervalSec = 2.0;

NSTextField* MakeStatusLabel(NSTextAlignment alignment) {
  NSTextField* label = [NSTextField labelWithString:@""];
  label.font = [NSFont systemFontOfSize:11.0];
  label.textColor = [NSColor secondaryLabelColor];
  label.alignment = alignment;
  label.lineBreakMode = NSLineBreakByTruncatingTail;
  label.translatesAutoresizingMaskIntoConstraints = NO;
  [label setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
                                  forOrientation:
                                      NSLayoutConstraintOrientationHorizontal];
  return label;
}

NSBox* MakeVerticalDivider() {
  NSBox* divider = [[NSBox alloc] init];
  divider.boxType = NSBoxSeparator;
  divider.translatesAutoresizingMaskIntoConstraints = NO;
  [divider.widthAnchor constraintEqualToConstant:1.0].active = YES;
  return divider;
}

} // namespace

@interface FissionMainWindowDelegate
    : NSObject <NSSearchFieldDelegate, NSSplitViewDelegate, NSWindowDelegate> {
 @public
  MainWindow::Impl* impl_;
}
@end

class MainWindow::Impl {
 public:
  explicit Impl(MainWindow* owner)
      : settings_(fission::ui::AppSettings::Load()) {
    filter_options_.files = true;
    filter_options_.directories = true;
    filter_options_.paths = true;
    filter_options_.case_sensitive = false;
    filter_options_.regex = false;

    delegate_ = [[FissionMainWindowDelegate alloc] init];
    delegate_->impl_ = this;

    window_ = [[NSWindow alloc]
        initWithContentRect:NSMakeRect(0, 0, 960, 540)
                  styleMask:NSWindowStyleMaskTitled |
                            NSWindowStyleMaskClosable |
                            NSWindowStyleMaskMiniaturizable |
                            NSWindowStyleMaskResizable
                    backing:NSBackingStoreBuffered
                      defer:NO];
    window_.title = @"Fission";
    window_.releasedWhenClosed = NO;
    window_.minSize = NSMakeSize(640, 360);
    window_.delegate = delegate_;

    BuildUI();

    db_operator_ = DatabaseOperator::create();
    session_ = std::make_unique<FissionSession>(
        owner, db_operator_.get(), fission::ui::DefaultDatabasePath());

    record_list_->SetDatabaseOperator(db_operator_.get());
    record_list_->SetColumnLayout(settings_.columns);
    record_list_->SetSizeScale(settings_.size_scale);
    record_list_->ShowSortIndicatorFor(
        session_->GetSortColumn(), session_->IsSortAscending());

    record_list_->SetColumnClickHandler([this](fsdb::RecordAttribute attr) {
      if (session_) {
        session_->SortBy(attr);
      }
    });
    record_list_->SetColumnLayoutChangedHandler([this] {
      settings_.columns = record_list_->GetColumnLayout();
      settings_.Save();
    });
    record_list_->SetSelectionChangedHandler([this] {
      UpdateStatusSelection();
    });

    __weak NSTextView* weak_tv = log_text_view_;
    __weak NSView* weak_scroll = log_scroll_view_;
    log_sink_ = std::make_unique<fission::ui::LogWindowSink>(
        [weak_tv, weak_scroll](std::string const& line) {
          NSString* text = ToNSString(line);
          if (text.length == 0) {
            return;
          }
          dispatch_async(dispatch_get_main_queue(), ^{
            NSTextView* tv = weak_tv;
            NSView* container = weak_scroll;
            if (!tv) {
              return;
            }
            NSDictionary<NSAttributedStringKey, id>* attrs = @{
              NSFontAttributeName : [NSFont monospacedSystemFontOfSize:11.0
                                                                weight:NSFontWeightRegular],
              NSForegroundColorAttributeName : [NSColor textColor],
            };
            [tv.textStorage
                appendAttributedString:[[NSAttributedString alloc]
                                           initWithString:text
                                               attributes:attrs]];
            if (container && !container.hidden) {
              [tv scrollRangeToVisible:NSMakeRange(tv.string.length, 0)];
            }
          });
        });

    session_->SetFilterOptions(filter_options_);
    if (settings_.mount_points) {
      session_->SetPreferredMountPoints(*settings_.mount_points);
    }
    session_->SetIndexSettings(settings_.index);

    if (!settings_.window_frame.empty()) {
      [window_ setFrameFromString:ToNSString(settings_.window_frame)];
    } else {
      [window_ center];
    }

    UpdateStatusOperation("Idle");
    UpdateStatusSearchOptions();
    UpdateStatusObjects();
    UpdateStatusSelection();
    UpdateStatusSearchTime();
    UpdateStatusMemory();

    memory_timer_ = [NSTimer
        scheduledTimerWithTimeInterval:kMemoryUpdateIntervalSec
                                target:actions_.Make([this] {
                                  UpdateStatusMemory();
                                })
                              selector:@selector(invoke:)
                              userInfo:nil
                               repeats:YES];

    [window_ makeFirstResponder:search_field_];

    ApplyTrayAndHotkeySettings();

    auto alive_flag = alive_;
    dispatch_async(dispatch_get_main_queue(), ^{
      if (alive_flag->load(std::memory_order_acquire) && !shut_down_ &&
          session_) {
        session_->Start();
      }
    });
  }

  ~Impl() {
    try {
      Shutdown();
    } catch (std::exception const& ex) {
      LOG(ERROR) << "Exception during shutdown: " << ex.what();
    } catch (...) {
      LOG(ERROR) << "Unknown exception during shutdown";
    }
  }

  void Show() {
    [window_ makeKeyAndOrderFront:nil];
  }

  void ShowAndActivate() {
    if (shut_down_) {
      return;
    }
    [NSApp unhide:nil];
    [NSApp activateIgnoringOtherApps:YES];
    if (window_.isMiniaturized) {
      [window_ deminiaturize:nil];
    }
    [window_ makeKeyAndOrderFront:nil];
    [window_ makeFirstResponder:search_field_];
    if (NSText* editor = [window_ fieldEditor:NO forObject:search_field_]) {
      [editor selectAll:nil];
    }
  }

  void ToggleVisible() {
    if (shut_down_) {
      return;
    }
    if (window_.isVisible && [NSApp isActive] && window_.isKeyWindow) {
      [window_ orderOut:nil];
      [NSApp hide:nil];
    } else {
      ShowAndActivate();
    }
  }

  bool ShouldCloseToTray() const {
    return settings_.show_tray_icon && settings_.close_to_tray;
  }

  bool OnWindowShouldClose() {
    if (ShouldCloseToTray()) {
      [window_ orderOut:nil];
      return false;
    }
    return true;
  }

  void Shutdown() {
    if (shut_down_) {
      return;
    }
    shut_down_ = true;
    alive_->store(false, std::memory_order_release);

    global_hotkey_.Unregister();
    RemoveStatusItem();

    [memory_timer_ invalidate];
    memory_timer_ = nil;
    [poll_timer_ invalidate];
    poll_timer_ = nil;
    poll_timer_callback_ = nullptr;

    if (record_list_) {
      settings_.columns = record_list_->GetColumnLayout();
    }
    if (window_) {
      settings_.window_frame = window_.stringWithSavedFrame.UTF8String;
      window_.delegate = nil;
    }
    search_field_.delegate = nil;
    split_view_.delegate = nil;
    settings_.Save();

    log_sink_.reset();
    if (record_list_) {
      record_list_->Shutdown();
    }
    if (session_) {
      session_->Shutdown();
      session_->SaveChanges();
      session_.reset();
    }
    db_operator_.reset();
  }

  void ShowSettings() {
    if (!session_) {
      return;
    }
    OptionsDialog options;
    options.SetVolumeInfo(
        session_->GetSystemVolumes(), session_->GetSelectedVolumes());
    {
      auto const db = session_->GetDatabase().reader();
      options.SetIndexSettings(
          session_->GetIndexSettings(),
          db->file_count(),
          db->directory_count());
    }
    options.SetSizeScale(settings_.size_scale);
    options.SetShowTrayIcon(settings_.show_tray_icon);
    options.SetCloseToTray(settings_.close_to_tray);
    options.SetToggleHotkey(settings_.toggle_hotkey);

    if (options.ShowModal((__bridge void*)window_)) {
      session_->SetSelectedVolumes(options.GetCheckedVolumes());
      session_->SetIndexSettings(options.GetIndexSettings());
      if (options.RescanRequested()) {
        session_->Rescan();
      }

      if (options.ResetColumnsRequested()) {
        settings_.columns = fission::ui::RecordListLayout();
        record_list_->SetColumnLayout(settings_.columns);
      }
      settings_.size_scale = options.GetSizeScale();
      record_list_->SetSizeScale(settings_.size_scale);

      settings_.show_tray_icon = options.GetShowTrayIcon();
      settings_.close_to_tray = options.GetCloseToTray();
      settings_.toggle_hotkey = options.GetToggleHotkey();
      ApplyTrayAndHotkeySettings();

      settings_.mount_points = session_->GetSelectedMountPoints();
      settings_.index = session_->GetIndexSettings();
      settings_.Save();
    }
  }

  bool ToggleLogWindow() {
    bool const show = log_scroll_view_.hidden;
    log_scroll_view_.hidden = !show;
    [split_view_ adjustSubviews];
    if (show) {
      [log_text_view_
          scrollRangeToVisible:NSMakeRange(log_text_view_.string.length, 0)];
    }
    return show;
  }

  void OpenLogFolder() {
    OpenLogDirectory(fission::ui::LogDirectory(), "Log folder");
  }

  void OpenDaemonLogFolder() {
    OpenLogDirectory(fission::ui::DaemonLogDirectory(), "Daemon log folder");
  }

  void OpenLogDirectory(
      boost::filesystem::path const& dir,
      std::string_view label) {
    if (dir.empty()) {
      ShowErrorAlert("Could not determine " + std::string(label) + ".");
      return;
    }
    boost::system::error_code ec;
    if (!boost::filesystem::is_directory(dir, ec)) {
      ShowErrorAlert(std::string(label) + " does not exist:\n" + dir.string());
      return;
    }
    [[NSWorkspace sharedWorkspace]
        openURL:[NSURL fileURLWithPath:ToNSString(dir.string())
                           isDirectory:YES]];
  }

  bool ToggleFilterOption(bool DatabaseOperator::FilterOptions::* field) {
    filter_options_.*field = !(filter_options_.*field);
    if (session_) {
      session_->SetFilterOptions(filter_options_);
    }
    UpdateStatusSearchOptions();
    return filter_options_.*field;
  }

  // FissionSessionProvider integration
  void Post(std::function<void()> f) {
    auto alive_flag = alive_;
    auto fn = std::make_shared<std::function<void()>>(std::move(f));
    dispatch_async(dispatch_get_main_queue(), ^{
      if (!alive_flag->load(std::memory_order_acquire)) {
        return;
      }
      (*fn)();
    });
  }

  void UpdateStatusOperation(std::string_view op) {
    status_operation_.stringValue = op.empty() ? @"Idle" : ToNSString(op);
  }

  void ShowErrorAlert(std::string_view message) {
    NSAlert* alert = [[NSAlert alloc] init];
    alert.alertStyle = NSAlertStyleWarning;
    alert.messageText = @"Fission";
    alert.informativeText = ToNSString(message);
    [alert addButtonWithTitle:@"OK"];
    [alert runModal];
  }

  void HandleViewUpdated() {
    if (!session_) {
      return;
    }
    bool const sort_changed = record_list_->ShowSortIndicatorFor(
        session_->GetSortColumn(), session_->IsSortAscending());
    record_list_->HandleDataViewUpdated(
        session_->GetDatabase(),
        session_->GetView(),
        session_->IsSortAscending(),
        sort_changed ? RecordListView::ScrollTo::Start
                     : RecordListView::ScrollTo::SameRecord);
    UpdateStatusObjects();
    UpdateStatusSelection();
    UpdateStatusSearchTime();
  }

  void HandleViewChanged(fsdb::ViewChanges const& changes) {
    record_list_->HandleViewChanged(changes);
    UpdateStatusObjects();
    UpdateStatusSelection();
  }

  void ScheduleTimer(
      std::chrono::milliseconds delay,
      std::function<void()> callback) {
    [poll_timer_ invalidate];
    poll_timer_callback_ = std::move(callback);
    if (!poll_timer_target_) {
      poll_timer_target_ = actions_.Make([this] {
        poll_timer_ = nil;
        if (poll_timer_callback_) {
          auto cb = std::move(poll_timer_callback_);
          poll_timer_callback_ = nullptr;
          cb();
        }
      });
    }
    NSTimeInterval const seconds = static_cast<double>(delay.count()) / 1000.0;
    poll_timer_ = [NSTimer scheduledTimerWithTimeInterval:seconds
                                                   target:poll_timer_target_
                                                 selector:@selector(invoke:)
                                                 userInfo:nil
                                                  repeats:NO];
  }

  void CancelTimer() {
    [poll_timer_ invalidate];
    poll_timer_ = nil;
    poll_timer_callback_ = nullptr;
  }

  // Delegate callbacks
  void OnControlTextDidChange(id object) {
    if (object == search_field_ && session_) {
      session_->SetSearchTerm(search_field_.stringValue.UTF8String);
    }
  }

  bool CanCollapseSplitSubview(NSView* subview) const {
    return subview == log_scroll_view_;
  }

 private:
  void BuildUI() {
    NSView* content = window_.contentView;

    search_field_ = [[NSSearchField alloc] init];
    search_field_.placeholderString = @"Search files and folders";
    search_field_.delegate = delegate_;
    search_field_.sendsSearchStringImmediately = YES;
    search_field_.sendsWholeSearchString = NO;
    search_field_.translatesAutoresizingMaskIntoConstraints = NO;
    [content addSubview:search_field_];

    split_view_ = [[NSSplitView alloc] init];
    split_view_.vertical = NO;
    split_view_.dividerStyle = NSSplitViewDividerStyleThin;
    split_view_.delegate = delegate_;
    split_view_.translatesAutoresizingMaskIntoConstraints = NO;

    record_list_ = std::make_unique<RecordListView>();
    auto* record_view = (__bridge NSView*)record_list_->NativeView();
    [split_view_ addArrangedSubview:record_view];

    log_scroll_view_ = [[NSScrollView alloc] init];
    log_scroll_view_.hasVerticalScroller = YES;
    log_scroll_view_.hasHorizontalScroller = NO;
    log_scroll_view_.borderType = NSBezelBorder;
    log_scroll_view_.autohidesScrollers = YES;

    log_text_view_ =
        [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 400, 100)];
    log_text_view_.editable = NO;
    log_text_view_.selectable = YES;
    log_text_view_.richText = NO;
    log_text_view_.font =
        [NSFont monospacedSystemFontOfSize:11.0 weight:NSFontWeightRegular];
    log_text_view_.autoresizingMask = NSViewWidthSizable;
    log_text_view_.verticallyResizable = YES;
    log_text_view_.horizontallyResizable = NO;
    log_text_view_.textContainer.widthTracksTextView = YES;
    log_scroll_view_.documentView = log_text_view_;
    [split_view_ addArrangedSubview:log_scroll_view_];

    [content addSubview:split_view_];

    status_bar_ = [[NSView alloc] init];
    status_bar_.translatesAutoresizingMaskIntoConstraints = NO;
    [content addSubview:status_bar_];

    NSBox* top_border = [[NSBox alloc] init];
    top_border.boxType = NSBoxSeparator;
    top_border.translatesAutoresizingMaskIntoConstraints = NO;
    [status_bar_ addSubview:top_border];

    status_operation_ = MakeStatusLabel(NSTextAlignmentLeft);
    status_selection_ = MakeStatusLabel(NSTextAlignmentLeft);
    status_objects_ = MakeStatusLabel(NSTextAlignmentLeft);
    status_search_time_ = MakeStatusLabel(NSTextAlignmentRight);
    status_options_ = MakeStatusLabel(NSTextAlignmentCenter);
    status_options_.font =
        [NSFont monospacedSystemFontOfSize:11.0 weight:NSFontWeightRegular];
    status_memory_ = MakeStatusLabel(NSTextAlignmentRight);

    NSStackView* status_stack = [NSStackView stackViewWithViews:@[
      status_operation_,
      MakeVerticalDivider(),
      status_selection_,
      MakeVerticalDivider(),
      status_objects_,
      MakeVerticalDivider(),
      status_search_time_,
      MakeVerticalDivider(),
      status_options_,
      MakeVerticalDivider(),
      status_memory_,
    ]];
    status_stack.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    status_stack.alignment = NSLayoutAttributeCenterY;
    status_stack.spacing = 6.0;
    status_stack.translatesAutoresizingMaskIntoConstraints = NO;
    [status_bar_ addSubview:status_stack];

    [status_operation_
        setContentHuggingPriority:NSLayoutPriorityDefaultLow - 1
                   forOrientation:NSLayoutConstraintOrientationHorizontal];

    [NSLayoutConstraint activateConstraints:@[
      [search_field_.topAnchor constraintEqualToAnchor:content.topAnchor
                                              constant:6.0],
      [search_field_.leadingAnchor constraintEqualToAnchor:content.leadingAnchor
                                                  constant:8.0],
      [search_field_.trailingAnchor
          constraintEqualToAnchor:content.trailingAnchor
                         constant:-8.0],

      [split_view_.topAnchor constraintEqualToAnchor:search_field_.bottomAnchor
                                            constant:6.0],
      [split_view_.leadingAnchor constraintEqualToAnchor:content.leadingAnchor],
      [split_view_.trailingAnchor
          constraintEqualToAnchor:content.trailingAnchor],
      [split_view_.bottomAnchor constraintEqualToAnchor:status_bar_.topAnchor],

      [status_bar_.leadingAnchor constraintEqualToAnchor:content.leadingAnchor],
      [status_bar_.trailingAnchor
          constraintEqualToAnchor:content.trailingAnchor],
      [status_bar_.bottomAnchor constraintEqualToAnchor:content.bottomAnchor],
      [status_bar_.heightAnchor constraintEqualToConstant:24.0],

      [top_border.topAnchor constraintEqualToAnchor:status_bar_.topAnchor],
      [top_border.leadingAnchor
          constraintEqualToAnchor:status_bar_.leadingAnchor],
      [top_border.trailingAnchor
          constraintEqualToAnchor:status_bar_.trailingAnchor],

      [status_stack.leadingAnchor
          constraintEqualToAnchor:status_bar_.leadingAnchor
                         constant:8.0],
      [status_stack.trailingAnchor
          constraintEqualToAnchor:status_bar_.trailingAnchor
                         constant:-8.0],
      [status_stack.centerYAnchor
          constraintEqualToAnchor:status_bar_.centerYAnchor],

      [status_selection_.widthAnchor
          constraintGreaterThanOrEqualToConstant:170.0],
      [status_objects_.widthAnchor
          constraintGreaterThanOrEqualToConstant:150.0],
      [status_search_time_.widthAnchor constraintEqualToConstant:58.0],
      [status_options_.widthAnchor constraintEqualToConstant:80.0],
      [status_memory_.widthAnchor constraintGreaterThanOrEqualToConstant:160.0],
    ]];

    [split_view_ setHoldingPriority:NSLayoutPriorityDefaultLow
                  forSubviewAtIndex:0];
    [split_view_ setHoldingPriority:NSLayoutPriorityDefaultHigh
                  forSubviewAtIndex:1];
    NSSplitView* sv = split_view_;
    dispatch_async(dispatch_get_main_queue(), ^{
      CGFloat const height = sv.bounds.size.height;
      if (height > 120.0) {
        [sv setPosition:height * 0.80 ofDividerAtIndex:0];
      }
    });
  }

  void UpdateStatusSearchOptions() {
    auto const options =
        session_ ? session_->GetFilterOptions() : filter_options_;
    status_options_.stringValue =
        ToNSString(fission::ui::FormatSearchOptions(options));
  }

  void UpdateStatusObjects() {
    if (!session_) {
      return;
    }
    std::size_t filtered_count = 0;
    std::size_t total_count = 0;
    {
      auto const db = session_->GetDatabase().reader();
      total_count = db->file_count() + db->directory_count();
      filtered_count = session_->GetView().get(db).size();
    }
    status_objects_.stringValue =
        ToNSString(fission::ui::FormatObjectCount(filtered_count, total_count));
  }

  void UpdateStatusSelection() {
    status_selection_.stringValue = ToNSString(
        fission::ui::FormatSelectionStats(record_list_->GetSelectionStats()));
  }

  void UpdateStatusSearchTime() {
    status_search_time_.stringValue = ToNSString(
        fission::ui::FormatSearchDuration(
            session_ ? session_->GetLastSearchDuration() : std::nullopt));
  }

  void UpdateStatusMemory() {
    auto const status =
        fission::ui::FormatMemoryStatus(get_process_memory_usage());
    status_memory_.stringValue = ToNSString(status.summary);
    status_memory_.toolTip =
        status.tooltip.empty() ? nil : ToNSString(status.tooltip);
  }

  std::shared_ptr<std::atomic<bool>> alive_ =
      std::make_shared<std::atomic<bool>>(true);
  fission::macos::ActionRegistry actions_;
  FissionMainWindowDelegate* delegate_ = nil;

  NSWindow* window_ = nil;
  NSSearchField* search_field_ = nil;
  NSSplitView* split_view_ = nil;
  std::unique_ptr<RecordListView> record_list_;
  NSScrollView* log_scroll_view_ = nil;
  NSTextView* log_text_view_ = nil;

  // Status bar
  NSView* status_bar_ = nil;
  NSTextField* status_operation_ = nil;
  NSTextField* status_selection_ = nil;
  NSTextField* status_objects_ = nil;
  NSTextField* status_search_time_ = nil;
  NSTextField* status_options_ = nil;
  NSTextField* status_memory_ = nil;

  // Timers
  NSTimer* memory_timer_ = nil;
  NSTimer* poll_timer_ = nil;
  FissionCallbackTarget* poll_timer_target_ = nil;
  std::function<void()> poll_timer_callback_;

  void ApplyTrayAndHotkeySettings() {
    if (settings_.show_tray_icon) {
      EnsureStatusItem();
    } else {
      RemoveStatusItem();
    }
    if (!global_hotkey_.Register(settings_.toggle_hotkey, [this] {
          ToggleVisible();
        })) {
      LOG(WARNING) << "Could not register global hotkey: "
                   << settings_.toggle_hotkey.ToString();
    }
  }

  void EnsureStatusItem() {
    if (status_item_) {
      return;
    }
    status_item_ = [[NSStatusBar systemStatusBar]
        statusItemWithLength:NSVariableStatusItemLength];
    NSStatusBarButton* button = status_item_.button;
    NSImage* icon = [NSImage imageWithSystemSymbolName:@"magnifyingglass"
                              accessibilityDescription:@"Fission"];
    if (icon) {
      [icon setTemplate:YES];
      button.image = icon;
    } else {
      button.title = @"F";
    }
    button.toolTip = @"Fission";
    button.target = actions_.Make([this](id) { OnStatusItemClicked(); });
    button.action = @selector(invoke:);
    [button sendActionOn:NSEventMaskLeftMouseUp | NSEventMaskRightMouseUp];
  }

  void RemoveStatusItem() {
    if (status_item_) {
      [[NSStatusBar systemStatusBar] removeStatusItem:status_item_];
      status_item_ = nil;
    }
  }

  void OnStatusItemClicked() {
    NSEvent* event = [NSApp currentEvent];
    bool const right_click =
        event &&
        (event.type == NSEventTypeRightMouseUp ||
         (event.modifierFlags & NSEventModifierFlagControl) != 0);
    if (!right_click) {
      ToggleVisible();
      return;
    }
    ShowStatusItemMenu();
  }

  void ShowStatusItemMenu() {
    if (!status_item_ || !status_item_.button) {
      return;
    }
    NSMenu* menu = [[NSMenu alloc] init];
    status_menu_actions_.Clear();
    auto add_item = [&](NSString* title, std::function<void()> cb) {
      NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:title
                                                    action:@selector(invoke:)
                                             keyEquivalent:@""];
      item.target = status_menu_actions_.Make(std::move(cb));
      [menu addItem:item];
      return item;
    };

    bool const shown = window_.isVisible && [NSApp isActive];
    add_item(shown ? @"Hide Fission" : @"Show Fission", [this] {
      ToggleVisible();
    });
    [menu addItem:[NSMenuItem separatorItem]];
    add_item(@"Settings\u2026", [this] {
      ShowAndActivate();
      ShowSettings();
    });
    [menu addItem:[NSMenuItem separatorItem]];
    add_item(@"Quit Fission", [] { [NSApp terminate:nil]; });

    NSStatusBarButton* button = status_item_.button;
    [menu popUpMenuPositioningItem:nil
                        atLocation:NSMakePoint(0, button.bounds.size.height + 4)
                            inView:button];
  }

  // Backend state
  DatabaseOperator::FilterOptions filter_options_;
  fission::ui::AppSettings settings_;
  NSStatusItem* status_item_ = nil;
  fission::macos::ActionRegistry status_menu_actions_;
  GlobalHotkey global_hotkey_;
  std::unique_ptr<fission::ui::LogWindowSink> log_sink_;
  std::unique_ptr<DatabaseOperator> db_operator_;
  std::unique_ptr<FissionSession> session_;
  bool shut_down_ = false;
};

@implementation FissionMainWindowDelegate
- (void)controlTextDidChange:(NSNotification*)notification {
  impl_->OnControlTextDidChange(notification.object);
}
- (BOOL)windowShouldClose:(NSWindow*)sender {
  (void)sender;
  return impl_->OnWindowShouldClose() ? YES : NO;
}
- (void)windowWillClose:(NSNotification*)notification {
  (void)notification;
  impl_->Shutdown();
}
- (BOOL)splitView:(NSSplitView*)splitView
    canCollapseSubview:(NSView*)subview {
  (void)splitView;
  return impl_->CanCollapseSplitSubview(subview);
}
- (CGFloat)splitView:(NSSplitView*)splitView
    constrainMinCoordinate:(CGFloat)proposedMinimumPosition
               ofSubviewAt:(NSInteger)dividerIndex {
  (void)splitView;
  (void)dividerIndex;
  return std::max<CGFloat>(proposedMinimumPosition, 120.0);
}
@end

// ----------------------------------------------------------------------------
// FissionSessionProvider integration
// ----------------------------------------------------------------------------

// NOLINTNEXTLINE(performance-unnecessary-value-param)
void FissionSessionProvider::Post(std::function<void()> f) {
  static_cast<MainWindow*>(this)->impl_->Post(std::move(f));
}

void FissionSessionProvider::SetStatus(std::string_view status) {
  static_cast<MainWindow*>(this)->impl_->UpdateStatusOperation(status);
}

void FissionSessionProvider::ShowError(std::string_view message) {
  static_cast<MainWindow*>(this)->impl_->ShowErrorAlert(message);
}

void FissionSessionProvider::FatalError(std::string_view message) {
  ShowError(message);
  std::exit(1); // NOLINT(concurrency-mt-unsafe)
}

void FissionSessionProvider::ViewUpdated() {
  static_cast<MainWindow*>(this)->impl_->HandleViewUpdated();
}

void FissionSessionProvider::ViewChanged(fsdb::ViewChanges const& changes) {
  static_cast<MainWindow*>(this)->impl_->HandleViewChanged(changes);
}

void FissionSessionProvider::ScheduleTimer(
    std::chrono::milliseconds delay,
    std::function<void()> callback) {
  static_cast<MainWindow*>(this)->impl_->ScheduleTimer(
      delay, std::move(callback));
}

void FissionSessionProvider::CancelTimer() {
  static_cast<MainWindow*>(this)->impl_->CancelTimer();
}

// ----------------------------------------------------------------------------
// MainWindow public C++ API
// ----------------------------------------------------------------------------

MainWindow::MainWindow() : impl_(std::make_unique<Impl>(this)) {
}

MainWindow::~MainWindow() = default;

void MainWindow::Show() {
  impl_->Show();
}

void MainWindow::ShowAndActivate() {
  impl_->ShowAndActivate();
}

void MainWindow::ToggleVisible() {
  impl_->ToggleVisible();
}

bool MainWindow::ShouldCloseToTray() const {
  return impl_->ShouldCloseToTray();
}

void MainWindow::Shutdown() {
  impl_->Shutdown();
}

void MainWindow::ShowSettings() {
  impl_->ShowSettings();
}

bool MainWindow::ToggleLogWindow() {
  return impl_->ToggleLogWindow();
}

bool MainWindow::ToggleSearchFiles() {
  return impl_->ToggleFilterOption(&DatabaseOperator::FilterOptions::files);
}

bool MainWindow::ToggleSearchDirectories() {
  return impl_->ToggleFilterOption(
      &DatabaseOperator::FilterOptions::directories);
}

bool MainWindow::ToggleSearchPaths() {
  return impl_->ToggleFilterOption(&DatabaseOperator::FilterOptions::paths);
}

bool MainWindow::ToggleSearchCaseSensitive() {
  return impl_->ToggleFilterOption(
      &DatabaseOperator::FilterOptions::case_sensitive);
}

bool MainWindow::ToggleSearchRegex() {
  return impl_->ToggleFilterOption(&DatabaseOperator::FilterOptions::regex);
}

void MainWindow::OpenLogFolder() {
  impl_->OpenLogFolder();
}

void MainWindow::OpenDaemonLogFolder() {
  impl_->OpenDaemonLogFolder();
}
