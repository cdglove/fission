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
#include "Application.hpp"

#import <Cocoa/Cocoa.h>

#include <unistd.h>

#include <memory>
#include <string>
#include <string_view>

#include <boost/nowide/filesystem.hpp>

#include "CallbackTarget.hpp"
#include "MainWindow.hpp"
#include "absl/log/log.h"
#include "fission/ui/MemoryCategory.hpp"
#include "fission/ui/SessionLog.hpp"

namespace {

NSString* const kActivateNotificationName = @"com.cdglove.fission.activate";

bool ActivateExistingInstance() {
  pid_t const self_pid = getpid();
  NSString* bundle_id = NSBundle.mainBundle.bundleIdentifier;
  if (!bundle_id || bundle_id.length == 0) {
    bundle_id = @"com.cdglove.fission";
  }
  NSArray<NSRunningApplication*>* running = [NSRunningApplication
      runningApplicationsWithBundleIdentifier:bundle_id];
  for (NSRunningApplication* other in running) {
    if (other.processIdentifier != self_pid) {
      [[NSDistributedNotificationCenter defaultCenter]
          postNotificationName:kActivateNotificationName
                        object:nil
                      userInfo:nil
            deliverImmediately:YES];
      [other activateWithOptions:NSApplicationActivateAllWindows];
      return true;
    }
  }
  return false;
}

} // namespace

@interface FissionAppDelegate : NSObject <NSApplicationDelegate> {
 @public
  Application::Impl* impl_;
}
@end

class Application::Impl {
 public:
  int Run(int argc, char const* const* argv) {
    @autoreleasepool {
      fission::ui::MemoryCategoryScope const scope(
          fission::ui::MemoryCategory::Ui);

      for (int i = 1; i < argc; ++i) {
        std::string_view const arg(argv[i]);
        if (arg == "--verbose" || arg == "-v") {
          verbose_ = true;
        }
      }

      if (ActivateExistingInstance()) {
        return 0;
      }

      NSApplication* app = [NSApplication sharedApplication];
      [app setActivationPolicy:NSApplicationActivationPolicyRegular];

      delegate_ = [[FissionAppDelegate alloc] init];
      delegate_->impl_ = this;
      app.delegate = delegate_;
      [app run];
      app.delegate = nil;
    }
    return 0;
  }

  void OnDidFinishLaunching() {
    fission::ui::MemoryCategoryScope const scope(
        fission::ui::MemoryCategory::Ui);
    boost::nowide::nowide_filesystem();
    session_log_ = std::make_unique<fission::ui::SessionLog>(verbose_);

    main_window_ = std::make_unique<MainWindow>();
    BuildMainMenu();
    main_window_->Show();
    [NSApp activateIgnoringOtherApps:YES];

    activate_observer_ = [[NSDistributedNotificationCenter defaultCenter]
        addObserverForName:kActivateNotificationName
                    object:nil
                     queue:[NSOperationQueue mainQueue]
                usingBlock:^(NSNotification*) {
                  if (main_window_) {
                    main_window_->ShowAndActivate();
                  }
                }];

    if (!session_log_->error().empty()) {
      LOG(WARNING) << session_log_->error();
    }
  }

  bool ShouldTerminateAfterLastWindowClosed() const {
    return main_window_ ? !main_window_->ShouldCloseToTray() : true;
  }

  void OnReopen() {
    if (main_window_) {
      main_window_->ShowAndActivate();
    }
  }

  void OnWillTerminate() {
    if (activate_observer_) {
      [[NSDistributedNotificationCenter defaultCenter]
          removeObserver:activate_observer_];
      activate_observer_ = nil;
    }
    if (main_window_) {
      main_window_->Shutdown();
      main_window_.reset();
    }
    session_log_.reset();
  }

 private:

  void ShowAboutPanel() {
    NSAttributedString* credits = [[NSAttributedString alloc]
        initWithString:
            @"Finds files and folders by name, instantly.\n"
             "Licensed under the Apache License, Version 2.0."];
    [NSApp orderFrontStandardAboutPanelWithOptions:@{
      NSAboutPanelOptionApplicationName : @"Fission",
      NSAboutPanelOptionCredits : credits,
      @"Copyright" : @"Copyright (c) 2026 Christopher Glover",
    }];
  }

  void BuildMainMenu() {
    NSMenu* main_menu = [[NSMenu alloc] init];

    auto add_action = [&](NSMenu* menu,
                          NSString* title,
                          NSString* key,
                          std::function<void(id)> cb) {
      NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:title
                                                    action:@selector(invoke:)
                                             keyEquivalent:key];
      item.target = actions_.Make(std::move(cb));
      [menu addItem:item];
      return item;
    };

    // Application menu
    NSMenuItem* app_item = [[NSMenuItem alloc] init];
    NSMenu* app_menu = [[NSMenu alloc] initWithTitle:@"Fission"];
    add_action(app_menu, @"About Fission", @"", [this](id) {
      ShowAboutPanel();
    });
    [app_menu addItem:[NSMenuItem separatorItem]];
    add_action(app_menu, @"Settings\u2026", @",", [this](id) {
      if (main_window_) {
        main_window_->ShowSettings();
      }
    });
    [app_menu addItem:[NSMenuItem separatorItem]];
    [app_menu addItemWithTitle:@"Hide Fission"
                        action:@selector(hide:)
                 keyEquivalent:@"h"];
    NSMenuItem* hide_others =
        [app_menu addItemWithTitle:@"Hide Others"
                            action:@selector(hideOtherApplications:)
                     keyEquivalent:@"h"];
    hide_others.keyEquivalentModifierMask =
        NSEventModifierFlagCommand | NSEventModifierFlagOption;
    [app_menu addItemWithTitle:@"Show All"
                        action:@selector(unhideAllApplications:)
                 keyEquivalent:@""];
    [app_menu addItem:[NSMenuItem separatorItem]];
    [app_menu addItemWithTitle:@"Quit Fission"
                        action:@selector(terminate:)
                 keyEquivalent:@"q"];
    app_item.submenu = app_menu;
    [main_menu addItem:app_item];

    // Edit menu
    NSMenuItem* edit_item = [[NSMenuItem alloc] init];
    NSMenu* edit_menu = [[NSMenu alloc] initWithTitle:@"Edit"];
    [edit_menu addItemWithTitle:@"Undo"
                         action:@selector(undo:)
                  keyEquivalent:@"z"];
    NSMenuItem* redo_item = [edit_menu addItemWithTitle:@"Redo"
                                                 action:@selector(redo:)
                                          keyEquivalent:@"Z"];
    redo_item.keyEquivalentModifierMask =
        NSEventModifierFlagCommand | NSEventModifierFlagShift;
    [edit_menu addItem:[NSMenuItem separatorItem]];
    [edit_menu addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"];
    [edit_menu addItemWithTitle:@"Copy"
                         action:@selector(copy:)
                  keyEquivalent:@"c"];
    [edit_menu addItemWithTitle:@"Paste"
                         action:@selector(paste:)
                  keyEquivalent:@"v"];
    [edit_menu addItemWithTitle:@"Select All"
                         action:@selector(selectAll:)
                  keyEquivalent:@"a"];
    edit_item.submenu = edit_menu;
    [main_menu addItem:edit_item];

    // View menu
    NSMenuItem* view_item = [[NSMenuItem alloc] init];
    NSMenu* view_menu = [[NSMenu alloc] initWithTitle:@"View"];
    NSMenuItem* log_item =
        add_action(view_menu, @"Event Log", @"l", [this](id sender) {
          if (main_window_) {
            bool const shown = main_window_->ToggleLogWindow();
            static_cast<NSMenuItem*>(sender).state =
                shown ? NSControlStateValueOn : NSControlStateValueOff;
          }
        });
    log_item.state = NSControlStateValueOn;
    view_item.submenu = view_menu;
    [main_menu addItem:view_item];

    // Search menu
    NSMenuItem* search_item = [[NSMenuItem alloc] init];
    NSMenu* search_menu = [[NSMenu alloc] initWithTitle:@"Search"];
    auto add_search_toggle = [&](NSString* title,
                                 bool checked,
                                 bool (MainWindow::*toggle_fn)()) {
      NSMenuItem* item =
          add_action(search_menu, title, @"", [this, toggle_fn](id sender) {
            if (main_window_) {
              bool const on = (main_window_.get()->*toggle_fn)();
              static_cast<NSMenuItem*>(sender).state =
                  on ? NSControlStateValueOn : NSControlStateValueOff;
            }
          });
      item.state = checked ? NSControlStateValueOn : NSControlStateValueOff;
    };
    add_search_toggle(@"Files", true, &MainWindow::ToggleSearchFiles);
    add_search_toggle(
        @"Directories", true, &MainWindow::ToggleSearchDirectories);
    add_search_toggle(@"Paths", true, &MainWindow::ToggleSearchPaths);
    [search_menu addItem:[NSMenuItem separatorItem]];
    add_search_toggle(
        @"Case Sensitive", false, &MainWindow::ToggleSearchCaseSensitive);
    add_search_toggle(
        @"Regular Expression", false, &MainWindow::ToggleSearchRegex);
    search_item.submenu = search_menu;
    [main_menu addItem:search_item];

    // Window menu
    NSMenuItem* window_item = [[NSMenuItem alloc] init];
    NSMenu* window_menu = [[NSMenu alloc] initWithTitle:@"Window"];
    [window_menu addItemWithTitle:@"Minimize"
                           action:@selector(performMiniaturize:)
                    keyEquivalent:@"m"];
    [window_menu addItemWithTitle:@"Zoom"
                           action:@selector(performZoom:)
                    keyEquivalent:@""];
    window_item.submenu = window_menu;
    [main_menu addItem:window_item];
    NSApp.windowsMenu = window_menu;

    // Help menu
    NSMenuItem* help_item = [[NSMenuItem alloc] init];
    NSMenu* help_menu = [[NSMenu alloc] initWithTitle:@"Help"];
    add_action(help_menu, @"Open Log Folder", @"", [this](id) {
      if (main_window_) {
        main_window_->OpenLogFolder();
      }
    });
    add_action(help_menu, @"Open Daemon Log Folder", @"", [this](id) {
      if (main_window_) {
        main_window_->OpenDaemonLogFolder();
      }
    });
    help_item.submenu = help_menu;
    [main_menu addItem:help_item];
    NSApp.helpMenu = help_menu;

    NSApp.mainMenu = main_menu;
  }

  bool verbose_ = false;
  fission::macos::ActionRegistry actions_;
  FissionAppDelegate* delegate_ = nil;
  id activate_observer_ = nil;
  std::unique_ptr<MainWindow> main_window_;
  std::unique_ptr<fission::ui::SessionLog> session_log_;
};

@implementation FissionAppDelegate
- (void)applicationDidFinishLaunching:(NSNotification*)notification {
  (void)notification;
  impl_->OnDidFinishLaunching();
}
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:
    (NSApplication*)sender {
  (void)sender;
  return impl_->ShouldTerminateAfterLastWindowClosed() ? YES : NO;
}
- (BOOL)applicationShouldHandleReopen:(NSApplication*)sender
                    hasVisibleWindows:(BOOL)flag {
  (void)sender;
  (void)flag;
  impl_->OnReopen();
  return YES;
}
- (void)applicationWillTerminate:(NSNotification*)notification {
  (void)notification;
  impl_->OnWillTerminate();
}
@end

Application::Application() : impl_(std::make_unique<Impl>()) {
}

Application::~Application() = default;

int Application::Run(int argc, char const* const* argv) {
  return impl_->Run(argc, argv);
}
