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
#include "fission/ui/LogWindowSink.hpp"

#include <utility>

#include "absl/log/log_sink_registry.h"

namespace fission::ui {

LogWindowSink::LogWindowSink(std::function<void(std::string)> emit_line)
    : emit_line_(std::move(emit_line)) {
  absl::AddLogSink(this);
}

LogWindowSink::~LogWindowSink() {
  // No Send is in progress once this returns.
  absl::RemoveLogSink(this);
}

void LogWindowSink::Send(absl::LogEntry const& entry) {
  if(entry.verbosity() > 0 || !emit_line_) {
    return;
  }
  auto const message = entry.text_message_with_newline();
  emit_line_(std::string(message.data(), message.size()));
}

} // namespace fission::ui
