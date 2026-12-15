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
#include "CallbackTarget.hpp"

@implementation FissionCallbackTarget {
  std::function<void(id)> callback_;
}

- (instancetype)initWithCallback:(std::function<void(id)>)callback {
  self = [super init];
  if (self) {
    callback_ = std::move(callback);
  }
  return self;
}

- (void)invoke:(id)sender {
  if (callback_) {
    callback_(sender);
  }
}

@end
