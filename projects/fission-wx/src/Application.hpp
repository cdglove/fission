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
#ifndef FISSION_APPLICATION_HPP
#define FISSION_APPLICATION_HPP
#pragma once

#include <memory>
#include <string>

#include <wx/app.h>

class wxCmdLineParser;
class MainFrame;
class RotatingFileSink;

// Starts the application: sets up logging, to a file per session and to the
// window's log, and opens the MainFrame.
class Application : public wxApp {
 public:
  Application() = default;
  ~Application() override;

  Application(Application const&) = delete;
  Application& operator=(Application const&) = delete;

  bool OnInit() override;
  int OnRun() override;
  int OnExit() override;

 protected:
  // The wxWidgets base class already defines --verbose, which only affects
  // wxLogVerbose. We also use it to enable VLOG detail.
  bool OnCmdLineParsed(wxCmdLineParser& parser) override;

 private:
  void InitializeLogging();

  bool verbose_ = false;
  MainFrame* frame_ = nullptr;
  std::unique_ptr<RotatingFileSink> log_file_;
  std::string log_file_error_;
};

#endif // FISSION_APPLICATION_HPP
