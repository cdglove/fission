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
#ifndef FISSION_MAINFRAME_HPP
#define FISSION_MAINFRAME_HPP
#pragma once

#include <wx/event.h>
#include <wx/frame.h>
#include <wx/string.h>
#include <wx/timer.h>

#include <memory>

#include "AppSettings.hpp"
#include "fission/ui/DatabaseOperator.hpp"
#include "fission/ui/FissionSession.hpp"

class wxListEvent;
class wxPanel;
class wxTextCtrl;
class LogWindowSink;
class RecordListView;

// The application's window: the search box, the RecordListView of results,
// the log, the menus and the status bar. It owns the FissionSession, which
// does the work, and presents it through the FissionSessionProvider
// functions, which are defined in MainFrame.cpp.
class MainFrame
    : public wxFrame
    , public FissionSessionProvider {
 public:
  MainFrame();
  ~MainFrame() override;

  MainFrame(MainFrame const&) = delete;
  MainFrame& operator=(MainFrame const&) = delete;

 private:
  friend class FissionSessionProvider;

  void OnQuit(wxCommandEvent& event);
  void OnAbout(wxCommandEvent& event);
  void OnSearchTextChanged(wxCommandEvent& event);
  void OnClickRecordListColumn(wxListEvent& event);
  void OnToggleLogWindow(wxCommandEvent& event);
  void OnClickOptions(wxCommandEvent& event);
  void OnToggleSearchOption(wxCommandEvent& event);
  void OnTimer(wxTimerEvent& event);
  void OnSelectionChanged(wxListEvent& event);

#if wxUSE_STATUSBAR
  enum StatusBarField : int {
    Field_Status = 0,
    Field_Selection,
    Field_Objects,
    Field_SearchTime,
    Field_Options,
    Field_Memory,
    Field_Count
  };

  void UpdateStatusOperation(wxString const& op);
  void UpdateStatusSearchOptions();
  void UpdateStatusObjects();
  void UpdateStatusSelection();
  void UpdateStatusSearchTime();
  void UpdateStatusMemory();
#endif

  DatabaseOperator::FilterOptions GetMenuFilterOptions() const;

  wxTextCtrl* log_window_ = nullptr;
  // Destroyed before log_window_, which wxWindow destroys after this.
  std::unique_ptr<LogWindowSink> log_sink_;
  wxTextCtrl* search_term_box_ = nullptr;
  wxTimer* change_poll_timer_ = nullptr;
  std::function<void()> poll_timer_callback_;
  wxTimer* memory_timer_ = nullptr;
  RecordListView* record_list_ = nullptr;
  wxPanel* panel_ = nullptr;
  std::unique_ptr<DatabaseOperator> db_operator_;
  FissionSession session_;
  // What's saved of the user's choices. Each change updates it, then saves
  // all of it.
  AppSettings settings_ = AppSettings::Load();

  wxDECLARE_EVENT_TABLE();
};

#endif // FISSION_MAINFRAME_HPP
