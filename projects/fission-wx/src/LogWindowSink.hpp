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
#ifndef FISSION_LOGWINDOWSINK_HPP
#define FISSION_LOGWINDOWSINK_HPP
#pragma once

#include "absl/log/log_entry.h"
#include "absl/log/log_sink.h"

class wxTextCtrl;

// Appends absl log messages to a text control while it is shown. VLOG
// messages are left to the other sinks. Registers itself for its lifetime,
// so destroy it before the text control.
class LogWindowSink : public absl::LogSink {
 public:
  explicit LogWindowSink(wxTextCtrl* window);
  ~LogWindowSink() override;

  LogWindowSink(LogWindowSink const&) = delete;
  LogWindowSink& operator=(LogWindowSink const&) = delete;

  // Called on whichever thread logged.
  void Send(absl::LogEntry const& entry) override;

 private:
  wxTextCtrl* window_;
};

#endif // FISSION_LOGWINDOWSINK_HPP
