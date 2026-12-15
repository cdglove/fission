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
#include "RecordListView.hpp"

#include <wx/artprov.h>
#include <wx/clipbrd.h>
#include <wx/dataobj.h>
#include <wx/datetime.h>
#include <wx/intl.h>
#include <wx/menu.h>
#include <wx/rearrangectrl.h>
#include <wx/uilocale.h>
#include <wx/utils.h>
#include <wx/wupdlock.h>

#include <algorithm>
#include <boost/filesystem/operations.hpp>
#include <ctime>
#include <functional>
#include <iterator>
#include <limits>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "fsdb/PathStat.hpp"

#if FISSION_USE_FILEICONSTABLE
#  include <wx/dirctrl.h>
#endif

#include "fission/ui/DatabaseOperator.hpp"
#include "fission/ui/MemoryCategory.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/RecordAttribute.hpp"
#include "fsdb/SynchronisedDatabase.hpp"

#if FISSION_USE_EXPLORER_CONTEXT_MENU
// Asio defines WIN32_LEAN_AND_MEAN, so windows.h leaves this out.
#  include <shellapi.h>
#  include <shlobj.h>
#  include <shobjidl.h>

#  include <boost/scope_exit.hpp>

#  include "ComPtr.hpp"
#  include "fission/ui/Utility.hpp"
#endif

// RecordViewCacheProvider integration.
void RecordViewCacheProvider::Post(std::function<void()> f) {
  // The cache's continuations run here, on the UI thread.
  static_cast<RecordListView*>(this)->CallAfter([f = std::move(f)] {
    fission::ui::MemoryCategoryScope scope(fission::ui::MemoryCategory::RecordView);
    f();
  });
}

void RecordViewCacheProvider::RowsUpdated() {
  static_cast<RecordListView*>(this)->Refresh();
}

// clang-format off
wxBEGIN_EVENT_TABLE(RecordListView, wxListView)
  EVT_LIST_CACHE_HINT(wxID_ANY, RecordListView::OnCacheHint)
  EVT_LIST_COL_CLICK(wxID_ANY, RecordListView::OnClickListColumn)
  EVT_LIST_COL_RIGHT_CLICK(wxID_ANY, RecordListView::OnColumnRightClick)
  EVT_LIST_COL_END_DRAG(wxID_ANY, RecordListView::OnColumnEndDrag)
  EVT_CONTEXT_MENU(RecordListView::OnContextMenu)
wxEND_EVENT_TABLE();
// clang-format on

namespace {

enum ContextMenuId : int {
  RecordListCm_Open = wxID_HIGHEST,
#if FISSION_USE_EXPLORER_CONTEXT_MENU
  RecordListCm_QueryFirst = 1,
  RecordListCm_QueryLast = 0x6FFF,
#endif
  RecordListCm_OpenPath,
  RecordListCm_CopyFullPath,
};

enum IconId : int {
#if FISSION_USE_FILEICONSTABLE
  Icon_Volume = wxFileIconsTable::drive,
  Icon_Directory = wxFileIconsTable::folder,
  Icon_File = wxFileIconsTable::file,
#else
  Icon_Volume = 0,
  Icon_Directory,
  Icon_File,
#endif
};

wxString ToWxString(boost::filesystem::path const& p) {
#ifdef _WIN32
  return {p.c_str(), p.size()};
#else
  if(p.empty()) {
    return {};
  }
  if(wxString s = wxString::FromUTF8(p.c_str(), p.size()); !s.empty()) {
    return s;
  }
  // Fall back to Latin-1 if a POSIX filename contains non-UTF-8 bytes so the
  // row still displays rather than turning blank.
  return {p.c_str(), wxConvISO8859_1, p.size()};
#endif
}

wxString ColumnTitle(fsdb::RecordAttribute attribute) {
  switch(attribute) {
    case fsdb::RecordAttribute::Name:
      return _("Name");
    case fsdb::RecordAttribute::Path:
      return _("Path");
    case fsdb::RecordAttribute::Size:
      return _("Size");
    case fsdb::RecordAttribute::ModifiedDate:
      return _("Date modified");
    case fsdb::RecordAttribute::CreatedDate:
      return _("Date created");
    case fsdb::RecordAttribute::AccessedDate:
      return _("Date accessed");
    default:
      return {};
  }
}

// The time in the user's short date and time formats, e.g. "24/11/2026
// 14:05:09" in en-GB.
wxString FormatTime(std::time_t t) {
  // The locale is set once at startup, so the format can be too. Building it
  // from wxUILocale, rather than passing "%x %X" to strftime, takes it from
  // the OS's regional settings rather than the C runtime's locale.
  static wxString const format =
      wxUILocale::GetCurrent().GetInfo(wxLOCALE_SHORT_DATE_FMT) + " " +
      wxUILocale::GetCurrent().GetInfo(wxLOCALE_TIME_FMT);
  return wxDateTime(t).Format(format);
}

// The ids of the header menu's items. Those for the columns are offset by
// the attribute's place in kRecordListAttributes.
enum HeaderMenuId : int {
  HeaderMenu_ArrangeColumns = 1,
  HeaderMenu_ResetColumns,
  HeaderMenu_FirstColumn,
};

#if FISSION_USE_EXPLORER_CONTEXT_MENU
HRESULT GetUIObjectOfFile(
    HWND hwnd,
    boost::filesystem::path const& path,
    ComPtr<IContextMenu>& pv) {
  pv = nullptr;
  HRESULT hr;
  LPITEMIDLIST pidl;
  SFGAOF sfgao;
  if(SUCCEEDED(
         hr = SHParseDisplayName(path.native().c_str(), nullptr, &pidl, 0, &sfgao))) {
    BOOST_SCOPE_EXIT(pidl) {
      CoTaskMemFree(pidl);
    };
    ComPtr<IShellFolder> psf;
    LPCITEMIDLIST pid_child;
    if(SUCCEEDED(hr = SHBindToParent(pidl, BOOST_IID_PPV_ARGS(&psf), &pid_child))) {
      hr = psf->GetUIObjectOf(
          hwnd,
          1,
          &pid_child,
          IID_IContextMenu,
          nullptr,
          com_ref(&pv));
    }
  }
  return hr;
}
#endif

} // namespace

RecordListView::RecordListView()
    : cache_(this) {
}

RecordListView::RecordListView(
    wxWindow* parent,
    wxWindowID winid,
    const wxPoint& pos,
    const wxSize& size,
    long style,
    const wxValidator& validator,
    const wxString& name)
    : wxListView(
          parent,
          winid,
          pos,
          size,
          style | wxLC_VIRTUAL | wxLC_REPORT | wxLC_VRULES,
          validator,
          name)
    , cache_(this) {
#if FISSION_USE_FILEICONSTABLE
  SetImageList(wxTheFileIconsTable->GetSmallImageList(), wxIMAGE_LIST_SMALL);
#else
  wxVector<wxBitmapBundle> icons;
  // wxART_MENU isn't really what we want, but it gives icons that are the right
  // size, so we'll go with it for now.
  icons.push_back(wxArtProvider::GetBitmapBundle(wxART_HARDDISK, wxART_MENU));
  icons.push_back(wxArtProvider::GetBitmapBundle(wxART_FOLDER, wxART_MENU));
  icons.push_back(wxArtProvider::GetBitmapBundle(wxART_NORMAL_FILE, wxART_MENU));
  SetSmallImages(icons);
#endif
}

RecordListView::~RecordListView() {
  cache_.Shutdown();
}

namespace {

// Restoring more selected rows than this after the view changes isn't worth
// the time it takes.
constexpr long kMaxRestoredSelection = 1000;

// Where the record at position is after an edit, or nothing if the edit
// removed it.
std::optional<std::size_t> after_edit(std::size_t position, fsdb::ViewEdit const& edit) {
  switch(edit.kind) {
    case fsdb::ViewEdit::Kind::Inserted:
      return edit.position <= position ? position + 1 : position;
    case fsdb::ViewEdit::Kind::Removed:
      if(edit.position == position) {
        return std::nullopt;
      }
      return edit.position < position ? position - 1 : position;
    case fsdb::ViewEdit::Kind::Updated:
      break;
  }
  return position;
}

} // namespace

RecordListView::ShownRows RecordListView::CurrentRows() const {
  ShownRows rows;
  if(GetItemCount() == 0) {
    return rows;
  }
  rows.top = GetTopItem();
  rows.focused = GetFocusedItem();
  for(long row = GetFirstSelected();
      row != -1 && static_cast<long>(rows.selected.size()) < kMaxRestoredSelection;
      row = GetNextSelected(row)) {
    rows.selected.push_back(row);
  }
  return rows;
}

void RecordListView::HandleDataViewUpdated(
    fsdb::SynchronisedDatabase const& db,
    fsdb::SynchronisedView const& synchronised_view,
    bool ascending,
    ScrollTo scroll) {
  fission::ui::MemoryCategoryScope const scope(
      fission::ui::MemoryCategory::RecordView);
  // The view may hold different records now, so the rows shown are kept by
  // their records, from the cache, which is still of the old view.
  ShownRows const rows = CurrentRows();
  auto const record_at = [this](long row) -> std::optional<fsdb::Record> {
    return row == -1 ? std::nullopt : cache_.CachedRecord(row);
  };
  std::optional<fsdb::Record> const top = record_at(rows.top);
  std::optional<fsdb::Record> const focused = record_at(rows.focused);
  std::vector<fsdb::Record> selected;
  for(long row : rows.selected) {
    if(auto rec = record_at(row)) {
      selected.push_back(*rec);
    }
  }

  db_ = &db;
  view_ = &synchronised_view;
  ascending_ = ascending;
  cache_.SetDataView(&db, &synchronised_view, ascending);

  std::size_t count = 0;
  Shown shown;
  {
    auto const reader = db.reader();
    fsdb::View const& view = synchronised_view.get(reader);
    count = view.size();
    if(scroll == ScrollTo::Start) {
      if(count > 0) {
        shown.top = ascending ? 0 : count - 1;
      }
    }
    else if(top) {
      shown.top = view.position(*top);
    }
    if(scroll == ScrollTo::SameRecord && !shown.top && rows.top != -1 && count > 0) {
      // The record isn't in the view, so the same row is shown at the top.
      shown.top = ToPosition(
          std::min<long>(rows.top, static_cast<long>(count) - 1),
          count);
    }
    if(focused) {
      shown.focused = view.position(*focused);
    }
    for(fsdb::Record rec : selected) {
      if(auto at = view.position(rec)) {
        shown.selected.push_back(*at);
      }
    }
  }
  Show(count, shown);
}

void RecordListView::HandleViewChanged(fsdb::ViewChanges const& changes) {
  fission::ui::MemoryCategoryScope const scope(
      fission::ui::MemoryCategory::RecordView);
  if(!db_ || !view_) {
    return;
  }
  if(changes.reset) {
    HandleDataViewUpdated(*db_, *view_, ascending_);
    return;
  }

  // Where the rows shown were in the view, moved by each edit in turn.
  ShownRows const rows = CurrentRows();
  auto const old_count = static_cast<std::size_t>(GetItemCount());
  Shown shown;
  if(rows.top != -1) {
    shown.top = ToPosition(rows.top, old_count);
  }
  if(rows.focused != -1) {
    shown.focused = ToPosition(rows.focused, old_count);
  }
  for(long row : rows.selected) {
    shown.selected.push_back(ToPosition(row, old_count));
  }
  for(fsdb::ViewEdit const& edit : changes.edits) {
    if(shown.top) {
      // If the top row goes, the one after it takes its place.
      shown.top = after_edit(*shown.top, edit).value_or(*shown.top);
    }
    if(shown.focused) {
      shown.focused = after_edit(*shown.focused, edit);
    }
    std::vector<std::size_t> kept;
    kept.reserve(shown.selected.size());
    for(std::size_t at : shown.selected) {
      if(auto moved = after_edit(at, edit)) {
        kept.push_back(*moved);
      }
    }
    shown.selected = std::move(kept);
  }

  std::size_t count = 0;
  {
    auto reader = db_->reader();
    count = view_->get(reader).size();
  }
  // The rows cached are rebuilt from the view, keeping what was fetched for
  // them.
  cache_.SetDataView(db_, view_, ascending_);
  Show(count, shown);
}

std::size_t RecordListView::ToPosition(long row, std::size_t count) const {
  return ascending_ ? static_cast<std::size_t>(row)
                    : count - 1 - static_cast<std::size_t>(row);
}

long RecordListView::ToRow(std::size_t position, std::size_t count) const {
  return static_cast<long>(ascending_ ? position : count - 1 - position);
}

void RecordListView::Show(std::size_t count, Shown const& shown) {
  // Drawn once, at the end, rather than at each step. Freezing doesn't hold
  // back drawing on macOS, but nothing below waits for a paint.
  wxWindowUpdateLocker const freeze(this);
  if(GetItemCount() > 0) {
    SetItemState(-1, 0, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED);
  }
  if(std::cmp_not_equal(GetItemCount(), count)) {
    SetItemCount(static_cast<long>(count));
#ifndef __WXMSW__
    // The generic control lays itself out again after the count changes, but
    // only when it's next idle, and a paint before then draws nothing, which
    // shows as the whole list blinking. Laying it out now, while drawing is
    // frozen, means the next paint draws the rows.
    OnInternalIdle();
#endif
  }
  if(count == 0) {
    Refresh();
    return;
  }
  for(std::size_t at : shown.selected) {
    if(at < count) {
      Select(ToRow(at, count));
    }
  }
  if(shown.focused && *shown.focused < count) {
    Focus(ToRow(*shown.focused, count));
  }
  if(shown.top) {
    // In descending order the top row is the last of those shown, counting
    // from the end of the view.
    ScrollToTop(ToRow(std::min(*shown.top, count - 1), count));
  }
  long const top = GetTopItem();
  RefreshItems(
      top,
      std::min<long>(top + GetCountPerPage(), static_cast<long>(count) - 1));
}

void RecordListView::ScrollToTop(long row) {
  // The generic control works out how far it can scroll when it next lays
  // itself out, which counting the rows per page makes it do now.
  GetCountPerPage();
  long const top = GetTopItem();
  if(row == top) {
    return;
  }
  wxRect rect;
  if(!GetItemRect(top, rect) || rect.height <= 0) {
    return;
  }
  // Both the generic control and the native one on Windows take pixels.
  ScrollList(0, static_cast<int>((row - top) * rect.height));
}

RecordListView::SelectionStats RecordListView::GetSelectionStats() const {
  SelectionStats stats;
  stats.count = GetSelectedItemCount();
  if(stats.count == 0 || !db_ || !view_) {
    return stats;
  }

  auto const db = db_->reader();
  auto const& view = view_->get(db);
  if(view.empty()) {
    return stats;
  }

  bool const has_file_size = db->file_columns().has_size();
  bool const has_dir_size = db->directory_columns().has_size();

  long item = GetFirstSelected();
  while(item != -1) {
    if(item >= 0 && static_cast<std::size_t>(item) < view.size()) {
      fsdb::Record rec;
      if(ascending_) {
        rec = *(view.begin() + item);
      }
      else {
        auto reversed = view | std::views::reverse;
        rec = *(reversed.begin() + item);
      }

      if(rec.is_file() ? has_file_size : has_dir_size) {
        stats.total_size += rec.size(*db);
        stats.items_with_size++;
      }
    }
    item = GetNextSelected(item);
  }

  return stats;
}

void RecordListView::SetDatabaseOperator(DatabaseOperator* db_operator) {
  db_operator_ = db_operator;
  cache_.SetDatabaseOperator(db_operator);
}

wxString RecordListView::OnGetItemText(long item, long column) const {
  fission::ui::MemoryCategoryScope const scope(
      fission::ui::MemoryCategory::RecordView);
  auto const& row_data = cache_.GetRow(item);

  if(column < 0 || static_cast<std::size_t>(column) >= shown_.size()) {
    return "";
  }
  switch(shown_[column]) {
    case fsdb::RecordAttribute::Name:
      return ToWxString(row_data.name);
    case fsdb::RecordAttribute::Path:
      return ToWxString(row_data.parent_path);
    case fsdb::RecordAttribute::Size:
      if(!row_data.size) {
        return "";
      }
      return FormatByteSize(*row_data.size, size_scale_);
    case fsdb::RecordAttribute::ModifiedDate:
      return row_data.modified ? FormatTime(*row_data.modified) : wxString();
    case fsdb::RecordAttribute::CreatedDate:
      return row_data.created ? FormatTime(*row_data.created) : wxString();
    case fsdb::RecordAttribute::AccessedDate:
      return row_data.accessed ? FormatTime(*row_data.accessed) : wxString();
    default:
      BOOST_ASSERT(false);
      return "";
  }
}

int RecordListView::OnGetItemImage(long item) const {
  fission::ui::MemoryCategoryScope const scope(
      fission::ui::MemoryCategory::RecordView);
  auto const& row_data = cache_.GetRow(item);

  // The database knows what each record is. The filesystem isn't asked: only
  // the daemon reads it, as the UI process may not have permission to.
  if(row_data.record.is_directory()) {
    return Icon_Directory;
  }

  wxString ext;
  if(row_data.name.has_extension()) {
    ext = ToWxString(row_data.name.extension());
  }

  if(ext.empty()) {
    return Icon_File;
  }

#if FISSION_USE_FILEICONSTABLE
  return wxTheFileIconsTable->GetIconID({ext.c_str(), ext.size()});
#else
  return Icon_File;
#endif
}

#if FISSION_USE_EXPLORER_CONTEXT_MENU
bool RecordListView::MSWHandleMessage(
    WXLRESULT* result,
    WXUINT message,
    WXWPARAM wParam,
    WXLPARAM lParam) {
  if(context_submenu3_) {
    if(SUCCEEDED(
           context_submenu3_->HandleMenuMsg2(message, wParam, lParam, result))) {
      return true;
    }
  }
  else if(context_submenu2_) {
    if(SUCCEEDED(context_submenu2_->HandleMenuMsg(message, wParam, lParam))) {
      *result = 0;
      return true;
    }
  }

  return wxListView::MSWHandleMessage(result, message, wParam, lParam);
}
#endif

void RecordListView::OnCacheHint(wxListEvent& event) {
  fission::ui::MemoryCategoryScope scope(fission::ui::MemoryCategory::RecordView);
  cache_.OnCacheHint(event.GetCacheFrom(), event.GetCacheTo());
}

void RecordListView::OnClickListColumn(wxListEvent& event) {
  event.Skip();
}

void RecordListView::SetColumnLayout(fission::ui::RecordListLayout const& layout) {
  layout_ = layout;
  shown_ = layout_.visible();
  wxWindowUpdateLocker const freeze(this);
  DeleteAllColumns();
  for(fsdb::RecordAttribute const attribute : shown_) {
    auto const& columns = layout_.columns();
    auto const column = std::ranges::find(
        columns,
        attribute,
        &fission::ui::RecordListColumn::attribute);
    AppendColumn(
        ColumnTitle(attribute),
        attribute == fsdb::RecordAttribute::Size ? wxLIST_FORMAT_RIGHT
                                                 : wxLIST_FORMAT_LEFT,
        FromDIP(column->width));
  }
  ShowSortIndicatorFor(sort_attribute_, sort_ascending_);
  Refresh();
}

fission::ui::RecordListLayout RecordListView::GetColumnLayout() const {
  fission::ui::RecordListLayout layout = layout_;
  for(std::size_t i = 0; i < shown_.size(); ++i) {
    layout.set_width(shown_[i], ToDIP(GetColumnWidth(static_cast<int>(i))));
  }
  return layout;
}

void RecordListView::SetColumnLayoutChangedHandler(std::function<void()> handler) {
  layout_changed_ = std::move(handler);
}

void RecordListView::SetSizeScale(ByteSizeScale scale) {
  if(scale != size_scale_) {
    size_scale_ = scale;
    Refresh();
  }
}

std::optional<fsdb::RecordAttribute> RecordListView::AttributeAt(long column) const {
  if(column < 0 || static_cast<std::size_t>(column) >= shown_.size()) {
    return std::nullopt;
  }
  return shown_[column];
}

bool RecordListView::ShowSortIndicatorFor(fsdb::RecordAttribute attribute, bool ascending) {
  bool const changed = attribute != sort_attribute_ || ascending != sort_ascending_;
  sort_attribute_ = attribute;
  sort_ascending_ = ascending;
  if(auto const position = layout_.position(attribute)) {
    ShowSortIndicator(static_cast<int>(*position), ascending);
  }
  else {
    RemoveSortIndicator();
  }

#ifndef __WXMSW__
  // The generic control's header puts a right-aligned label where it draws
  // the sort arrow, so the Size column's label is padded on the right while
  // the column's sorted.
  if(auto const position = layout_.position(fsdb::RecordAttribute::Size)) {
    wxString title = ColumnTitle(fsdb::RecordAttribute::Size);
    if(attribute == fsdb::RecordAttribute::Size) {
      // The generic renderer leaves 12 DIPs for the arrow, which the label
      // keeps clear of with a little to spare.
      int const arrow_space = FromDIP(16);
      wxString padding;
      // Capped, in case the font gives the space no width.
      while(GetTextExtent(padding).x < arrow_space && padding.length() < 16) {
        padding += wxUniChar(0x2009); // Thin space.
      }
      title += padding;
    }
    wxListItem item;
    item.SetMask(wxLIST_MASK_TEXT);
    item.SetText(title);
    SetColumn(static_cast<int>(*position), item);
  }
#endif
  return changed;
}

void RecordListView::ChangeColumnLayout(fission::ui::RecordListLayout const& layout) {
  SetColumnLayout(layout);
  if(layout_changed_) {
    layout_changed_();
  }
}

void RecordListView::OnColumnRightClick(wxListEvent& /*event*/) {
  wxMenu menu;
  auto const& columns = layout_.columns();
  for(std::size_t i = 0; i < columns.size(); ++i) {
    int const id = HeaderMenu_FirstColumn + static_cast<int>(i);
    menu.AppendCheckItem(id, ColumnTitle(columns[i].attribute));
    menu.Check(id, columns[i].visible);
  }
  // The last visible column can't be hidden.
  if(shown_.size() == 1) {
    if(auto const position = std::ranges::find(
           columns,
           shown_.front(),
           &fission::ui::RecordListColumn::attribute);
       position != columns.end()) {
      menu.Enable(
          HeaderMenu_FirstColumn + static_cast<int>(position - columns.begin()),
          false);
    }
  }
  menu.AppendSeparator();
  menu.Append(HeaderMenu_ArrangeColumns, _("Arrange columns..."));
  menu.Append(HeaderMenu_ResetColumns, _("Reset columns"));

  int const chosen = GetPopupMenuSelectionFromUser(menu);
  if(chosen == HeaderMenu_ArrangeColumns) {
    ShowArrangeColumnsDialog();
  }
  else if(chosen == HeaderMenu_ResetColumns) {
    ChangeColumnLayout(fission::ui::RecordListLayout());
  }
  else if(
      chosen >= HeaderMenu_FirstColumn &&
      chosen < HeaderMenu_FirstColumn + static_cast<int>(columns.size())) {
    fission::ui::RecordListLayout layout = GetColumnLayout();
    auto const attribute = columns[chosen - HeaderMenu_FirstColumn].attribute;
    layout.set_visible(attribute, !layout.is_visible(attribute));
    ChangeColumnLayout(layout);
  }
}

void RecordListView::ShowArrangeColumnsDialog() {
  // Items are in the layout's order. The dialog gives the new order, with
  // hidden columns as the complement of their index. The columns keep the
  // widths they have now.
  fission::ui::RecordListLayout const current = GetColumnLayout();
  auto const& columns = current.columns();
  wxArrayString items;
  wxArrayInt order;
  for(std::size_t i = 0; i < columns.size(); ++i) {
    items.push_back(ColumnTitle(columns[i].attribute));
    int const index = static_cast<int>(i);
    order.push_back(columns[i].visible ? index : ~index);
  }
  wxRearrangeDialog dialog(
      this,
      _("Choose the columns to show, and their order:"),
      _("Arrange Columns"),
      order,
      items);
  if(dialog.ShowModal() != wxID_OK) {
    return;
  }
  std::vector<fission::ui::RecordListColumn> arranged;
  for(int const entry : dialog.GetOrder()) {
    fission::ui::RecordListColumn column =
        columns[static_cast<std::size_t>(entry >= 0 ? entry : ~entry)];
    column.visible = entry >= 0;
    arranged.push_back(column);
  }
  ChangeColumnLayout(fission::ui::RecordListLayout(arranged));
}

void RecordListView::OnColumnEndDrag(wxListEvent& event) {
  event.Skip();
  // Some ports send this before the column has its new width.
  CallAfter([this] {
    layout_ = GetColumnLayout();
    if(layout_changed_) {
      layout_changed_();
    }
  });
}

void RecordListView::OnContextMenu(wxContextMenuEvent& event) {
  int hit_flags = 0;
  auto const client_pos = GetMainWindowOfCompositeControl()->ScreenToClient(
      event.GetPosition());
  auto const hit_item = HitTest(client_pos, hit_flags);
  if(hit_item == wxNOT_FOUND) {
    return;
  }

  auto const& row_data = cache_.GetRow(hit_item);
#if FISSION_USE_EXPLORER_CONTEXT_MENU
  ShowExplorerContextMenu(event.GetPosition());
#else
  wxMenu menu;
  menu.Append(RecordListCm_Open, "Open");
  menu.Append(RecordListCm_OpenPath, "Open Path");
  menu.Append(RecordListCm_CopyFullPath, "Copy Full Path to Clipboard");
  menu.AppendSeparator();

  int const selected_item = GetPopupMenuSelectionFromUser(menu, client_pos);
  switch(selected_item) {
    case RecordListCm_Open: {
      wxLaunchDefaultApplication(ToWxString(row_data.full_path()));
      break;
    }
    case RecordListCm_OpenPath: {
      wxLaunchDefaultApplication(ToWxString(row_data.parent_path));
      break;
    }
    case RecordListCm_CopyFullPath: {
      wxClipboardLocker const locker;
      if(!locker) {
        break;
      }
      auto full_path = ToWxString(row_data.full_path());
      wxTheClipboard->SetData(new wxTextDataObject(full_path));
      break;
    }
    default:
      break;
  }
#endif
}

#if FISSION_USE_EXPLORER_CONTEXT_MENU
void RecordListView::ShowExplorerContextMenu(wxPoint screen_position) {
  std::vector<boost::filesystem::path> full_paths;
  full_paths.reserve(GetSelectedItemCount());
  long selected = GetFirstSelected();
  while(selected != -1) {
    auto const& row_data = cache_.GetRow(selected);
    full_paths.push_back(row_data.full_path());
    selected = GetNextSelected(selected);
  }

  // A single item gets the menu Explorer shows for it. Several get the
  // default context menu, which lacks some of what Explorer shows for them,
  // as how to get Explorer's menu for several items isn't worked out yet.
  // Without either, the menu only has Fission's own items.
  ComPtr<IContextMenu> context_menu;
  if(GetSelectedItemCount() == 1) {
    if(FAILED(GetUIObjectOfFile(GetHWND(), full_paths[0].native().c_str(), context_menu))) {
      LOG(WARNING) << "Couldn't get the context menu for "
                   << full_paths[0].string();
      context_menu.reset();
    }
  }
  else {
    ComHeapPtr<struct _ITEMIDLIST> ptr;
    for(std::size_t i = 0; i < full_paths.size(); ++i) {
      SHParseDisplayName(full_paths[i].native().c_str(), nullptr, addr(&ptr), 0, nullptr);
      context_menu_id_lists_.emplace_back(std::move(ptr));
    }

    std::vector<LPCITEMIDLIST> item_ptr_lists;
    std::ranges::transform(
        context_menu_id_lists_,
        std::back_inserter(item_ptr_lists),
        [](auto&& item) { return item.get(); });

    ComPtr<IShellFolder> desktop;
    SHGetDesktopFolder(addr(&desktop));

    DEFCONTEXTMENU menu_create_info = {};
    menu_create_info.hwnd = GetHWND();
    menu_create_info.psf = desktop.get();
    menu_create_info.cidl = item_ptr_lists.size();
    menu_create_info.apidl = item_ptr_lists.data();
    SHCreateDefaultContextMenu(&menu_create_info, BOOST_IID_PPV_ARGS(&context_menu));
  }

  HMENU hmenu = CreatePopupMenu();
  if(!hmenu) {
    LOG(WARNING) << "Couldn't create a context menu";
    return;
  }

  BOOST_SCOPE_EXIT(hmenu) {
    DestroyMenu(hmenu);
  };

  int context_menu_index = 0;
  if(context_menu) {
    if(FAILED(context_menu->QueryContextMenu(
           hmenu,
           context_menu_index++,
           RecordListCm_QueryFirst,
           RecordListCm_QueryLast,
           CMF_NORMAL | CMF_CANRENAME))) {
      LOG(WARNING) << "Couldn't fill the context menu";
      context_menu.reset();
    }
    else {
      context_menu->QueryInterface(BOOST_IID_PPV_ARGS(&context_submenu2_));
      context_menu->QueryInterface(BOOST_IID_PPV_ARGS(&context_submenu3_));
    }
  }

  InsertMenu(
      hmenu,
      context_menu_index++,
      MF_BYPOSITION | MF_STRING,
      RecordListCm_OpenPath,
      TEXT("Open Path"));

  InsertMenu(
      hmenu,
      context_menu_index++,
      MF_BYPOSITION | MF_STRING,
      RecordListCm_CopyFullPath,
      TEXT("Copy Full Path to Clipboard"));

  // Insert a separator if we don't already have one at this position.
  MENUITEMINFO menu_item_info = {};
  menu_item_info.cbSize = sizeof(MENUITEMINFO);
  // Tell GetMenuItemInfo to fetch the type, it's all we need.
  menu_item_info.fType = MIIM_FTYPE;
  if(GetMenuItemInfo(hmenu, 3, TRUE, &menu_item_info)) {
    if(menu_item_info.fType != MF_SEPARATOR) {
      InsertMenu(hmenu, 3, MF_BYPOSITION | MF_SEPARATOR, 0, nullptr);
    }
  }

  auto hwnd = GetHWND();
  POINT pt = {screen_position.x, screen_position.y};
  if(pt.x == -1 && pt.y == -1) {
    pt.x = pt.y = 0;
    ::ClientToScreen(hwnd, &pt);
  }

  int clicked_cmd = TrackPopupMenuEx(hmenu, TPM_RETURNCMD, pt.x, pt.y, hwnd, nullptr);
  context_submenu2_.reset();
  context_submenu3_.reset();
  context_menu_id_lists_.clear();

  if(clicked_cmd <= 0) {
    return;
  }

  if(clicked_cmd >= RecordListCm_QueryFirst &&
     clicked_cmd <= RecordListCm_QueryLast) {
    CMINVOKECOMMANDINFOEX info = {};
    info.cbSize = sizeof(info);
    info.fMask = CMIC_MASK_UNICODE | CMIC_MASK_PTINVOKE;
    if(GetKeyState(VK_CONTROL) < 0) {
      info.fMask |= CMIC_MASK_CONTROL_DOWN;
    }
    if(GetKeyState(VK_SHIFT) < 0) {
      info.fMask |= CMIC_MASK_SHIFT_DOWN;
    }
    info.hwnd = hwnd;
    info.lpVerb = MAKEINTRESOURCEA(clicked_cmd - RecordListCm_QueryFirst);
    info.lpVerbW = MAKEINTRESOURCEW(clicked_cmd - RecordListCm_QueryLast);
    info.nShow = SW_SHOWNORMAL;
    info.ptInvoke = pt;
    context_menu->InvokeCommand(reinterpret_cast<LPCMINVOKECOMMANDINFO>(&info));
  }
  else {
    switch(clicked_cmd) {
      case RecordListCm_OpenPath: {
        for(auto&& full_path : full_paths) {
          PIDLIST_ABSOLUTE idl = ILCreateFromPathW(full_path.native().c_str());
          SHOpenFolderAndSelectItems(idl, 0, 0, 0);
          ILFree(idl);
        }
        break;
      }
      case RecordListCm_CopyFullPath: {
        wxString path_strings;
        for(auto&& full_path : full_paths) {
          path_strings.Append(full_path.c_str());
          path_strings.Append("\n");
        }

        wxClipboardLocker lock;
        wxTheClipboard->Clear();
        wxTheClipboard->AddData(new wxTextDataObject(path_strings));
        break;
      }
    }
  }
}
#endif
