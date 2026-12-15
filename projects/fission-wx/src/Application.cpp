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
#include "Application.hpp"

#include <wx/cmdline.h>
#ifdef __WXGTK__
#  include <wx/image.h>
#endif
#include <wx/log.h>
#include <wx/uilocale.h>
#include <boost/nowide/filesystem.hpp>

#include "MainFrame.hpp"
#include "absl/log/globals.h"
#include "absl/log/initialize.h"
#include "absl/log/log.h"
#include "absl/log/log_sink_registry.h"
#include "fission/logging/RotatingFileSink.hpp"
#include "fission/ui/MemoryCategory.hpp"

wxIMPLEMENT_APP(Application);

namespace {
constexpr int kLogSessions = 5;
} // namespace

Application::~Application() = default;

bool Application::OnCmdLineParsed(wxCmdLineParser& parser) {
  verbose_ = parser.Found("verbose");
  return wxApp::OnCmdLineParsed(parser);
}

bool Application::OnInit() {
  // Memory allocated on the UI thread is charged to wx unless something
  // narrower is pushed.
  fission::ui::MemoryCategoryScope const scope(fission::ui::MemoryCategory::Ui);

  if(!wxApp::OnInit()) {
    return false;
  }

  wxLog::SetActiveTarget(new wxLogStderr());

  // Without this, numbers and dates are formatted for the "C" locale rather
  // than the user's.
  if(!wxUILocale::UseDefault()) {
    wxLogWarning("Couldn't use the system's locale; using \"C\" instead.");
  }

  boost::nowide::nowide_filesystem();

  InitializeLogging();

#ifdef __WXGTK__
  // Because we use PNG icons in the frame ctor on GTK, we need to register
  // this image handler before creating the frame.
  wxImage::AddHandler(new wxPNGHandler);
#endif

  // Create the main frame window
  frame_ = new MainFrame();
  frame_->Show(true);

  if(!log_file_error_.empty()) {
    LOG(WARNING) << log_file_error_;
  }

  return true;
}

int Application::OnRun() {
  fission::ui::MemoryCategoryScope scope(fission::ui::MemoryCategory::Ui);
  return wxApp::OnRun();
}

int Application::OnExit() {
  if(log_file_) {
    absl::RemoveLogSink(log_file_.get());
    log_file_.reset();
  }
  return wxApp::OnExit();
}

void Application::InitializeLogging() {
  // stderr gets errors only; the log window and the log file get the rest.
  absl::InitializeLog();
  // VLOG(1) is for detail that only belongs in the log file, and is only
  // produced when --verbose is given.
  absl::SetGlobalVLogLevel(verbose_ ? 1 : 0);

  auto const log_dir = DefaultLogDirectory("Fission");
  if(log_dir.empty()) {
    LOG(WARNING) << "Couldn't determine a log directory; not logging to a "
                    "file.";
    return;
  }
  // One log per session, keeping the last kLogSessions.
  RemoveOldSessionLogs(log_dir, "fission", kLogSessions - 1);
  log_file_ = std::make_unique<RotatingFileSink>(
      SessionLogPath(log_dir, "fission"));
  if(!log_file_->IsOpen()) {
    // Reported once the log window exists.
    log_file_error_ = "Couldn't open log file " + log_file_->Path().string() +
                      "; not logging to a file.";
    log_file_.reset();
    return;
  }
  absl::AddLogSink(log_file_.get());
  LOG(INFO) << "Logging to " << log_file_->Path().string()
            << (verbose_ ? " (verbose)" : "");
}
