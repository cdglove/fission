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

#include <windows.h>

#include <commctrl.h>
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <uxtheme.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cwctype>
#include <iterator>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <boost/filesystem/path.hpp>
#include <boost/scope_exit.hpp>

#include "ArrangeColumnsDialog.hpp"
#include "ComPtr.hpp"
#include "Win32Util.hpp"
#include "absl/log/log.h"
#include "fission/ui/Formatting.hpp"
#include "fission/ui/MemoryCategory.hpp"
#include "fission/ui/RecordListState.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/Record.hpp"
#include "fsdb/RecordAttribute.hpp"

namespace {

using fission::ui::ByteSizeScale;
using fission::ui::ComputeChangedPositions;
using fission::ui::ComputeSelectionStats;
using fission::ui::ComputeUpdatedPositions;
using fission::ui::FormatByteSize;
using fission::ui::FormatTime;
using fission::ui::kMaxDragItems;
using fission::ui::kMaxRestoredSelection;
using fission::ui::ShownPositions;
using fission::ui::ShownRows;
using fission::ui::ToDisplayRow;
using fission::win32::ScaleDip;
using fission::win32::SetClipboardText;
using fission::win32::UnscaleDip;
using fission::win32::Utf8ToWide;

constexpr UINT_PTR kSubclassId = 1;

class DropSource final : public IDropSource {
 public:
  explicit DropSource(DWORD drag_button)
      : drag_button_(drag_button) {
  }

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
    if(!ppv) {
      return E_POINTER;
    }
    if(riid == IID_IUnknown || riid == IID_IDropSource) {
      *ppv = static_cast<IDropSource*>(this);
      AddRef();
      return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }

  ULONG STDMETHODCALLTYPE AddRef() override {
    return ref_count_.fetch_add(1, std::memory_order_relaxed) + 1;
  }

  ULONG STDMETHODCALLTYPE Release() override {
    ULONG const count = ref_count_.fetch_sub(1, std::memory_order_acq_rel) - 1;
    if(count == 0) {
      delete this;
    }
    return count;
  }

  HRESULT STDMETHODCALLTYPE
  QueryContinueDrag(BOOL escape_pressed, DWORD key_state) override {
    if(escape_pressed) {
      return DRAGDROP_S_CANCEL;
    }
    DWORD const other_button = (drag_button_ == MK_LBUTTON) ? MK_RBUTTON : MK_LBUTTON;
    if((key_state & other_button) != 0) {
      return DRAGDROP_S_CANCEL;
    }
    if((key_state & drag_button_) == 0) {
      return DRAGDROP_S_DROP;
    }
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD /*effect*/) override {
    return DRAGDROP_S_USEDEFAULTCURSORS;
  }

 private:
  std::atomic<ULONG> ref_count_{1};
  DWORD drag_button_ = MK_LBUTTON;
};

enum ContextMenuId : UINT {
  kCmQueryFirst = 1,
  kCmQueryLast = 0x6FFF,
  kCmOpenPath = 0x7001,
  kCmCopyFullPath = 0x7002,
};

enum HeaderMenuId : UINT {
  kHeaderMenuArrangeColumns = 1,
  kHeaderMenuResetColumns = 2,
  kHeaderMenuFirstColumn = 10,
};

std::wstring ColumnTitleWide(fsdb::RecordAttribute attribute) {
  return Utf8ToWide(fission::ui::ColumnTitle(attribute));
}

HRESULT GetUIObjectOfFile(
    HWND hwnd,
    boost::filesystem::path const& path,
    ComPtr<IContextMenu>& pv) {
  pv = nullptr;
  HRESULT hr = E_FAIL;
  LPITEMIDLIST pidl = nullptr;
  SFGAOF sfgao = 0;
  if(SUCCEEDED(
         hr = SHParseDisplayName(path.native().c_str(), nullptr, &pidl, 0, &sfgao))) {
    BOOST_SCOPE_EXIT(pidl) {
      CoTaskMemFree(pidl);
    };
    ComPtr<IShellFolder> psf;
    LPCITEMIDLIST pid_child = nullptr;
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

} // namespace

class RecordListView::Impl {
 public:
  Impl(RecordListView* owner, HWND parent_hwnd, int control_id)
      : parent_hwnd_(parent_hwnd)
      , dpi_(fission::win32::GetWindowDpi(parent_hwnd))
      , cache_(owner) {
    hwnd_ = CreateWindowExW(
        WS_EX_CLIENTEDGE,
        WC_LISTVIEWW,
        L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA |
            LVS_SHOWSELALWAYS | LVS_SHAREIMAGELISTS,
        0,
        0,
        100,
        100,
        parent_hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(control_id)),
        GetModuleHandleW(nullptr),
        nullptr);

    ListView_SetExtendedListViewStyle(
        hwnd_,
        LVS_EX_DOUBLEBUFFER | LVS_EX_FULLROWSELECT | LVS_EX_HEADERDRAGDROP);
    SetWindowTheme(hwnd_, L"Explorer", nullptr);

    InitSystemImageList();

    SetWindowSubclass(
        hwnd_,
        &Impl::SubclassProc,
        kSubclassId,
        reinterpret_cast<DWORD_PTR>(this));
  }

  ~Impl() {
    Shutdown();
  }

  void* NativeHandle() const {
    return hwnd_;
  }

  void SetFont(HFONT font) {
    if(hwnd_ && font) {
      SendMessageW(hwnd_, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    }
  }

  void SetDpi(UINT dpi) {
    dpi_ = dpi;
  }

  void Shutdown() {
    alive_->store(false, std::memory_order_release);
    if(hwnd_) {
      RemoveWindowSubclass(hwnd_, &Impl::SubclassProc, kSubclassId);
    }
    cache_.Shutdown();
    db_ = nullptr;
    view_ = nullptr;
  }

  void Post(std::function<void()> f) {
    auto alive_flag = alive_;
    auto* cb = new std::function<void()>([alive_flag, fn = std::move(f)]() {
      if(!alive_flag->load(std::memory_order_acquire)) {
        return;
      }
      fission::ui::MemoryCategoryScope const scope(
          fission::ui::MemoryCategory::RecordView);
      fn();
    });
    if(!PostMessageW(
           parent_hwnd_,
           fission::win32::kWmPostCallback,
           0,
           reinterpret_cast<LPARAM>(cb))) {
      delete cb;
    }
  }

  void RefreshVisibleRows() {
    if(!hwnd_ || row_count_ == 0) {
      return;
    }
    int const top = ListView_GetTopIndex(hwnd_);
    int const per_page = ListView_GetCountPerPage(hwnd_);
    int const bottom = std::min(top + per_page + 1, static_cast<int>(row_count_) - 1);
    if(top >= 0 && bottom >= top) {
      ListView_RedrawItems(hwnd_, top, bottom);
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
  }

  void SetDatabaseOperator(DatabaseOperator* db_operator) {
    cache_.SetDatabaseOperator(db_operator);
  }

  void HandleDataViewUpdated(
      fsdb::SynchronisedDatabase const& db,
      fsdb::SynchronisedView const& synchronised_view,
      bool ascending,
      ScrollTo scroll) {
    fission::ui::MemoryCategoryScope const scope(
        fission::ui::MemoryCategory::RecordView);

    ShownRows const rows = CurrentRows();
    std::size_t count = 0;
    ShownPositions const shown = ComputeUpdatedPositions(
        rows,
        cache_,
        db,
        synchronised_view,
        ascending,
        scroll,
        count);

    db_ = &db;
    view_ = &synchronised_view;
    ascending_ = ascending;
    cache_.SetDataView(&db, &synchronised_view, ascending);
    Show(count, shown);
  }

  void HandleViewChanged(fsdb::ViewChanges const& changes) {
    fission::ui::MemoryCategoryScope const scope(
        fission::ui::MemoryCategory::RecordView);
    if(!db_ || !view_) {
      return;
    }
    if(changes.reset) {
      HandleDataViewUpdated(*db_, *view_, ascending_, ScrollTo::SameRecord);
      return;
    }

    ShownPositions const shown =
        ComputeChangedPositions(CurrentRows(), row_count_, ascending_, changes);
    std::size_t count = 0;
    {
      auto const reader = db_->reader();
      count = view_->get(reader).size();
    }
    cache_.SetDataView(db_, view_, ascending_);
    Show(count, shown);
  }

  SelectionStats GetSelectionStats() const {
    if(!hwnd_ || !db_ || !view_) {
      return {};
    }
    int const count = static_cast<int>(ListView_GetSelectedCount(hwnd_));
    if(count == 0) {
      return {};
    }
    std::vector<long> rows;
    rows.reserve(static_cast<std::size_t>(count));
    for(int item = ListView_GetNextItem(hwnd_, -1, LVNI_SELECTED); item != -1;
        item = ListView_GetNextItem(hwnd_, item, LVNI_SELECTED)) {
      rows.push_back(item);
    }
    return ComputeSelectionStats(*db_, *view_, ascending_, rows);
  }

  void SetColumnLayout(fission::ui::RecordListLayout const& layout) {
    updating_columns_ = true;
    layout_ = layout;
    shown_ = layout_.visible();

    SendMessageW(hwnd_, WM_SETREDRAW, FALSE, 0);
    HWND header = ListView_GetHeader(hwnd_);
    int const existing = header ? Header_GetItemCount(header) : 0;
    for(int i = existing - 1; i >= 0; --i) {
      ListView_DeleteColumn(hwnd_, i);
    }

    auto const& columns = layout_.columns();
    for(std::size_t i = 0; i < shown_.size(); ++i) {
      fsdb::RecordAttribute const attr = shown_[i];
      auto const it = std::ranges::find(
          columns,
          attr,
          &fission::ui::RecordListColumn::attribute);
      std::wstring title = ColumnTitleWide(attr);
      LVCOLUMNW col = {};
      col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
      col.fmt = (attr == fsdb::RecordAttribute::Size) ? LVCFMT_RIGHT : LVCFMT_LEFT;
      col.cx = ScaleDip(it != columns.end() ? it->width : 100, dpi_);
      col.pszText = title.data();
      ListView_InsertColumn(hwnd_, static_cast<int>(i), &col);
    }

    updating_columns_ = false;
    ApplySortIndicator();
    SendMessageW(hwnd_, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(hwnd_, nullptr, TRUE);
  }

  fission::ui::RecordListLayout GetColumnLayout() const {
    fission::ui::RecordListLayout result = layout_;
    if(!hwnd_ || shown_.empty()) {
      return result;
    }

    // Read visual column order (in case user dragged column headers).
    std::vector<int> order(shown_.size());
    if(ListView_GetColumnOrderArray(
           hwnd_,
           static_cast<int>(order.size()),
           order.data())) {
      std::vector<fission::ui::RecordListColumn> reordered;
      for(int idx : order) {
        if(idx >= 0 && static_cast<std::size_t>(idx) < shown_.size()) {
          fsdb::RecordAttribute const attr = shown_[static_cast<std::size_t>(idx)];
          auto const it = std::ranges::find(
              layout_.columns(),
              attr,
              &fission::ui::RecordListColumn::attribute);
          if(it != layout_.columns().end()) {
            auto col = *it;
            col.width = UnscaleDip(ListView_GetColumnWidth(hwnd_, idx), dpi_);
            reordered.push_back(col);
          }
        }
      }
      for(auto const& col : layout_.columns()) {
        if(!col.visible) {
          reordered.push_back(col);
        }
      }
      return fission::ui::RecordListLayout(reordered);
    }

    for(std::size_t i = 0; i < shown_.size(); ++i) {
      int const w = ListView_GetColumnWidth(hwnd_, static_cast<int>(i));
      result.set_width(shown_[i], UnscaleDip(w, dpi_));
    }
    return result;
  }

  void SetSizeScale(ByteSizeScale scale) {
    if(scale != size_scale_) {
      size_scale_ = scale;
      RefreshVisibleRows();
    }
  }

  bool ShowSortIndicatorFor(fsdb::RecordAttribute attribute, bool ascending) {
    bool const changed = (attribute != sort_attribute_) ||
                         (ascending != sort_ascending_);
    sort_attribute_ = attribute;
    sort_ascending_ = ascending;
    ApplySortIndicator();
    return changed;
  }

  void SetColumnClickHandler(std::function<void(fsdb::RecordAttribute)> handler) {
    column_click_handler_ = std::move(handler);
  }

  void SetColumnLayoutChangedHandler(std::function<void()> handler) {
    column_layout_changed_handler_ = std::move(handler);
  }

  void SetSelectionChangedHandler(std::function<void()> handler) {
    selection_changed_handler_ = std::move(handler);
  }

  bool HandleNotify(NMHDR* nmhdr, LRESULT* result) {
    if(!nmhdr || !hwnd_) {
      return false;
    }
    HWND header = ListView_GetHeader(hwnd_);
    if(nmhdr->hwndFrom == hwnd_) {
      switch(nmhdr->code) {
        case LVN_GETDISPINFOW: {
          OnGetDispInfo(reinterpret_cast<NMLVDISPINFOW*>(nmhdr));
          return true;
        }
        case LVN_ODCACHEHINT: {
          auto const* hint = reinterpret_cast<NMLVCACHEHINT*>(nmhdr);
          fission::ui::MemoryCategoryScope const scope(
              fission::ui::MemoryCategory::RecordView);
          cache_.OnCacheHint(hint->iFrom, hint->iTo);
          return true;
        }
        case LVN_COLUMNCLICK: {
          auto const* lv = reinterpret_cast<NMLISTVIEW*>(nmhdr);
          if(lv->iSubItem >= 0 &&
             static_cast<std::size_t>(lv->iSubItem) < shown_.size() &&
             column_click_handler_) {
            column_click_handler_(shown_[static_cast<std::size_t>(lv->iSubItem)]);
          }
          return true;
        }
        case LVN_ITEMCHANGED: {
          auto const* lv = reinterpret_cast<NMLISTVIEW*>(nmhdr);
          if(!updating_selection_ && ((lv->uChanged & LVIF_STATE) != 0) &&
             (((lv->uNewState ^ lv->uOldState) & LVIS_SELECTED) != 0) &&
             selection_changed_handler_) {
            selection_changed_handler_();
          }
          return true;
        }
        case LVN_ODSTATECHANGED: {
          if(!updating_selection_ && selection_changed_handler_) {
            selection_changed_handler_();
          }
          return true;
        }
        case LVN_BEGINDRAG: {
          auto const* lv = reinterpret_cast<NMLISTVIEW*>(nmhdr);
          OnBeginDrag(lv->iItem, MK_LBUTTON, lv->ptAction);
          return true;
        }
        case LVN_BEGINRDRAG: {
          auto const* lv = reinterpret_cast<NMLISTVIEW*>(nmhdr);
          OnBeginDrag(lv->iItem, MK_RBUTTON, lv->ptAction);
          return true;
        }
        case NM_DBLCLK: {
          auto const* act = reinterpret_cast<NMITEMACTIVATE*>(nmhdr);
          if(act->iItem >= 0 && static_cast<std::size_t>(act->iItem) < row_count_) {
            auto const& row_data = cache_.GetRow(act->iItem);
            ShellExecuteW(
                hwnd_,
                L"open",
                row_data.full_path().native().c_str(),
                nullptr,
                nullptr,
                SW_SHOWNORMAL);
          }
          return true;
        }
        default:
          break;
      }
    }
    else if(header && nmhdr->hwndFrom == header) {
      switch(nmhdr->code) {
        case NM_RCLICK: {
          POINT pt = {};
          GetCursorPos(&pt);
          ShowHeaderContextMenu(pt);
          *result = 1;
          return true;
        }
        case HDN_ENDTRACKW:
        case HDN_ENDDRAG: {
          if(!updating_columns_) {
            Post([this] {
              layout_ = GetColumnLayout();
              if(column_layout_changed_handler_) {
                column_layout_changed_handler_();
              }
            });
          }
          return false;
        }
        default:
          break;
      }
    }
    return false;
  }

 private:
  static LRESULT CALLBACK SubclassProc(
      HWND hwnd,
      UINT msg,
      WPARAM wparam,
      LPARAM lparam,
      UINT_PTR subclass_id,
      DWORD_PTR ref_data) {
    (void)subclass_id;
    auto* self = reinterpret_cast<Impl*>(ref_data);
    if(self->context_submenu3_) {
      LRESULT menu_res = 0;
      if(SUCCEEDED(
             self->context_submenu3_->HandleMenuMsg2(msg, wparam, lparam, &menu_res))) {
        return menu_res;
      }
    }
    else if(self->context_submenu2_) {
      if(SUCCEEDED(self->context_submenu2_->HandleMenuMsg(msg, wparam, lparam))) {
        return 0;
      }
    }

    if(msg == WM_CONTEXTMENU) {
      HWND header = ListView_GetHeader(hwnd);
      POINT pt = {
          static_cast<short>(LOWORD(lparam)),
          static_cast<short>(HIWORD(lparam)),
      };
      if(reinterpret_cast<HWND>(wparam) == header) {
        self->ShowHeaderContextMenu(pt);
        return 0;
      }
      self->OnContextMenu(pt);
      return 0;
    }

    return DefSubclassProc(hwnd, msg, wparam, lparam);
  }

  void InitSystemImageList() {
    SHFILEINFOW sfi = {};
    HIMAGELIST sys_list = reinterpret_cast<HIMAGELIST>(SHGetFileInfoW(
        L"C:\\",
        FILE_ATTRIBUTE_DIRECTORY,
        &sfi,
        sizeof(sfi),
        SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES));
    if(sys_list) {
      ListView_SetImageList(hwnd_, sys_list, LVSIL_SMALL);
      dir_icon_index_ = sfi.iIcon;
    }
    SHFILEINFOW file_sfi = {};
    if(SHGetFileInfoW(
           L"file",
           FILE_ATTRIBUTE_NORMAL,
           &file_sfi,
           sizeof(file_sfi),
           SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES)) {
      generic_file_icon_index_ = file_sfi.iIcon;
    }
  }

  int IconIndexForRow(RecordViewCache::RowData const& row_data) {
    if(row_data.record.is_directory()) {
      return dir_icon_index_;
    }
    if(!row_data.name.has_extension()) {
      return generic_file_icon_index_;
    }
    std::wstring ext = row_data.name.extension().wstring();
    for(wchar_t& ch : ext) {
      ch = static_cast<wchar_t>(std::towlower(ch));
    }
    if(auto const it = extension_icons_.find(ext); it != extension_icons_.end()) {
      return it->second;
    }
    SHFILEINFOW sfi = {};
    int icon_index = generic_file_icon_index_;
    if(SHGetFileInfoW(
           ext.c_str(),
           FILE_ATTRIBUTE_NORMAL,
           &sfi,
           sizeof(sfi),
           SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES)) {
      icon_index = sfi.iIcon;
    }
    extension_icons_.emplace(std::move(ext), icon_index);
    return icon_index;
  }

  void OnGetDispInfo(NMLVDISPINFOW* info) {
    fission::ui::MemoryCategoryScope const scope(
        fission::ui::MemoryCategory::RecordView);
    int const item = info->item.iItem;
    int const col = info->item.iSubItem;
    if(item < 0 || static_cast<std::size_t>(item) >= row_count_ || col < 0 ||
       static_cast<std::size_t>(col) >= shown_.size()) {
      return;
    }

    auto const& row_data = cache_.GetRow(item);
    if((info->item.mask & LVIF_IMAGE) != 0 && col == 0) {
      info->item.iImage = IconIndexForRow(row_data);
    }
    if((info->item.mask & LVIF_TEXT) != 0) {
      switch(shown_[static_cast<std::size_t>(col)]) {
        case fsdb::RecordAttribute::Name:
          disp_text_ = row_data.name.wstring();
          break;
        case fsdb::RecordAttribute::Path:
          disp_text_ = row_data.parent_path.wstring();
          break;
        case fsdb::RecordAttribute::Size:
          disp_text_ = row_data.size
                           ? Utf8ToWide(FormatByteSize(*row_data.size, size_scale_))
                           : std::wstring();
          break;
        case fsdb::RecordAttribute::ModifiedDate:
          disp_text_ = row_data.modified
                           ? Utf8ToWide(FormatTime(*row_data.modified))
                           : std::wstring();
          break;
        case fsdb::RecordAttribute::CreatedDate:
          disp_text_ = row_data.created
                           ? Utf8ToWide(FormatTime(*row_data.created))
                           : std::wstring();
          break;
        case fsdb::RecordAttribute::AccessedDate:
          disp_text_ = row_data.accessed
                           ? Utf8ToWide(FormatTime(*row_data.accessed))
                           : std::wstring();
          break;
        default:
          disp_text_.clear();
          break;
      }
      wcsncpy_s(
          info->item.pszText,
          static_cast<std::size_t>(info->item.cchTextMax),
          disp_text_.c_str(),
          _TRUNCATE);
    }
  }

  void ApplySortIndicator() {
    HWND header = ListView_GetHeader(hwnd_);
    if(!header) {
      return;
    }
    int const count = Header_GetItemCount(header);
    auto const sort_pos = layout_.position(sort_attribute_);
    for(int i = 0; i < count; ++i) {
      HDITEMW item = {};
      item.mask = HDI_FORMAT;
      if(Header_GetItem(header, i, &item)) {
        item.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);
        if(sort_pos && *sort_pos == i) {
          item.fmt |= sort_ascending_ ? HDF_SORTUP : HDF_SORTDOWN;
        }
        Header_SetItem(header, i, &item);
      }
    }
  }

  ShownRows CurrentRows() const {
    ShownRows rows;
    if(row_count_ == 0 || !hwnd_) {
      return rows;
    }
    rows.top = ListView_GetTopIndex(hwnd_);
    rows.focused = ListView_GetNextItem(hwnd_, -1, LVNI_FOCUSED);
    for(int row = ListView_GetNextItem(hwnd_, -1, LVNI_SELECTED);
        row != -1 && static_cast<long>(rows.selected.size()) < kMaxRestoredSelection;
        row = ListView_GetNextItem(hwnd_, row, LVNI_SELECTED)) {
      rows.selected.push_back(row);
    }
    return rows;
  }

  void Show(std::size_t count, ShownPositions const& shown) {
    updating_selection_ = true;
    SendMessageW(hwnd_, WM_SETREDRAW, FALSE, 0);

    if(row_count_ > 0) {
      ListView_SetItemState(hwnd_, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    }
    if(row_count_ != count) {
      row_count_ = count;
      ListView_SetItemCountEx(
          hwnd_,
          static_cast<int>(count),
          LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
    }

    if(count > 0) {
      for(std::size_t at : shown.selected) {
        if(at < count) {
          ListView_SetItemState(
              hwnd_,
              static_cast<int>(ToDisplayRow(at, count, ascending_)),
              LVIS_SELECTED,
              LVIS_SELECTED);
        }
      }
      if(shown.focused && *shown.focused < count) {
        ListView_SetItemState(
            hwnd_,
            static_cast<int>(ToDisplayRow(*shown.focused, count, ascending_)),
            LVIS_FOCUSED,
            LVIS_FOCUSED);
      }
      if(shown.top) {
        ScrollToTop(
            ToDisplayRow(std::min(*shown.top, count - 1), count, ascending_));
      }
    }

    updating_selection_ = false;
    SendMessageW(hwnd_, WM_SETREDRAW, TRUE, 0);
    RefreshVisibleRows();
  }

  void ScrollToTop(long row) {
    int const top = ListView_GetTopIndex(hwnd_);
    if(row == top) {
      return;
    }
    RECT rc = {};
    if(!ListView_GetItemRect(hwnd_, top, &rc, LVIR_BOUNDS)) {
      return;
    }
    int const item_height = rc.bottom - rc.top;
    if(item_height <= 0) {
      return;
    }
    ListView_Scroll(hwnd_, 0, static_cast<int>((row - top) * item_height));
  }

  void ChangeColumnLayout(fission::ui::RecordListLayout const& updated) {
    SetColumnLayout(updated);
    if(column_layout_changed_handler_) {
      column_layout_changed_handler_();
    }
  }

  void ShowHeaderContextMenu(POINT screen_pt) {
    HMENU menu = CreatePopupMenu();
    if(!menu) {
      return;
    }
    BOOST_SCOPE_EXIT(menu) {
      DestroyMenu(menu);
    };

    auto const& columns = layout_.columns();
    std::size_t const visible_count = layout_.visible().size();
    for(std::size_t i = 0; i < columns.size(); ++i) {
      UINT flags = MF_STRING | (columns[i].visible ? MF_CHECKED : MF_UNCHECKED);
      if(visible_count == 1 && columns[i].visible) {
        flags |= MF_GRAYED;
      }
      std::wstring title = ColumnTitleWide(columns[i].attribute);
      AppendMenuW(
          menu,
          flags,
          kHeaderMenuFirstColumn + static_cast<UINT>(i),
          title.c_str());
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(
        menu,
        MF_STRING,
        kHeaderMenuArrangeColumns,
        L"Arrange columns...");
    AppendMenuW(menu, MF_STRING, kHeaderMenuResetColumns, L"Reset columns");

    UINT const chosen = TrackPopupMenuEx(
        menu,
        TPM_RETURNCMD | TPM_RIGHTBUTTON,
        screen_pt.x,
        screen_pt.y,
        hwnd_,
        nullptr);
    if(chosen == kHeaderMenuArrangeColumns) {
      fission::ui::RecordListLayout const current = GetColumnLayout();
      if(auto arranged = ShowArrangeColumnsDialog(parent_hwnd_, current)) {
        ChangeColumnLayout(*arranged);
      }
    }
    else if(chosen == kHeaderMenuResetColumns) {
      ChangeColumnLayout(fission::ui::RecordListLayout());
    }
    else if(
        chosen >= kHeaderMenuFirstColumn &&
        chosen < kHeaderMenuFirstColumn + static_cast<UINT>(columns.size())) {
      fission::ui::RecordListLayout updated = GetColumnLayout();
      auto const attr = columns[chosen - kHeaderMenuFirstColumn].attribute;
      updated.set_visible(attr, !updated.is_visible(attr));
      ChangeColumnLayout(updated);
    }
  }

  void OnBeginDrag(int item, DWORD drag_button, POINT drag_pt) {
    if(item < 0 || static_cast<std::size_t>(item) >= row_count_) {
      return;
    }

    std::vector<int> rows;
    if(ListView_GetItemState(hwnd_, item, LVIS_SELECTED) == 0) {
      ListView_SetItemState(hwnd_, -1, 0, LVIS_SELECTED);
      ListView_SetItemState(hwnd_, item, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
      rows.push_back(item);
    }
    else {
      int const selected_count = static_cast<int>(ListView_GetSelectedCount(hwnd_));
      if(selected_count <= 0 || selected_count > kMaxDragItems) {
        return;
      }
      rows.reserve(static_cast<std::size_t>(selected_count));
      for(int selected = ListView_GetNextItem(hwnd_, -1, LVNI_SELECTED);
          selected != -1;
          selected = ListView_GetNextItem(hwnd_, selected, LVNI_SELECTED)) {
        rows.push_back(selected);
      }
    }

    std::vector<ComHeapPtr<struct _ITEMIDLIST>> pidls;
    pidls.reserve(rows.size());
    for(int const row : rows) {
      auto const row_data = cache_.GetRow(row);
      ComHeapPtr<struct _ITEMIDLIST> ptr;
      if(SUCCEEDED(SHParseDisplayName(
             row_data.full_path().native().c_str(),
             nullptr,
             addr(&ptr),
             0,
             nullptr)) &&
         ptr) {
        pidls.emplace_back(std::move(ptr));
      }
    }
    if(pidls.empty()) {
      return;
    }

    std::vector<LPCITEMIDLIST> raw_pidls;
    raw_pidls.reserve(pidls.size());
    for(auto const& pidl : pidls) {
      raw_pidls.push_back(pidl.get());
    }

    ComPtr<IShellItemArray> items;
    if(FAILED(SHCreateShellItemArrayFromIDLists(
           static_cast<UINT>(raw_pidls.size()),
           raw_pidls.data(),
           addr(&items))) ||
       !items) {
      return;
    }

    ComPtr<IDataObject> data_object;
    if(FAILED(items->BindToHandler(
           nullptr,
           BHID_DataObject,
           BOOST_IID_PPV_ARGS(&data_object))) ||
       !data_object) {
      return;
    }

    ComPtr<IDragSourceHelper> drag_helper;
    if(SUCCEEDED(CoCreateInstance(
           CLSID_DragDropHelper,
           nullptr,
           CLSCTX_INPROC_SERVER,
           BOOST_IID_PPV_ARGS(&drag_helper))) &&
       drag_helper) {
      drag_helper->InitializeFromWindow(hwnd_, &drag_pt, data_object.get());
    }

    // DoDragDrop runs a nested message loop; keep drop_source alive across it.
    ComPtr<IDropSource> drop_source(new DropSource(drag_button), false);
    DWORD effect = DROPEFFECT_NONE;
    DoDragDrop(
        data_object.get(),
        drop_source.get(),
        DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK,
        &effect);
  }

  void OnContextMenu(POINT screen_pt) {
    if(screen_pt.x == -1 && screen_pt.y == -1) {
      int const focused = ListView_GetNextItem(hwnd_, -1, LVNI_FOCUSED);
      if(focused < 0) {
        return;
      }
      RECT rc = {};
      ListView_GetItemRect(hwnd_, focused, &rc, LVIR_LABEL);
      screen_pt.x = rc.left;
      screen_pt.y = rc.bottom;
      ClientToScreen(hwnd_, &screen_pt);
    }
    else {
      POINT client_pt = screen_pt;
      ScreenToClient(hwnd_, &client_pt);
      LVHITTESTINFO hti = {};
      hti.pt = client_pt;
      if(ListView_HitTest(hwnd_, &hti) < 0) {
        return;
      }
    }
    ShowExplorerContextMenu(screen_pt);
  }

  void ShowExplorerContextMenu(POINT screen_pt) {
    std::vector<boost::filesystem::path> full_paths;
    full_paths.reserve(ListView_GetSelectedCount(hwnd_));
    for(int selected = ListView_GetNextItem(hwnd_, -1, LVNI_SELECTED);
        selected != -1;
        selected = ListView_GetNextItem(hwnd_, selected, LVNI_SELECTED)) {
      auto const& row_data = cache_.GetRow(selected);
      full_paths.push_back(row_data.full_path());
    }
    if(full_paths.empty()) {
      return;
    }

    ComPtr<IContextMenu> context_menu;
    if(full_paths.size() == 1) {
      if(FAILED(GetUIObjectOfFile(hwnd_, full_paths[0], context_menu))) {
        LOG(WARNING) << "Couldn't get the context menu for "
                     << full_paths[0].string();
        context_menu.reset();
      }
    }
    else {
      context_menu_id_lists_.clear();
      for(auto const& path : full_paths) {
        ComHeapPtr<struct _ITEMIDLIST> ptr;
        if(SUCCEEDED(
               SHParseDisplayName(path.native().c_str(), nullptr, addr(&ptr), 0, nullptr)) &&
           ptr) {
          context_menu_id_lists_.emplace_back(std::move(ptr));
        }
      }
      std::vector<LPCITEMIDLIST> item_ptr_lists;
      item_ptr_lists.reserve(context_menu_id_lists_.size());
      for(auto const& item : context_menu_id_lists_) {
        item_ptr_lists.push_back(item.get());
      }
      ComPtr<IShellFolder> desktop;
      if(SUCCEEDED(SHGetDesktopFolder(addr(&desktop))) && !item_ptr_lists.empty()) {
        DEFCONTEXTMENU menu_create_info = {};
        menu_create_info.hwnd = hwnd_;
        menu_create_info.psf = desktop.get();
        menu_create_info.cidl = static_cast<UINT>(item_ptr_lists.size());
        menu_create_info.apidl = item_ptr_lists.data();
        SHCreateDefaultContextMenu(
            &menu_create_info,
            BOOST_IID_PPV_ARGS(&context_menu));
      }
    }

    HMENU hmenu = CreatePopupMenu();
    if(!hmenu) {
      return;
    }
    BOOST_SCOPE_EXIT(hmenu) {
      DestroyMenu(hmenu);
    };

    UINT index = 0;
    if(context_menu) {
      if(FAILED(context_menu->QueryContextMenu(
             hmenu,
             index++,
             kCmQueryFirst,
             kCmQueryLast,
             CMF_NORMAL | CMF_CANRENAME))) {
        LOG(WARNING) << "Couldn't fill the context menu";
        context_menu.reset();
      }
      else {
        context_menu->QueryInterface(BOOST_IID_PPV_ARGS(&context_submenu2_));
        context_menu->QueryInterface(BOOST_IID_PPV_ARGS(&context_submenu3_));
      }
    }

    InsertMenuW(
        hmenu,
        index++,
        MF_BYPOSITION | MF_STRING,
        kCmOpenPath,
        L"Open Path");
    InsertMenuW(
        hmenu,
        index++,
        MF_BYPOSITION | MF_STRING,
        kCmCopyFullPath,
        L"Copy Full Path to Clipboard");

    MENUITEMINFOW mii = {};
    mii.cbSize = sizeof(mii);
    mii.fMask = MIIM_FTYPE;
    if(GetMenuItemInfoW(hmenu, index, TRUE, &mii) && mii.fType != MFT_SEPARATOR) {
      InsertMenuW(hmenu, index, MF_BYPOSITION | MF_SEPARATOR, 0, nullptr);
    }

    UINT const clicked_cmd = TrackPopupMenuEx(
        hmenu,
        TPM_RETURNCMD | TPM_RIGHTBUTTON,
        screen_pt.x,
        screen_pt.y,
        hwnd_,
        nullptr);
    context_submenu2_.reset();
    context_submenu3_.reset();
    context_menu_id_lists_.clear();

    if(clicked_cmd == 0) {
      return;
    }

    if(clicked_cmd >= kCmQueryFirst && clicked_cmd <= kCmQueryLast && context_menu) {
      CMINVOKECOMMANDINFOEX info = {};
      info.cbSize = sizeof(info);
      info.fMask = CMIC_MASK_UNICODE | CMIC_MASK_PTINVOKE;
      if(GetKeyState(VK_CONTROL) < 0) {
        info.fMask |= CMIC_MASK_CONTROL_DOWN;
      }
      if(GetKeyState(VK_SHIFT) < 0) {
        info.fMask |= CMIC_MASK_SHIFT_DOWN;
      }
      info.hwnd = hwnd_;
      info.lpVerb = MAKEINTRESOURCEA(clicked_cmd - kCmQueryFirst);
      info.lpVerbW = MAKEINTRESOURCEW(clicked_cmd - kCmQueryFirst);
      info.nShow = SW_SHOWNORMAL;
      info.ptInvoke = screen_pt;
      context_menu->InvokeCommand(reinterpret_cast<LPCMINVOKECOMMANDINFO>(&info));
    }
    else if(clicked_cmd == kCmOpenPath) {
      for(auto const& full_path : full_paths) {
        if(PIDLIST_ABSOLUTE idl = ILCreateFromPathW(full_path.native().c_str())) {
          SHOpenFolderAndSelectItems(idl, 0, nullptr, 0);
          ILFree(idl);
        }
      }
    }
    else if(clicked_cmd == kCmCopyFullPath) {
      std::wstring joined;
      for(std::size_t i = 0; i < full_paths.size(); ++i) {
        if(i > 0) {
          joined += L"\r\n";
        }
        joined += full_paths[i].native();
      }
      SetClipboardText(hwnd_, joined);
    }
  }

  HWND parent_hwnd_ = nullptr;
  HWND hwnd_ = nullptr;
  UINT dpi_ = USER_DEFAULT_SCREEN_DPI;
  std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(
      true);

  RecordViewCache cache_;
  fsdb::SynchronisedDatabase const* db_ = nullptr;
  fsdb::SynchronisedView const* view_ = nullptr;
  bool ascending_ = true;
  std::size_t row_count_ = 0;

  fission::ui::RecordListLayout layout_;
  std::vector<fsdb::RecordAttribute> shown_;
  ByteSizeScale size_scale_ = ByteSizeScale::Kibibytes;
  fsdb::RecordAttribute sort_attribute_ = fsdb::RecordAttribute::Path;
  bool sort_ascending_ = true;
  bool updating_columns_ = false;
  bool updating_selection_ = false;

  int dir_icon_index_ = 0;
  int generic_file_icon_index_ = 0;
  std::unordered_map<std::wstring, int> extension_icons_;
  std::wstring disp_text_;

  ComPtr<IContextMenu2> context_submenu2_;
  ComPtr<IContextMenu3> context_submenu3_;
  std::vector<ComHeapPtr<struct _ITEMIDLIST>> context_menu_id_lists_;

  std::function<void(fsdb::RecordAttribute)> column_click_handler_;
  std::function<void()> column_layout_changed_handler_;
  std::function<void()> selection_changed_handler_;
};

// ----------------------------------------------------------------------------
// RecordViewCacheProvider integration
// ----------------------------------------------------------------------------

// NOLINTNEXTLINE(performance-unnecessary-value-param)
void RecordViewCacheProvider::Post(std::function<void()> f) {
  static_cast<RecordListView*>(this)->impl_->Post(std::move(f));
}

void RecordViewCacheProvider::RowsUpdated() {
  static_cast<RecordListView*>(this)->impl_->RefreshVisibleRows();
}

// ----------------------------------------------------------------------------
// RecordListView public C++ API
// ----------------------------------------------------------------------------

RecordListView::RecordListView(void* parent_hwnd, int control_id)
    : impl_(std::make_unique<Impl>(this, static_cast<HWND>(parent_hwnd), control_id)) {
}

RecordListView::~RecordListView() = default;

void* RecordListView::NativeHandle() const {
  return impl_->NativeHandle();
}

void RecordListView::SetFont(void* hfont) {
  impl_->SetFont(static_cast<HFONT>(hfont));
}

void RecordListView::SetDpi(unsigned int dpi) {
  impl_->SetDpi(dpi);
}

void RecordListView::Shutdown() {
  impl_->Shutdown();
}

bool RecordListView::HandleNotify(void* nmhdr, std::intptr_t* result) {
  LRESULT lr = 0;
  bool const handled = impl_->HandleNotify(static_cast<NMHDR*>(nmhdr), &lr);
  if(result) {
    *result = static_cast<std::intptr_t>(lr);
  }
  return handled;
}

void RecordListView::SetDatabaseOperator(DatabaseOperator* db_operator) {
  impl_->SetDatabaseOperator(db_operator);
}

void RecordListView::HandleDataViewUpdated(
    fsdb::SynchronisedDatabase const& db,
    fsdb::SynchronisedView const& synchronised_view,
    bool ascending,
    ScrollTo scroll) {
  impl_->HandleDataViewUpdated(db, synchronised_view, ascending, scroll);
}

void RecordListView::HandleViewChanged(fsdb::ViewChanges const& changes) {
  impl_->HandleViewChanged(changes);
}

RecordListView::SelectionStats RecordListView::GetSelectionStats() const {
  return impl_->GetSelectionStats();
}

void RecordListView::SetColumnLayout(fission::ui::RecordListLayout const& layout) {
  impl_->SetColumnLayout(layout);
}

fission::ui::RecordListLayout RecordListView::GetColumnLayout() const {
  return impl_->GetColumnLayout();
}

void RecordListView::SetSizeScale(ByteSizeScale scale) {
  impl_->SetSizeScale(scale);
}

bool RecordListView::ShowSortIndicatorFor(fsdb::RecordAttribute attribute, bool ascending) {
  return impl_->ShowSortIndicatorFor(attribute, ascending);
}

void RecordListView::SetColumnClickHandler(
    std::function<void(fsdb::RecordAttribute)> handler) {
  impl_->SetColumnClickHandler(std::move(handler));
}

void RecordListView::SetColumnLayoutChangedHandler(std::function<void()> handler) {
  impl_->SetColumnLayoutChangedHandler(std::move(handler));
}

void RecordListView::SetSelectionChangedHandler(std::function<void()> handler) {
  impl_->SetSelectionChangedHandler(std::move(handler));
}
