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
#ifndef FISSION_RECORDLISTVIEW_HPP
#define FISSION_RECORDLISTVIEW_HPP
#pragma once

#include <wx/listctrl.h>

#include <boost/filesystem/path.hpp>
#include <cstddef>
#include <ctime>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "ByteSize.hpp"
#include "fission/ui/DatabaseOperator.hpp"
#include "fission/ui/RecordListColumns.hpp"
#include "fission/ui/RecordViewCache.hpp"
#include "fsdb/RecordAttribute.hpp"
#include "fsdb/View.hpp"

#ifdef __WXMSW__
// Asio includes windows.h, whose macros rename wxWidgets functions declared
// in headers included after this.
#  include <wx/msw/winundef.h>
#endif

#ifndef FISSION_USE_FILEICONSTABLE
#  ifdef __WXMSW__
#    define FISSION_USE_FILEICONSTABLE 1
#  else
#    define FISSION_USE_FILEICONSTABLE 0
#  endif
#endif

#ifndef FISSION_USE_EXPLORER_CONTEXT_MENU
#  ifdef __WXMSW__
#    define FISSION_USE_EXPLORER_CONTEXT_MENU 1
#  else
#    define FISSION_USE_EXPLORER_CONTEXT_MENU 0
#  endif
#endif

#if FISSION_USE_EXPLORER_CONTEXT_MENU
#  include <boost/smart_ptr/intrusive_ptr.hpp>

#  include "ComPtr.hpp"
#endif

namespace fsdb {
class SynchronisedDatabase;
class SynchronisedView;
} // namespace fsdb

// Shows a view of the database's records as a list, with a column for each
// attribute in its RecordListLayout, reading the rows through a
// RecordViewCache.
class RecordListView
    : public wxListView
    , public RecordViewCacheProvider {
 public:
  RecordListView();
  explicit RecordListView(
      wxWindow* parent,
      wxWindowID winid = wxID_ANY,
      const wxPoint& pos = wxDefaultPosition,
      const wxSize& size = wxDefaultSize,
      long style = wxLC_REPORT,
      const wxValidator& validator = wxDefaultValidator,
      const wxString& name = wxASCII_STR(wxListCtrlNameStr));
  ~RecordListView() override;

  RecordListView(RecordListView const&) = delete;
  RecordListView& operator=(RecordListView const&) = delete;

  // Where the list scrolls to when its view is replaced.
  enum class ScrollTo {
    // The record that was at the top stays there, if it's in the view.
    SameRecord,
    // The first row, as after sorting, which is to see what comes first.
    Start,
  };

  // The view was replaced, or is shown in the other direction. The selected
  // rows stay selected if they're in the view.
  void HandleDataViewUpdated(
      fsdb::SynchronisedDatabase const& db,
      fsdb::SynchronisedView const& view,
      bool ascending,
      ScrollTo scroll = ScrollTo::SameRecord);
  // The view's records changed as listed. The rows shown move with them.
  void HandleViewChanged(fsdb::ViewChanges const& changes);
  // For fetching the attributes the database doesn't store.
  void SetDatabaseOperator(DatabaseOperator* db_operator);

  // The selected rows, for the status bar: how many, and the total size of
  // those with a known size.
  struct SelectionStats {
    long count = 0;
    std::uint64_t total_size = 0;
    long items_with_size = 0;
  };

  SelectionStats GetSelectionStats() const;

  // Replaces the columns with the layout's visible ones.
  void SetColumnLayout(fission::ui::RecordListLayout const& layout);
  // The layout, with the widths the columns have now.
  fission::ui::RecordListLayout GetColumnLayout() const;
  // Called after the user changes the layout from the header's menu, or
  // resizes a column.
  void SetColumnLayoutChangedHandler(std::function<void()> handler);
  // How the Size column shows sizes.
  void SetSizeScale(ByteSizeScale scale);
  // The attribute shown in a column, if there's a column there.
  std::optional<fsdb::RecordAttribute> AttributeAt(long column) const;
  // Shows the sort indicator on the attribute's column, or none if it's
  // hidden. It moves with the column if the layout changes. Returns whether
  // the attribute or direction is different from before.
  bool ShowSortIndicatorFor(fsdb::RecordAttribute attribute, bool ascending);

 private:
  // Overrides
  wxString OnGetItemText(long item, long column) const override;
  int OnGetItemImage(long item) const override;
#if FISSION_USE_EXPLORER_CONTEXT_MENU
  bool MSWHandleMessage(
      WXLRESULT* result,
      WXUINT message,
      WXWPARAM wParam,
      WXLPARAM lParam) override;
#endif

  // Events
  void OnCacheHint(wxListEvent& event);
  void OnClickListColumn(wxListEvent& event);
  void OnColumnRightClick(wxListEvent& event);
  void OnColumnEndDrag(wxListEvent& event);
  void OnContextMenu(wxContextMenuEvent& event);

  // The rows shown at the top, focused and selected, up to
  // kMaxRestoredSelection of them, or -1 for none.
  struct ShownRows {
    long top = -1;
    long focused = -1;
    std::vector<long> selected;
  };
  ShownRows CurrentRows() const;
  // Where the rows shown are, as positions in the view, which is ascending
  // whichever way it's shown.
  struct Shown {
    std::optional<std::size_t> top;
    std::optional<std::size_t> focused;
    std::vector<std::size_t> selected;
  };
  std::size_t ToPosition(long row, std::size_t count) const;
  long ToRow(std::size_t position, std::size_t count) const;
  // Shows the view with count records, with the rows in shown.
  void Show(std::size_t count, Shown const& shown);
  void ScrollToTop(long row);
  // Applies a layout the user chose, and tells the handler.
  void ChangeColumnLayout(fission::ui::RecordListLayout const& layout);
  void ShowArrangeColumnsDialog();
#if FISSION_USE_EXPLORER_CONTEXT_MENU
  void ShowExplorerContextMenu(wxPoint screen_position);
#endif

  fsdb::SynchronisedDatabase const* db_ = nullptr;
  fsdb::SynchronisedView const* view_ = nullptr;
  DatabaseOperator* db_operator_ = nullptr;
  bool ascending_ = true;
  RecordViewCache cache_{this};

  fission::ui::RecordListLayout layout_;
  ByteSizeScale size_scale_ = ByteSizeScale::Kibibytes;
  // The attribute in each column of the control.
  std::vector<fsdb::RecordAttribute> shown_;
  fsdb::RecordAttribute sort_attribute_ = fsdb::RecordAttribute::Path;
  bool sort_ascending_ = true;
  std::function<void()> layout_changed_;

#if FISSION_USE_EXPLORER_CONTEXT_MENU
  // The submenus here are not index 2, and 3,
  // but type 2, and 3.
  boost::intrusive_ptr<class IContextMenu2> context_submenu2_;
  boost::intrusive_ptr<class IContextMenu3> context_submenu3_;
  // Must live as long as the context menu that uses them.
  std::vector<ComHeapPtr<struct _ITEMIDLIST>> context_menu_id_lists_;
#endif

  wxDECLARE_EVENT_TABLE();
};

#endif // FISSION_RECORDLISTVIEW_HPP
