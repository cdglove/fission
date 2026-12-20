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
#ifndef FISSION_GTK_MAINWINDOW_HPP
#define FISSION_GTK_MAINWINDOW_HPP
#pragma once

#include <memory>

#include "fission/ui/FissionSession.hpp"

// The application's main window: menu bar, search entry, virtualized record
// list, toggleable event log, and status bar. Owns FissionSession and
// implements FissionSessionProvider directly.
class MainWindow : public FissionSessionProvider {
 public:
  explicit MainWindow(void* gtk_application);
  ~MainWindow();

  MainWindow(MainWindow const&) = delete;
  MainWindow& operator=(MainWindow const&) = delete;

  void Show();
  void ShowAndActivate();
  void Shutdown();

  class Impl;

 private:
  friend class FissionSessionProvider;

  std::unique_ptr<Impl> impl_;
};

#endif // FISSION_GTK_MAINWINDOW_HPP
