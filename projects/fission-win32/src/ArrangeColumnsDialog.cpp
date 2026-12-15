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
#include "ArrangeColumnsDialog.hpp"

#include <windows.h>

#include <commctrl.h>
#include <uxtheme.h>

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

#include "Win32Util.hpp"
#include "fission/ui/RecordListState.hpp"

namespace {

using fission::win32::CreateUiFont;
using fission::win32::GetWindowDpi;
using fission::win32::ScaleDip;
using fission::win32::Utf8ToWide;

constexpr wchar_t const* kArrangeClassName = L"FissionArrangeColumnsDialog";

enum ControlId : int {
  kIdList = 101,
  kIdMoveUp = 102,
  kIdMoveDown = 103,
};

std::wstring ArrangeColumnTitle(fsdb::RecordAttribute attribute) {
  return Utf8ToWide(fission::ui::ColumnTitle(attribute));
}

class ArrangeColumnsDialogImpl {
 public:
  ArrangeColumnsDialogImpl(HWND parent, fission::ui::RecordListLayout const& current)
      : parent_(parent)
      , dpi_(GetWindowDpi(parent))
      , columns_(current.columns()) {
    RegisterWindowClass();
  }

  ~ArrangeColumnsDialogImpl() {
    if(font_) {
      DeleteObject(font_);
    }
  }

  std::optional<fission::ui::RecordListLayout> RunModal() {
    int const width = ScaleDip(360, dpi_);
    int const height = ScaleDip(290, dpi_);
    int x = CW_USEDEFAULT;
    int y = CW_USEDEFAULT;
    if(parent_) {
      RECT pr = {};
      GetWindowRect(parent_, &pr);
      x = pr.left + (pr.right - pr.left - width) / 2;
      y = pr.top + (pr.bottom - pr.top - height) / 2;
    }

    hwnd_ = CreateWindowExW(
        WS_EX_DLGMODALFRAME,
        kArrangeClassName,
        L"Arrange Columns",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        x,
        y,
        width,
        height,
        parent_,
        nullptr,
        GetModuleHandleW(nullptr),
        this);
    if(!hwnd_) {
      return std::nullopt;
    }

    if(parent_) {
      EnableWindow(parent_, FALSE);
    }

    MSG msg = {};
    while(!done_ && GetMessageW(&msg, nullptr, 0, 0) > 0) {
      if(!IsDialogMessageW(hwnd_, &msg)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
      }
    }

    if(parent_) {
      EnableWindow(parent_, TRUE);
      SetForegroundWindow(parent_);
    }
    if(hwnd_) {
      DestroyWindow(hwnd_);
      hwnd_ = nullptr;
    }

    if(accepted_) {
      return fission::ui::RecordListLayout(columns_);
    }
    return std::nullopt;
  }

 private:
  static void RegisterWindowClass() {
    static bool registered = false;
    if(registered) {
      return;
    }
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &ArrangeColumnsDialogImpl::WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kArrangeClassName;
    RegisterClassExW(&wc);
    registered = true;
  }

  static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    ArrangeColumnsDialogImpl* self = nullptr;
    if(msg == WM_NCCREATE) {
      auto const* cs = reinterpret_cast<CREATESTRUCTW const*>(lparam);
      self = static_cast<ArrangeColumnsDialogImpl*>(cs->lpCreateParams);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
      self->hwnd_ = hwnd;
    }
    else {
      self = reinterpret_cast<ArrangeColumnsDialogImpl*>(
          GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if(self) {
      return self->HandleMessage(msg, wparam, lparam);
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
  }

  LRESULT HandleMessage(UINT msg, WPARAM wparam, LPARAM lparam) {
    switch(msg) {
      case WM_CREATE:
        BuildControls();
        return 0;
      case WM_COMMAND: {
        int const id = LOWORD(wparam);
        if(id == IDOK) {
          accepted_ = true;
          done_ = true;
          return 0;
        }
        if(id == IDCANCEL) {
          accepted_ = false;
          done_ = true;
          return 0;
        }
        if(id == kIdMoveUp) {
          MoveSelected(-1);
          return 0;
        }
        if(id == kIdMoveDown) {
          MoveSelected(+1);
          return 0;
        }
        break;
      }
      case WM_NOTIFY: {
        auto const* nmhdr = reinterpret_cast<NMHDR const*>(lparam);
        if(nmhdr->hwndFrom == list_hwnd_ && nmhdr->code == LVN_ITEMCHANGED) {
          auto const* lv = reinterpret_cast<NMLISTVIEW const*>(lparam);
          if(!populating_ && (lv->uChanged & LVIF_STATE) != 0) {
            UINT const old_check = (lv->uOldState & LVIS_STATEIMAGEMASK) >> 12;
            UINT const new_check = (lv->uNewState & LVIS_STATEIMAGEMASK) >> 12;
            if(old_check != 0 && new_check != 0 && old_check != new_check) {
              OnCheckboxChanged(lv->iItem, new_check == 2);
            }
            UpdateMoveButtons();
          }
          return 0;
        }
        break;
      }
      case WM_CLOSE:
        accepted_ = false;
        done_ = true;
        return 0;
      default:
        break;
    }
    return DefWindowProcW(hwnd_, msg, wparam, lparam);
  }

  void BuildControls() {
    font_ = CreateUiFont(dpi_);
    HINSTANCE inst = GetModuleHandleW(nullptr);
    RECT rc = {};
    GetClientRect(hwnd_, &rc);
    int const pad = ScaleDip(12, dpi_);
    int const btn_w = ScaleDip(88, dpi_);
    int const btn_h = ScaleDip(26, dpi_);
    int const label_h = ScaleDip(20, dpi_);

    HWND prompt = CreateWindowExW(
        0,
        L"STATIC",
        L"Choose the columns to show, and their order:",
        WS_CHILD | WS_VISIBLE,
        pad,
        pad,
        rc.right - 2 * pad,
        label_h,
        hwnd_,
        nullptr,
        inst,
        nullptr);
    SendMessageW(prompt, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);

    int const list_top = pad + label_h + ScaleDip(8, dpi_);
    int const list_w = rc.right - 3 * pad - btn_w;
    int const list_h = rc.bottom - list_top - btn_h - 2 * pad;

    list_hwnd_ = CreateWindowExW(
        WS_EX_CLIENTEDGE,
        WC_LISTVIEWW,
        L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_NOCOLUMNHEADER |
            LVS_SINGLESEL | LVS_SHOWSELALWAYS,
        pad,
        list_top,
        list_w,
        list_h,
        hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdList)),
        inst,
        nullptr);
    SendMessageW(list_hwnd_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
    ListView_SetExtendedListViewStyle(
        list_hwnd_,
        LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    SetWindowTheme(list_hwnd_, L"Explorer", nullptr);

    LVCOLUMNW col = {};
    col.mask = LVCF_WIDTH;
    col.cx = list_w - ScaleDip(8, dpi_);
    ListView_InsertColumn(list_hwnd_, 0, &col);

    int const side_x = pad + list_w + pad;
    move_up_hwnd_ = CreateWindowExW(
        0,
        L"BUTTON",
        L"Move Up",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        side_x,
        list_top,
        btn_w,
        btn_h,
        hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdMoveUp)),
        inst,
        nullptr);
    SendMessageW(move_up_hwnd_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);

    move_down_hwnd_ = CreateWindowExW(
        0,
        L"BUTTON",
        L"Move Down",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        side_x,
        list_top + btn_h + ScaleDip(8, dpi_),
        btn_w,
        btn_h,
        hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdMoveDown)),
        inst,
        nullptr);
    SendMessageW(move_down_hwnd_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);

    int const ok_y = rc.bottom - pad - btn_h;
    int const cancel_x = rc.right - pad - btn_w;
    int const ok_x = cancel_x - ScaleDip(8, dpi_) - btn_w;

    HWND ok_btn = CreateWindowExW(
        0,
        L"BUTTON",
        L"OK",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        ok_x,
        ok_y,
        btn_w,
        btn_h,
        hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDOK)),
        inst,
        nullptr);
    SendMessageW(ok_btn, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);

    HWND cancel_btn = CreateWindowExW(
        0,
        L"BUTTON",
        L"Cancel",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        cancel_x,
        ok_y,
        btn_w,
        btn_h,
        hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDCANCEL)),
        inst,
        nullptr);
    SendMessageW(cancel_btn, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);

    PopulateList(0);
  }

  void PopulateList(int select_row) {
    populating_ = true;
    ListView_DeleteAllItems(list_hwnd_);
    for(std::size_t i = 0; i < columns_.size(); ++i) {
      std::wstring title = ArrangeColumnTitle(columns_[i].attribute);
      LVITEMW item = {};
      item.mask = LVIF_TEXT;
      item.iItem = static_cast<int>(i);
      item.pszText = title.data();
      ListView_InsertItem(list_hwnd_, &item);
      ListView_SetCheckState(
          list_hwnd_,
          static_cast<int>(i),
          columns_[i].visible ? TRUE : FALSE);
    }
    if(select_row >= 0 && static_cast<std::size_t>(select_row) < columns_.size()) {
      ListView_SetItemState(
          list_hwnd_,
          select_row,
          LVIS_SELECTED | LVIS_FOCUSED,
          LVIS_SELECTED | LVIS_FOCUSED);
    }
    populating_ = false;
    UpdateMoveButtons();
  }

  void MoveSelected(int delta) {
    int const row = ListView_GetNextItem(list_hwnd_, -1, LVNI_SELECTED);
    int const target = row + delta;
    if(row < 0 || target < 0 || static_cast<std::size_t>(row) >= columns_.size() ||
       static_cast<std::size_t>(target) >= columns_.size()) {
      return;
    }
    std::swap(
        columns_[static_cast<std::size_t>(row)],
        columns_[static_cast<std::size_t>(target)]);
    PopulateList(target);
  }

  void OnCheckboxChanged(int row, bool checked) {
    if(row < 0 || static_cast<std::size_t>(row) >= columns_.size()) {
      return;
    }
    if(!checked) {
      auto const visible_count = std::ranges::count_if(columns_, [](auto const& c) {
        return c.visible;
      });
      if(visible_count <= 1) {
        populating_ = true;
        ListView_SetCheckState(list_hwnd_, row, TRUE);
        populating_ = false;
        return;
      }
    }
    columns_[static_cast<std::size_t>(row)].visible = checked;
  }

  void UpdateMoveButtons() {
    int const row = ListView_GetNextItem(list_hwnd_, -1, LVNI_SELECTED);
    EnableWindow(move_up_hwnd_, row > 0 ? TRUE : FALSE);
    EnableWindow(
        move_down_hwnd_,
        (row >= 0 && static_cast<std::size_t>(row + 1) < columns_.size()) ? TRUE
                                                                          : FALSE);
  }

  HWND parent_ = nullptr;
  HWND hwnd_ = nullptr;
  HWND list_hwnd_ = nullptr;
  HWND move_up_hwnd_ = nullptr;
  HWND move_down_hwnd_ = nullptr;
  HFONT font_ = nullptr;
  UINT dpi_ = USER_DEFAULT_SCREEN_DPI;
  std::vector<fission::ui::RecordListColumn> columns_;
  bool populating_ = false;
  bool done_ = false;
  bool accepted_ = false;
};

} // namespace

std::optional<fission::ui::RecordListLayout> ShowArrangeColumnsDialog(
    void* parent_hwnd,
    fission::ui::RecordListLayout const& current) {
  ArrangeColumnsDialogImpl dialog(static_cast<HWND>(parent_hwnd), current);
  return dialog.RunModal();
}
