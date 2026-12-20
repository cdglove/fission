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
#ifndef FISSION_MACOS_MAINWINDOW_HPP
#define FISSION_MACOS_MAINWINDOW_HPP
#pragma once

#include <memory>

#include "fission/ui/FissionSession.hpp"

// The application's main window: search field, virtualized record list,
// toggleable event log, and status bar. Owns the FissionSession and implements
// FissionSessionProvider directly.
class MainWindow : public FissionSessionProvider {
 public:
  MainWindow();
  ~MainWindow();

  MainWindow(MainWindow const&) = delete;
  MainWindow& operator=(MainWindow const&) = delete;

  void Show();
  void ShowAndActivate();
  void ToggleVisible();
  bool ShouldCloseToTray() const;
  void Shutdown();

  // Actions invoked from the application menu bar.
  void ShowSettings();
  bool ToggleLogWindow();
  bool ToggleSearchFiles();
  bool ToggleSearchDirectories();
  bool ToggleSearchPaths();
  bool ToggleSearchCaseSensitive();
  bool ToggleSearchRegex();
  void OpenLogFolder();
  void OpenDaemonLogFolder();

  class Impl;

 private:
  friend class FissionSessionProvider;

  std::unique_ptr<Impl> impl_;
};

#endif // FISSION_MACOS_MAINWINDOW_HPP
