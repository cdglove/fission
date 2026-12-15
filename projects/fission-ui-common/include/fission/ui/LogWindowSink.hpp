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
#ifndef FISSION_UI_LOGWINDOWSINK_HPP
#define FISSION_UI_LOGWINDOWSINK_HPP
#pragma once

#include <functional>
#include <string>

#include "absl/log/log_entry.h"
#include "absl/log/log_sink.h"

namespace fission::ui {

// Forwards non-VLOG absl log entries to a UI-supplied callback (called on
// whichever thread logged). Registers itself for its lifetime; destroy before
// the target UI widget.
class LogWindowSink : public absl::LogSink {
 public:
  explicit LogWindowSink(std::function<void(std::string)> emit_line);
  ~LogWindowSink() override;

  LogWindowSink(LogWindowSink const&) = delete;
  LogWindowSink& operator=(LogWindowSink const&) = delete;

  void Send(absl::LogEntry const& entry) override;

 private:
  std::function<void(std::string)> emit_line_;
};

} // namespace fission::ui

#endif // FISSION_UI_LOGWINDOWSINK_HPP
