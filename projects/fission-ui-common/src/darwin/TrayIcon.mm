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
#include "fission/ui/TrayIcon.hpp"

#import <Cocoa/Cocoa.h>

#include <utility>

@interface FissionTrayTarget : NSObject {
 @public
  std::function<void()> callback_;
}
- (void)invoke:(id)sender;
@end

@implementation FissionTrayTarget
- (void)invoke:(id)sender {
  (void)sender;
  if (callback_) {
    callback_();
  }
}
@end

namespace fission::ui {

class TrayIcon::Impl {
 public:
  Impl() : menu_targets_([NSMutableArray array]) {
  }

  ~Impl() {
    Hide();
  }

  void Show(Callbacks callbacks, std::string_view /*icon_name*/) {
    callbacks_ = std::move(callbacks);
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

    button_target_ = [[FissionTrayTarget alloc] init];
    button_target_->callback_ = [this] { OnClicked(); };
    button.target = button_target_;
    button.action = @selector(invoke:);
    [button sendActionOn:NSEventMaskLeftMouseUp | NSEventMaskRightMouseUp];
  }

  void Hide() {
    if (status_item_) {
      [[NSStatusBar systemStatusBar] removeStatusItem:status_item_];
      status_item_ = nil;
    }
    button_target_ = nil;
    [menu_targets_ removeAllObjects];
    callbacks_ = {};
  }

 private:
  void OnClicked() {
    NSEvent* event = [NSApp currentEvent];
    bool const right_click =
        event &&
        (event.type == NSEventTypeRightMouseUp ||
         (event.modifierFlags & NSEventModifierFlagControl) != 0);
    if (!right_click) {
      if (callbacks_.on_toggle) {
        callbacks_.on_toggle();
      }
      return;
    }
    ShowMenu();
  }

  void ShowMenu() {
    if (!status_item_ || !status_item_.button) {
      return;
    }
    NSMenu* menu = [[NSMenu alloc] init];
    [menu_targets_ removeAllObjects];
    auto add_item = [&](NSString* title, std::function<void()> cb) {
      FissionTrayTarget* target = [[FissionTrayTarget alloc] init];
      target->callback_ = std::move(cb);
      [menu_targets_ addObject:target];
      NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:title
                                                    action:@selector(invoke:)
                                             keyEquivalent:@""];
      item.target = target;
      [menu addItem:item];
    };

    bool const shown = callbacks_.is_visible && callbacks_.is_visible();
    add_item(shown ? @"Hide Fission" : @"Show Fission", [this] {
      if (callbacks_.on_toggle) {
        callbacks_.on_toggle();
      }
    });
    [menu addItem:[NSMenuItem separatorItem]];
    add_item(@"Settings\u2026", [this] {
      if (callbacks_.on_preferences) {
        callbacks_.on_preferences();
      }
    });
    [menu addItem:[NSMenuItem separatorItem]];
    add_item(@"Quit Fission", [this] {
      if (callbacks_.on_quit) {
        callbacks_.on_quit();
      }
    });

    NSStatusBarButton* button = status_item_.button;
    [menu popUpMenuPositioningItem:nil
                        atLocation:NSMakePoint(0, button.bounds.size.height + 4)
                            inView:button];
  }

  Callbacks callbacks_;
  NSStatusItem* status_item_ = nil;
  FissionTrayTarget* button_target_ = nil;
  NSMutableArray<FissionTrayTarget*>* menu_targets_ = nil;
};

TrayIcon::TrayIcon() : impl_(std::make_unique<Impl>()) {
}

TrayIcon::~TrayIcon() = default;

void TrayIcon::Show(Callbacks callbacks, std::string_view icon_name) {
  impl_->Show(std::move(callbacks), icon_name);
}

void TrayIcon::Hide() {
  impl_->Hide();
}

} // namespace fission::ui
