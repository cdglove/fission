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
#include "LogWindowSink.hpp"

#include <wx/string.h>
#include <wx/textctrl.h>

#include "absl/log/log_sink_registry.h"

LogWindowSink::LogWindowSink(wxTextCtrl* window)
    : window_(window) {
  absl::AddLogSink(this);
}

LogWindowSink::~LogWindowSink() {
  // No Send is in progress once this returns.
  absl::RemoveLogSink(this);
}

void LogWindowSink::Send(absl::LogEntry const& entry) {
  if(entry.verbosity() > 0) {
    return;
  }

  // Must not log from here. CallAfter is safe from any thread, and wx drops
  // the call if the window is destroyed first.
  auto message = entry.text_message_with_newline();
  wxString const text = wxString::FromUTF8(message.data(), message.size());
  window_->CallAfter([window = window_, text] {
    if(window->IsShown()) {
      window->AppendText(text);
    }
  });
}
