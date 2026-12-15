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
#ifndef FSDB_DETAIL_EXECUTOR_HPP
#define FSDB_DETAIL_EXECUTOR_HPP
#pragma once

#include <functional>
#include <utility>

namespace fsdb::detail {

// Runs the tasks fsdb's parallel algorithms split their work into. The public
// templates wrap the caller's executor in an ExecutorAdapter, so the
// algorithms themselves aren't templates and stay out of the headers. Each
// task is coarse, so the virtual call costs nothing measurable.
class Executor {
 public:
  virtual ~Executor() = default;

  // May run the task before returning. If submit throws, the caller runs the
  // task itself.
  virtual void submit(std::function<void()> task) = 0;

 protected:
  Executor() = default;
  Executor(Executor const&) = default;
  Executor& operator=(Executor const&) = default;
};

// Wraps anything with submit(std::function<void()>), such as
// boost::executors::basic_thread_pool.
template <typename Wrapped>
class ExecutorAdapter final : public Executor {
 public:
  explicit ExecutorAdapter(Wrapped& wrapped)
      : wrapped_(wrapped) {
  }

  void submit(std::function<void()> task) override {
    wrapped_.submit(std::move(task));
  }

 private:
  Wrapped& wrapped_;
};

// Runs each task on the calling thread.
class InlineExecutor final : public Executor {
 public:
  void submit(std::function<void()> task) override {
    task();
  }
};

} // namespace fsdb::detail

#endif // FSDB_DETAIL_EXECUTOR_HPP
