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
#ifndef FISSION_UI_TEST_TESTLOGSINK_HPP
#define FISSION_UI_TEST_TESTLOGSINK_HPP
#pragma once

#include <algorithm>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "absl/log/log_entry.h"
#include "absl/log/log_sink.h"
#include "absl/log/log_sink_registry.h"

// Captures everything logged while it exists.
class TestLogSink : public absl::LogSink {
 public:
  TestLogSink() {
    absl::AddLogSink(this);
  }

  ~TestLogSink() override {
    absl::RemoveLogSink(this);
  }

  TestLogSink(TestLogSink const&) = delete;
  TestLogSink& operator=(TestLogSink const&) = delete;

  void Send(absl::LogEntry const& entry) override {
    std::scoped_lock lock(mutex_);
    messages_.emplace_back(entry.text_message());
  }

  bool logged(std::string_view text) const {
    std::scoped_lock lock(mutex_);
    return std::ranges::any_of(messages_, [&](auto const& m) {
      return m.find(text) != std::string::npos;
    });
  }

 private:
  mutable std::mutex mutex_;
  std::vector<std::string> messages_;
};

#endif // FISSION_UI_TEST_TESTLOGSINK_HPP
