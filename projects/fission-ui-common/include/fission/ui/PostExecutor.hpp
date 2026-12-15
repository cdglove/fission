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
#ifndef FISSION_UI_POSTEXECUTOR_HPP
#define FISSION_UI_POSTEXECUTOR_HPP
#pragma once

#include <functional>
#include <utility>

// Adapts anything with a Post(std::function<void()>) member to a
// boost::executor so it can be used with future continuations.
template <typename Owner>
class PostExecutor {
 public:
  explicit PostExecutor(Owner* owner = nullptr)
      : owner_(owner) {
  }

  void set_owner(Owner* owner) {
    owner_ = owner;
  }

  // Work submitted after the owner is cleared is dropped.
  template <typename F>
  void submit(F f) {
    if(owner_) {
      owner_->Post(std::function<void()>(std::move(f)));
    }
  }

  void close() {
  }

  bool closed() const {
    return false;
  }

  bool try_executing_one() {
    return false;
  }

 private:
  Owner* owner_ = nullptr;
};

#endif // FISSION_UI_POSTEXECUTOR_HPP
