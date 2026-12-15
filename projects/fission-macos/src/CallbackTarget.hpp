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
#ifndef FISSION_MACOS_CALLBACKTARGET_HPP
#define FISSION_MACOS_CALLBACKTARGET_HPP
#pragma once

#import <Cocoa/Cocoa.h>

#include <functional>
#include <string_view>
#include <utility>

// Internal Objective-C++ helper that adapts a C++ std::function to AppKit's
// target/action pattern (NSButton, NSMenuItem, NSTimer, etc.).
@interface FissionCallbackTarget : NSObject
- (instancetype)initWithCallback:(std::function<void(id)>)callback;
- (void)invoke:(id)sender;
@end

namespace fission::macos {

inline NSString* ToNSString(std::string_view sv) {
  if(sv.empty()) {
    return @"";
  }
  NSString* s = [[NSString alloc] initWithBytes:sv.data()
                                         length:sv.size()
                                       encoding:NSUTF8StringEncoding];
  if(s) {
    return s;
  }
  s = [[NSString alloc] initWithBytes:sv.data()
                               length:sv.size()
                             encoding:NSISOLatin1StringEncoding];
  return s ? s : @"";
}

// Holds strong references to FissionCallbackTarget instances for the lifetime
// of a window or dialog (AppKit targets are weak/unretained).
class ActionRegistry {
 public:
  ActionRegistry()
      : targets_([NSMutableArray array]) {
  }

  FissionCallbackTarget* Make(std::function<void(id)> callback) {
    FissionCallbackTarget* target = [[FissionCallbackTarget alloc]
        initWithCallback:std::move(callback)];
    [targets_ addObject:target];
    return target;
  }

  FissionCallbackTarget* Make(std::function<void()> callback) {
    return Make([cb = std::move(callback)](id) { cb(); });
  }

  void Clear() {
    [targets_ removeAllObjects];
  }

 private:
  NSMutableArray<FissionCallbackTarget*>* targets_;
};

} // namespace fission::macos

#endif // FISSION_MACOS_CALLBACKTARGET_HPP
