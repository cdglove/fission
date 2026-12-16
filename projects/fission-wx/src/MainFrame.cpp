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
#include "MainFrame.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <wx/aboutdlg.h>
#include <wx/intl.h>
#include <wx/listctrl.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/numformatter.h>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/statusbr.h>
#include <wx/textctrl.h>

#include "AppSettings.hpp"
#include "ByteSize.hpp"
#include "LogWindowSink.hpp"
#include "OptionsDialog.hpp"
#include "RecordListView.hpp"
#include "absl/log/log.h"
#include "fission/ui/MemoryCategory.hpp"
#include "fission/ui/ProcessMemory.hpp"
#include "fission/ui/Utility.hpp"
#include "fission/ui/VolumeInformation.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/RecordAttribute.hpp"
#include "fsdb/SynchronisedDatabase.hpp"

#ifdef __WXGTK__
#  include <wx/iconbndl.h>

#  include "AppIcon.hpp"
#endif

namespace {

constexpr std::string_view kDatabaseFile = "fission.db";
constexpr int kMemoryUpdateIntervalMs = 2000;

enum MenuId : int {
  // View menu items
  IDM_VIEW_LOGWINDOW = 1,

  // Search menu items
  IDM_SEARCH_FILES,
  IDM_SEARCH_DIRECTORIES,
  IDM_SEARCH_PATHS,
  IDM_SEARCH_CASESENSITIVE,
  IDM_SEARCH_REGEX,
};

// Keeps a window's geometry in a map, which AppSettings saves.
class MapGeometryStore : public wxTopLevelWindow::GeometryStore {
 public:
  explicit MapGeometryStore(std::map<std::string, int>& values)
      : values_(values) {
  }

  bool SaveValue(wxString const& name, int value) override {
    values_[name.utf8_string()] = value;
    return true;
  }

  bool RestoreValue(wxString const& name, int* value) const override {
    auto const it = values_.find(name.utf8_string());
    if(it == values_.end()) {
      return false;
    }
    *value = it->second;
    return true;
  }

 private:
  std::map<std::string, int>& values_;
};

} // namespace

// clang-format off
wxBEGIN_EVENT_TABLE(MainFrame, wxFrame)
  EVT_MENU(wxID_EXIT, MainFrame::OnQuit)
  EVT_MENU(wxID_ABOUT, MainFrame::OnAbout)
  EVT_LIST_COL_CLICK(wxID_ANY, MainFrame::OnClickRecordListColumn)
  EVT_MENU(IDM_VIEW_LOGWINDOW, MainFrame::OnToggleLogWindow)
  EVT_MENU(wxID_PREFERENCES, MainFrame::OnClickOptions)
  EVT_MENU(IDM_SEARCH_FILES, MainFrame::OnToggleSearchOption)
  EVT_MENU(IDM_SEARCH_DIRECTORIES, MainFrame::OnToggleSearchOption)
  EVT_MENU(IDM_SEARCH_PATHS, MainFrame::OnToggleSearchOption)
  EVT_MENU(IDM_SEARCH_CASESENSITIVE, MainFrame::OnToggleSearchOption)
  EVT_MENU(IDM_SEARCH_REGEX, MainFrame::OnToggleSearchOption)
  EVT_TIMER(wxID_ANY, MainFrame::OnTimer)
wxEND_EVENT_TABLE();
// clang-format on

// ----------------------------------------------------------------------------
// MainFrame
// ----------------------------------------------------------------------------

MainFrame::MainFrame()
    : wxFrame(nullptr, wxID_ANY, "Fission")
    , change_poll_timer_(new wxTimer(this))
    , memory_timer_(new wxTimer(this))
    , db_operator_(DatabaseOperator::create())
    , session_(this, db_operator_.get(), std::string(kDatabaseFile)) {
#if wxUSE_STATUSBAR
  // Give it a status line. wxSTB_SHOW_TIPS, which shows truncated fields'
  // text as tooltips, is left out so the memory breakdown can be the status
  // bar's tooltip.
  wxStatusBar* const status_bar = CreateStatusBar(
      Field_Count,
      wxSTB_DEFAULT_STYLE & ~wxSTB_SHOW_TIPS);
  auto const field_width =
      [status_bar](int min_dip, wxString const& sample, int extra_dip = 0) {
        int const padding = status_bar->FromDIP(16 + extra_dip);
        return std::max(
            status_bar->FromDIP(min_dip),
            status_bar->GetTextExtent(sample).x + padding);
      };
#  ifdef __WXMSW__
  // wxStatusBar on Windows uses an unscaled grip width constant, so the
  // DPI-scaled native size grip intrudes into the rightmost pane without extra
  // room.
  constexpr int kMemoryGripDip = 20;
#  else
  constexpr int kMemoryGripDip = 0;
#  endif
  std::array<int, Field_Count> const widths = {
      -1,
      field_width(200, "99,999 items selected (1,023.9 MiB)"),
      field_width(180, "9,999,999 / 9,999,999 objects"),
      field_width(70, "99.999s"),
      field_width(75, "[F D P C]"),
      field_width(170, "1,023.9 MiB (fsdb 1,023.9 MiB)", kMemoryGripDip),
  };
  SetStatusWidths(Field_Count, widths.data());
#endif

#ifdef __WXMSW__
  SetIcon(wxICON(DefaultTitleBar));
#elifdef __WXGTK__
  // Desktops that match the window to fission.desktop use its icon instead.
  // This covers the rest, and running without installing.
  wxIconBundle icons;
  for(auto const& png : kAppIconPngs) {
    wxIcon icon;
    icon.CopyFromBitmap(wxBitmap::NewFromPNGData(png.data, png.size));
    icons.AddIcon(icon);
  }
  SetIcons(icons);
#endif

  // On macOS, wx moves the About, Settings and Quit items to the
  // application menu when a menu is appended to the bar, and when the bar is
  // set, so each menu is filled in before it's appended, and the bar before
  // it's set.
  auto* menu_bar = new wxMenuBar(wxMB_DOCKABLE);

  // Each platform keeps the options in its own place: Edit > Preferences on
  // GTK, Tools > Options... on Windows, and the application menu on macOS.
  wxString const options_help = _("Choose what to index and how to show it");

  // On macOS, wx always puts Quit in the application menu, and there are no
  // other file actions, so there's no File menu.
#ifndef __WXOSX__
  auto* file_menu = new wxMenu;
  file_menu->Append(wxID_EXIT, _("E&xit\tAlt-X"), _("Quit Fission"));
  menu_bar->Append(file_menu, _("&File"));
#endif

#ifdef __WXGTK__
  auto* edit_menu = new wxMenu;
  edit_menu->Append(wxID_PREFERENCES, _("&Preferences\tCtrl-,"), options_help);
  menu_bar->Append(edit_menu, _("&Edit"));
#endif

  auto* view_menu = new wxMenu;
  view_menu->AppendCheckItem(
      IDM_VIEW_LOGWINDOW,
      "Event Log\tCtrl-L",
      "View event log");
#ifdef __WXOSX__
  // wx moves this to the application menu. It's appended without a separator,
  // so that it leaves none behind.
  // FromUTF8, as a narrow literal is converted with the C locale's encoding.
  view_menu->Append(
      wxID_PREFERENCES,
      wxGetTranslation(wxString::FromUTF8(wxTRANSLATE("Settings\u2026\tCtrl-,"))),
      options_help);
#endif
  menu_bar->Append(view_menu, _("&View"));

  auto* search_menu = new wxMenu;
  search_menu->AppendCheckItem(IDM_SEARCH_FILES, _("Files"), _("Search in file names"));
  search_menu->AppendCheckItem(
      IDM_SEARCH_DIRECTORIES,
      _("Directories"),
      _("Search in directory names"));
  search_menu->AppendCheckItem(IDM_SEARCH_PATHS, _("Paths"), _("Search in whole path"));
  search_menu->AppendSeparator();
  search_menu->AppendCheckItem(
      IDM_SEARCH_CASESENSITIVE,
      _("Case Sensitive"),
      _("Search is case sensitive"));
  search_menu->AppendCheckItem(
      IDM_SEARCH_REGEX,
      _("Regular Expression"),
      _("Search for a regular expression"));
  menu_bar->Append(search_menu, _("&Search"));

#if !defined(__WXGTK__) && !defined(__WXOSX__)
  auto* tools_menu = new wxMenu;
  tools_menu->Append(wxID_PREFERENCES, _("&Options...\tCtrl-,"), options_help);
  menu_bar->Append(tools_menu, _("&Tools"));
#endif

  auto* help_menu = new wxMenu;
  help_menu->Append(
      wxID_ABOUT,
      _("&About Fission"),
      _("Show information about Fission"));
  menu_bar->Append(help_menu, _("&Help"));

  menu_bar->Check(IDM_SEARCH_FILES, true);
  menu_bar->Check(IDM_SEARCH_DIRECTORIES, true);
  menu_bar->Check(IDM_SEARCH_PATHS, true);
  menu_bar->Check(IDM_SEARCH_CASESENSITIVE, false);
  menu_bar->Check(IDM_SEARCH_REGEX, false);
  menu_bar->Check(IDM_VIEW_LOGWINDOW, true);
  SetMenuBar(menu_bar);

  panel_ = new wxPanel(this, wxID_ANY);

  search_term_box_ = new wxTextCtrl(panel_, wxID_ANY);
  search_term_box_->Bind(wxEVT_TEXT, &MainFrame::OnSearchTextChanged, this);

  record_list_ = new RecordListView(panel_, wxID_ANY, wxDefaultPosition, wxDefaultSize);
  record_list_->SetDatabaseOperator(db_operator_.get());

  record_list_->SetColumnLayout(settings_.columns);
  record_list_->SetSizeScale(settings_.size_scale);
  record_list_->ShowSortIndicatorFor(
      session_.GetSortColumn(),
      session_.IsSortAscending());
  record_list_->SetColumnLayoutChangedHandler([this] {
    settings_.columns = record_list_->GetColumnLayout();
    settings_.Save();
  });
  record_list_->Bind(wxEVT_LIST_ITEM_SELECTED, &MainFrame::OnSelectionChanged, this);
  record_list_->Bind(wxEVT_LIST_ITEM_DESELECTED, &MainFrame::OnSelectionChanged, this);

  // Use a read-only text control; Cut tool will not cut selected text anyway.
  log_window_ = new wxTextCtrl(
      panel_,
      wxID_ANY,
      wxEmptyString,
      wxDefaultPosition,
      wxDefaultSize,
      wxTE_MULTILINE | wxTE_READONLY);
  log_sink_ = std::make_unique<LogWindowSink>(log_window_);

  auto* sizer = new wxBoxSizer(wxVERTICAL);
  panel_->SetSizer(sizer);

  sizer->Add(search_term_box_, wxSizerFlags(0).Expand().Border(wxALL));
  sizer->Add(record_list_, wxSizerFlags(4).Expand().Border(wxALL));
  sizer->Add(log_window_, wxSizerFlags(1).Expand().Border(wxALL));

  SetInitialSize(FromDIP(wxSize(960, 540)));

  session_.SetFilterOptions(GetMenuFilterOptions());

  // Applied before the session starts, so the database is loaded or built
  // with them.
  if(settings_.mount_points) {
    session_.SetPreferredMountPoints(*settings_.mount_points);
  }
  session_.SetIndexSettings(settings_.index);

  // Before the frame is shown, so it opens where it was. A position on a
  // display that's no longer connected is ignored.
  if(!settings_.window_geometry.empty()) {
    RestoreToGeometry(MapGeometryStore(settings_.window_geometry));
  }

#if wxUSE_STATUSBAR
  UpdateStatusOperation("Idle");
  UpdateStatusSearchOptions();
  UpdateStatusObjects();
  UpdateStatusSelection();
  UpdateStatusSearchTime();
  UpdateStatusMemory();
  memory_timer_->Start(kMemoryUpdateIntervalMs);
#endif

  // Defer the discovery process until the event loop starts so the UI
  // can render immediately before status bar updates begin.
  CallAfter([this] { session_.Start(); });
}

MainFrame::~MainFrame() {
  memory_timer_->Stop();
  // Resizing a column saves its width, but not every port says when that's
  // done, so they're saved again here, while the list still exists.
  settings_.columns = record_list_->GetColumnLayout();
  settings_.window_geometry.clear();
  MapGeometryStore store(settings_.window_geometry);
  SaveGeometry(store);
  settings_.Save();
  session_.Shutdown();
  session_.SaveChanges();
}

void MainFrame::OnQuit(wxCommandEvent& /*event*/) {
  Close(true);
}

void MainFrame::OnAbout(wxCommandEvent& /*event*/) {
  wxAboutDialogInfo info;
  info.SetName("Fission");
  info.SetDescription(_("Finds files and folders by name, instantly."));
  info.SetCopyright("Copyright (c) 2026 Christopher Glover");
  info.SetLicence(_("Licensed under the Apache License, Version 2.0."));
  wxAboutBox(info, this);
}

void MainFrame::OnSearchTextChanged(wxCommandEvent& event) {
  session_.SetSearchTerm(event.GetString().utf8_string());
}

void MainFrame::OnClickRecordListColumn(wxListEvent& event) {
  if(auto const attribute = record_list_->AttributeAt(event.GetColumn())) {
    session_.SortBy(*attribute);
  }
}

void MainFrame::OnToggleLogWindow(wxCommandEvent& event) {
  log_window_->Show(event.IsChecked());
  log_window_->Clear();
  panel_->Layout();
}

void MainFrame::OnClickOptions(wxCommandEvent& /*event*/) {
  auto const& system_volumes = session_.GetSystemVolumes();
  OptionsDialog options(this);
  options.SetVolumeInfo(system_volumes, session_.GetSelectedVolumes());
  {
    auto const db = session_.GetDatabase().reader();
    options.SetIndexSettings(
        session_.GetIndexSettings(),
        db->file_count(),
        db->directory_count());
  }
  options.SetSizeScale(settings_.size_scale);
  if(options.ShowModal() == wxID_OK) {
    session_.SetSelectedVolumes(options.GetCheckedVolumes());
    session_.SetIndexSettings(options.GetIndexSettings());

    if(options.ResetColumnsRequested()) {
      settings_.columns = fission::ui::RecordListLayout();
      record_list_->SetColumnLayout(settings_.columns);
    }
    settings_.size_scale = options.GetSizeScale();
    record_list_->SetSizeScale(settings_.size_scale);

    settings_.mount_points = session_.GetSelectedMountPoints();
    settings_.index = session_.GetIndexSettings();
    settings_.Save();
  }
}

void MainFrame::OnToggleSearchOption(wxCommandEvent& /*event*/) {
  session_.SetFilterOptions(GetMenuFilterOptions());

#if wxUSE_STATUSBAR
  UpdateStatusSearchOptions();
#endif
}

DatabaseOperator::FilterOptions MainFrame::GetMenuFilterOptions() const {
  DatabaseOperator::FilterOptions options;
  options.files = GetMenuBar()->IsChecked(IDM_SEARCH_FILES);
  options.directories = GetMenuBar()->IsChecked(IDM_SEARCH_DIRECTORIES);
  options.paths = GetMenuBar()->IsChecked(IDM_SEARCH_PATHS);
  options.case_sensitive = GetMenuBar()->IsChecked(IDM_SEARCH_CASESENSITIVE);
  options.regex = GetMenuBar()->IsChecked(IDM_SEARCH_REGEX);
  return options;
}

void MainFrame::OnTimer(wxTimerEvent& event) {
  if(&event.GetTimer() == change_poll_timer_) {
    if(poll_timer_callback_) {
      auto cb = std::move(poll_timer_callback_);
      cb();
    }
  }
  else if(&event.GetTimer() == memory_timer_) {
#if wxUSE_STATUSBAR
    UpdateStatusMemory();
#endif
  }
  else {
    event.Skip();
  }
}

void MainFrame::OnSelectionChanged(wxListEvent& /*event*/) {
#if wxUSE_STATUSBAR
  UpdateStatusSelection();
#endif
}

#if wxUSE_STATUSBAR
void MainFrame::UpdateStatusOperation(wxString const& op) {
  SetStatusText(op.empty() ? wxString("Idle") : op, Field_Status);
}

void MainFrame::UpdateStatusSearchOptions() {
  auto const options = session_.GetFilterOptions();
  wxString const text = wxString::Format(
      "[%c %c %c %c %c]",
      options.files ? 'F' : '-',
      options.directories ? 'D' : '-',
      options.paths ? 'P' : '-',
      options.case_sensitive ? 'C' : '-',
      options.regex ? 'R' : '-');
  SetStatusText(text, Field_Options);
}

void MainFrame::UpdateStatusObjects() {
  std::size_t filtered_count = 0;
  std::size_t total_count = 0;
  {
    auto db = session_.GetDatabase().reader();
    total_count = db->file_count() + db->directory_count();
    filtered_count = session_.GetView().get(db).size();
  }

  wxString text;
  if(filtered_count == total_count) {
    text = wxString::Format(
        "%s objects",
        wxNumberFormatter::ToString(static_cast<long long>(filtered_count)));
  }
  else {
    text = wxString::Format(
        "%s / %s objects",
        wxNumberFormatter::ToString(static_cast<long long>(filtered_count)),
        wxNumberFormatter::ToString(static_cast<long long>(total_count)));
  }
  SetStatusText(text, Field_Objects);
}

void MainFrame::UpdateStatusSelection() {
  auto const stats = record_list_->GetSelectionStats();
  wxString text;
  if(stats.count > 0) {
    wxString const count_str = wxNumberFormatter::ToString(stats.count);
    wxString const item_label = (stats.count == 1) ? "item" : "items";
    if(stats.items_with_size > 0) {
      text = wxString::Format(
          "%s %s selected (%s)",
          count_str,
          item_label,
          FormatByteSize(stats.total_size));
    }
    else {
      text = wxString::Format("%s %s selected", count_str, item_label);
    }
  }
  SetStatusText(text, Field_Selection);
}

void MainFrame::UpdateStatusSearchTime() {
  auto duration = session_.GetLastSearchDuration();
  wxString text;
  if(duration) {
    double seconds = std::chrono::duration<double>(*duration).count();
    text = wxString::Format("%.3fs", seconds);
  }
  SetStatusText(text, Field_SearchTime);
}

// The field shows the total and the database's share; the tooltip breaks the
// total down by category. Untracked is whatever the categories don't
// account for, such as memory from malloc.
void MainFrame::UpdateStatusMemory() {
  using fission::ui::MemoryCategory;
  auto const total = get_process_memory_usage();
  if(!total) {
    SetStatusText(wxString(), Field_Memory);
    GetStatusBar()->UnsetToolTip();
    return;
  }

  auto const category_bytes = [](MemoryCategory category) {
    return static_cast<std::uint64_t>(
        std::max<std::int64_t>(fission::ui::memory_category_bytes(category), 0));
  };

  wxString tooltip = wxString::Format("Memory: %s", FormatByteSize(*total));
  std::uint64_t tracked = 0;
  for(MemoryCategory category : fission::ui::kMemoryCategories) {
    std::uint64_t const bytes = category_bytes(category);
    tracked += bytes;
    std::string_view const name = fission::ui::memory_category_name(category);
    tooltip += wxString::Format(
        "\n%s: %s",
        wxString::FromUTF8(name.data(), name.size()),
        FormatByteSize(bytes));
  }
  std::uint64_t const untracked = *total > tracked ? *total - tracked : 0;
  tooltip += wxString::Format("\nuntracked: %s", FormatByteSize(untracked));

  SetStatusText(
      wxString::Format(
          "%s (fsdb %s)",
          FormatByteSize(*total),
          FormatByteSize(category_bytes(MemoryCategory::Fsdb))),
      Field_Memory);
  GetStatusBar()->SetToolTip(tooltip);
}
#endif

// ----------------------------------------------------------------------------
// FissionSessionProvider integration
// ----------------------------------------------------------------------------

// Taken by value because other definitions keep f. CallAfter takes it by
// const reference, so here it's copied either way.
// NOLINTNEXTLINE(performance-unnecessary-value-param)
void FissionSessionProvider::Post(std::function<void()> f) {
  static_cast<MainFrame*>(this)->CallAfter(f);
}

void FissionSessionProvider::SetStatus(std::string_view status) {
#if wxUSE_STATUSBAR
  static_cast<MainFrame*>(this)->UpdateStatusOperation(
      wxString::FromUTF8(status.data(), status.size()));
#endif
}

void FissionSessionProvider::ShowError(std::string_view message) {
  auto* frame = static_cast<MainFrame*>(this);
  wxMessageDialog prompt(frame, wxString::FromUTF8(message.data(), message.size()));
  prompt.ShowModal();
}

void FissionSessionProvider::FatalError(std::string_view message) {
  ShowError(message);
  exit(1); // NOLINT(concurrency-mt-unsafe)
}

void FissionSessionProvider::ViewUpdated() {
  auto* frame = static_cast<MainFrame*>(this);
  auto const& session = frame->session_;
  // After sorting, the list goes back to the start, as sorting is nearly
  // always to see what comes first: the newest or the largest.
  bool const sort_changed = frame->record_list_->ShowSortIndicatorFor(
      session.GetSortColumn(),
      session.IsSortAscending());
  frame->record_list_->HandleDataViewUpdated(
      session.GetDatabase(),
      session.GetView(),
      session.IsSortAscending(),
      sort_changed ? RecordListView::ScrollTo::Start
                   : RecordListView::ScrollTo::SameRecord);
#if wxUSE_STATUSBAR
  frame->UpdateStatusObjects();
  frame->UpdateStatusSelection();
  frame->UpdateStatusSearchTime();
#endif
}

void FissionSessionProvider::ViewChanged(fsdb::ViewChanges const& changes) {
  auto* frame = static_cast<MainFrame*>(this);
  frame->record_list_->HandleViewChanged(changes);
#if wxUSE_STATUSBAR
  frame->UpdateStatusObjects();
  frame->UpdateStatusSelection();
#endif
}

void FissionSessionProvider::ScheduleTimer(
    std::chrono::milliseconds delay,
    std::function<void()> callback) {
  auto* frame = static_cast<MainFrame*>(this);
  frame->poll_timer_callback_ = std::move(callback);
  frame->change_poll_timer_->StartOnce(static_cast<int>(delay.count()));
}

void FissionSessionProvider::CancelTimer() {
  auto* frame = static_cast<MainFrame*>(this);
  frame->poll_timer_callback_ = nullptr;
  frame->change_poll_timer_->Stop();
}
