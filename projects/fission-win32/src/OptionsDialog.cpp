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
#include "OptionsDialog.hpp"

#include <windows.h>

#include <commctrl.h>
#include <shellapi.h>
#include <uxtheme.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <numeric>
#include <string>
#include <vector>

#include "Win32Util.hpp"
#include "fission/ui/Formatting.hpp"
#include "fission/ui/StatusFormatting.hpp"

namespace {

using fission::ui::ByteSizeScale;
using fission::win32::AddControlTooltip;
using fission::win32::CreateTooltipControl;
using fission::win32::CreateUiFont;
using fission::win32::GetWindowDpi;
using fission::win32::ScaleDip;
using fission::win32::Utf8ToWide;

constexpr wchar_t const* kOptionsClassName = L"FissionOptionsDialog";
constexpr wchar_t const* kPageClassName = L"FissionOptionsPage";

enum ControlId : int {
  kIdTab = 100,
  kIdVolumesList = 101,
  kIdFileSize = 201,
  kIdDirSize = 202,
  kIdModDate = 203,
  kIdCreDate = 204,
  kIdAccDate = 205,
  kIdFastSortBase = 210,
  kIdRescanNow = 220,
  kIdResetColumns = 301,
  kIdSizeScale = 302,
};

enum VolumeIcon : int {
  kIconInternal = 0,
  kIconExternal = 1,
  kIconReadOnly = 2,
  kIconFolder = 3,
};

std::wstring StoreDateTip(wchar_t const* date) {
  return std::wstring(L"Store the ") + date +
         L" date of every file and folder.\r\n"
         L"Uses 8 bytes per file or folder.";
}

std::wstring FastSortDateTip(wchar_t const* date) {
  return std::wstring(L"Keep every file and folder in order of ") + date +
         L" date, so that sorting by it is immediate.\r\n"
         L"Uses 4 bytes per file or folder, and needs the " +
         date + L" date stored: 12 bytes per file or folder in all.";
}

HIMAGELIST CreateVolumeImageList(UINT dpi) {
  int const sz = ScaleDip(16, dpi);
  HIMAGELIST list = ImageList_Create(sz, sz, ILC_COLOR32 | ILC_MASK, 4, 0);
  if(!list) {
    return nullptr;
  }
  std::array<SHSTOCKICONID, 4> const stock_ids = {
      SIID_DRIVEFIXED,
      SIID_DRIVEREMOVE,
      SIID_DRIVECD,
      SIID_FOLDER,
  };
  for(SHSTOCKICONID id : stock_ids) {
    SHSTOCKICONINFO sii = {};
    sii.cbSize = sizeof(sii);
    if(SUCCEEDED(SHGetStockIconInfo(id, SHGSI_ICON | SHGSI_SMALLICON, &sii)) &&
       sii.hIcon) {
      ImageList_AddIcon(list, sii.hIcon);
      DestroyIcon(sii.hIcon);
    }
  }
  return list;
}

} // namespace

class OptionsDialog::Impl {
 public:
  Impl() {
    fast_sort_boxes_.fill(nullptr);
    RegisterWindowClasses();
  }

  ~Impl() {
    CleanupResources();
  }

  void SetVolumeInfo(
      std::span<VolumeInformation const> system_volumes,
      std::span<VolumeInformation const> selected_volumes) {
    known_volumes_ = system_volumes;
    volume_order_ = fission::ui::OrderVolumesByKind(system_volumes);

    volume_checked_.assign(system_volumes.size(), false);
    for(std::size_t i = 0; i < system_volumes.size(); ++i) {
      if(std::ranges::find(selected_volumes, system_volumes[i]) !=
         selected_volumes.end()) {
        volume_checked_[i] = true;
      }
    }
  }

  std::vector<VolumeInformation> GetCheckedVolumes() const {
    std::vector<VolumeInformation> result;
    for(std::size_t i = 0; i < known_volumes_.size(); ++i) {
      if(volume_checked_[i]) {
        result.push_back(known_volumes_[i]);
      }
    }
    return result;
  }

  void SetIndexSettings(
      fission::ui::IndexSettings const& settings,
      std::uint64_t files,
      std::uint64_t directories) {
    index_settings_ = settings.normalised();
    files_ = files;
    directories_ = directories;
  }

  fission::ui::IndexSettings GetIndexSettings() const {
    return index_settings_;
  }

  bool RescanRequested() const {
    return rescan_requested_;
  }

  bool ResetColumnsRequested() const {
    return reset_columns_;
  }

  void SetSizeScale(ByteSizeScale scale) {
    size_scale_ = scale;
  }

  ByteSizeScale GetSizeScale() const {
    return size_scale_;
  }

  bool ShowModal(HWND parent) {
    parent_ = parent;
    dpi_ = GetWindowDpi(parent);
    done_ = false;
    accepted_ = false;

    int const width = ScaleDip(620, dpi_);
    int const height = ScaleDip(460, dpi_);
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
        kOptionsClassName,
        L"Options",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_VISIBLE,
        x,
        y,
        width,
        height,
        parent_,
        nullptr,
        GetModuleHandleW(nullptr),
        this);
    if(!hwnd_) {
      return false;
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

    if(accepted_) {
      ReadControlsIntoState();
    }

    if(parent_) {
      EnableWindow(parent_, TRUE);
      SetForegroundWindow(parent_);
    }
    if(hwnd_) {
      DestroyWindow(hwnd_);
      hwnd_ = nullptr;
    }
    CleanupResources();
    return accepted_;
  }

 private:
  static void RegisterWindowClasses() {
    static bool registered = false;
    if(registered) {
      return;
    }
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &Impl::WndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kOptionsClassName;
    RegisterClassExW(&wc);

    WNDCLASSEXW pwc = {};
    pwc.cbSize = sizeof(pwc);
    pwc.lpfnWndProc = &Impl::PageWndProc;
    pwc.hInstance = inst;
    pwc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    pwc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    pwc.lpszClassName = kPageClassName;
    RegisterClassExW(&pwc);

    registered = true;
  }

  static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    Impl* self = nullptr;
    if(msg == WM_NCCREATE) {
      auto const* cs = reinterpret_cast<CREATESTRUCTW const*>(lparam);
      self = static_cast<Impl*>(cs->lpCreateParams);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
      self->hwnd_ = hwnd;
    }
    else {
      self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if(self) {
      return self->HandleMessage(msg, wparam, lparam);
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
  }

  static LRESULT CALLBACK PageWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    if(msg == WM_COMMAND || msg == WM_NOTIFY) {
      return SendMessageW(GetParent(hwnd), msg, wparam, lparam);
    }
    if(msg == WM_CTLCOLORSTATIC || msg == WM_CTLCOLORBTN) {
      SetBkMode(reinterpret_cast<HDC>(wparam), TRANSPARENT);
      return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
  }

  void CleanupResources() {
    if(font_) {
      DeleteObject(font_);
      font_ = nullptr;
    }
    if(bold_font_) {
      DeleteObject(bold_font_);
      bold_font_ = nullptr;
    }
    if(volume_icons_) {
      ImageList_Destroy(volume_icons_);
      volume_icons_ = nullptr;
    }
  }

  LRESULT HandleMessage(UINT msg, WPARAM wparam, LPARAM lparam) {
    switch(msg) {
      case WM_CREATE:
        BuildControls();
        LayoutControls();
        return 0;
      case WM_SIZE:
        LayoutControls();
        return 0;
      case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lparam);
        mmi->ptMinTrackSize.x = ScaleDip(520, dpi_);
        mmi->ptMinTrackSize.y = ScaleDip(370, dpi_);
        return 0;
      }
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
        if(id == kIdRescanNow) {
          rescan_requested_ = true;
          SetWindowTextW(rescan_button_, L"Index Will Be Rescanned");
          EnableWindow(rescan_button_, FALSE);
          return 0;
        }
        if(id == kIdResetColumns) {
          reset_columns_ = true;
          SetWindowTextW(reset_button_, L"Columns Will Be Reset");
          EnableWindow(reset_button_, FALSE);
          return 0;
        }
        if(id == kIdFileSize || id == kIdDirSize || id == kIdModDate ||
           id == kIdCreDate || id == kIdAccDate ||
           (id >= kIdFastSortBase &&
            id < kIdFastSortBase +
                     static_cast<int>(fission::ui::kFastSortAttributes.size()))) {
          OnIndexOptionChanged(reinterpret_cast<HWND>(lparam));
          return 0;
        }
        break;
      }
      case WM_NOTIFY: {
        auto const* nmhdr = reinterpret_cast<NMHDR const*>(lparam);
        if(nmhdr->hwndFrom == tab_hwnd_ && nmhdr->code == TCN_SELCHANGE) {
          ShowActiveTab();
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
    font_ = CreateUiFont(dpi_, false);
    bold_font_ = CreateUiFont(dpi_, true);
    tooltip_ = CreateTooltipControl(hwnd_);
    HINSTANCE inst = GetModuleHandleW(nullptr);

    tab_hwnd_ = CreateWindowExW(
        0,
        WC_TABCONTROLW,
        L"",
        WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_TABSTOP,
        0,
        0,
        100,
        100,
        hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdTab)),
        inst,
        nullptr);
    SendMessageW(tab_hwnd_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);

    auto add_tab = [&](int idx, wchar_t const* title) {
      TCITEMW ti = {};
      ti.mask = TCIF_TEXT;
      ti.pszText = const_cast<LPWSTR>(title);
      TabCtrl_InsertItem(tab_hwnd_, idx, &ti);
    };
    add_tab(0, L"Volumes");
    add_tab(1, L"Indexes");
    add_tab(2, L"View");

    BuildVolumesPage();
    BuildIndexesPage();
    BuildViewPage();

    ok_button_ = CreateWindowExW(
        0,
        L"BUTTON",
        L"OK",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        0,
        0,
        80,
        26,
        hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDOK)),
        inst,
        nullptr);
    SendMessageW(ok_button_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);

    cancel_button_ = CreateWindowExW(
        0,
        L"BUTTON",
        L"Cancel",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0,
        0,
        80,
        26,
        hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDCANCEL)),
        inst,
        nullptr);
    SendMessageW(cancel_button_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);

    ShowActiveTab();
  }

  HWND CreatePageWindow() {
    return CreateWindowExW(
        WS_EX_CONTROLPARENT,
        kPageClassName,
        L"",
        WS_CHILD | WS_CLIPCHILDREN,
        0,
        0,
        100,
        100,
        hwnd_,
        nullptr,
        GetModuleHandleW(nullptr),
        nullptr);
  }

  void BuildVolumesPage() {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    volumes_page_ = CreatePageWindow();

    volumes_list_ = CreateWindowExW(
        WS_EX_CLIENTEDGE,
        WC_LISTVIEWW,
        L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SHOWSELALWAYS,
        0,
        0,
        100,
        100,
        volumes_page_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdVolumesList)),
        inst,
        nullptr);
    SendMessageW(volumes_list_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
    ListView_SetExtendedListViewStyle(
        volumes_list_,
        LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    SetWindowTheme(volumes_list_, L"Explorer", nullptr);

    volume_icons_ = CreateVolumeImageList(dpi_);
    if(volume_icons_) {
      ListView_SetImageList(volumes_list_, volume_icons_, LVSIL_SMALL);
    }

    auto add_col = [&](int idx, wchar_t const* title, int dip_w) {
      LVCOLUMNW col = {};
      col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
      col.fmt = LVCFMT_LEFT;
      col.cx = ScaleDip(dip_w, dpi_);
      col.pszText = const_cast<LPWSTR>(title);
      ListView_InsertColumn(volumes_list_, idx, &col);
    };
    add_col(0, L"Name", 190);
    add_col(1, L"Kind", 110);
    add_col(2, L"Path", 240);

    for(std::size_t i = 0; i < volume_order_.size(); ++i) {
      std::size_t const vol_idx = volume_order_[i];
      auto const& volume = known_volumes_[vol_idx];
      int icon = kIconFolder;
      switch(volume.kind()) {
        case VolumeKind::Internal:
          icon = kIconInternal;
          break;
        case VolumeKind::External:
          icon = (volume.flags() & VolumeFlags::ReadOnly) ? kIconReadOnly
                                                          : kIconExternal;
          break;
        case VolumeKind::Network:
        case VolumeKind::CloudStorage:
          icon = kIconFolder;
          break;
      }
      std::wstring name = volume.name().wstring();
      std::wstring mount = volume.mount_point().wstring();
      LVITEMW item = {};
      item.mask = LVIF_TEXT | LVIF_IMAGE | LVIF_PARAM;
      item.iItem = static_cast<int>(i);
      item.pszText = name.data();
      item.iImage = icon;
      item.lParam = static_cast<LPARAM>(vol_idx);
      ListView_InsertItem(volumes_list_, &item);
      std::wstring kind_text = Utf8ToWide(
          fission::ui::VolumeKindLabel(volume.kind()));
      ListView_SetItemText(volumes_list_, static_cast<int>(i), 1, kind_text.data());
      ListView_SetItemText(volumes_list_, static_cast<int>(i), 2, mount.data());
      ListView_SetCheckState(
          volumes_list_,
          static_cast<int>(i),
          volume_checked_[vol_idx] ? TRUE : FALSE);
    }

    volumes_note_ = CreateWindowExW(
        0,
        L"STATIC",
        L"Internal volumes are indexed unless you untick them. External "
        L"volumes, network shares and cloud storage are only indexed if you "
        L"tick them. Network shares only show changes made on this computer "
        L"until they're scanned again.",
        WS_CHILD | WS_VISIBLE | SS_LEFT,
        0,
        0,
        100,
        60,
        volumes_page_,
        nullptr,
        inst,
        nullptr);
    SendMessageW(volumes_note_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
  }

  void BuildIndexesPage() {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    indexes_page_ = CreatePageWindow();

    int const x_label = ScaleDip(14, dpi_);
    int const x_store = ScaleDip(150, dpi_);
    int const x_sort = ScaleDip(230, dpi_);
    int const row_h = ScaleDip(24, dpi_);
    int const box_sz = ScaleDip(18, dpi_);
    int y = ScaleDip(14, dpi_);

    auto make_label = [&](int x,
                          int w,
                          wchar_t const* text,
                          bool bold,
                          std::wstring const& tip = {}) {
      HWND lbl = CreateWindowExW(
          0,
          L"STATIC",
          text,
          WS_CHILD | WS_VISIBLE | SS_NOTIFY,
          x,
          y,
          w,
          ScaleDip(18, dpi_),
          indexes_page_,
          nullptr,
          inst,
          nullptr);
      SendMessageW(
          lbl,
          WM_SETFONT,
          reinterpret_cast<WPARAM>(bold ? bold_font_ : font_),
          TRUE);
      if(!tip.empty()) {
        AddControlTooltip(tooltip_, lbl, tip);
      }
      return lbl;
    };

    auto make_box = [&](int x, int id, std::wstring const& tip) {
      HWND box = CreateWindowExW(
          0,
          L"BUTTON",
          L"",
          WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
          x + ScaleDip(12, dpi_),
          y,
          box_sz,
          box_sz,
          indexes_page_,
          reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
          inst,
          nullptr);
      if(!tip.empty()) {
        AddControlTooltip(tooltip_, box, tip);
      }
      return box;
    };

    auto fast_sort_index = [](fsdb::RecordAttribute attr) {
      auto const it = std::ranges::find(fission::ui::kFastSortAttributes, attr);
      return static_cast<std::size_t>(
          it - fission::ui::kFastSortAttributes.begin());
    };

    make_label(x_store, ScaleDip(60, dpi_), L"Store", true);
    make_label(x_sort, ScaleDip(80, dpi_), L"Fast sort", true);
    y += row_h;

    std::wstring const name_tip =
        L"Names are always stored.\r\n"
        L"A fast sort keeps every file and folder in name order, so that "
        L"sorting by name is immediate. It uses 4 bytes per file or folder.";
    make_label(x_label, ScaleDip(120, dpi_), L"Name", false, name_tip);
    HWND name_store = make_box(x_store, 0, name_tip);
    SendMessageW(name_store, BM_SETCHECK, BST_CHECKED, 0);
    EnableWindow(name_store, FALSE);
    auto const name_idx = fast_sort_index(fsdb::RecordAttribute::Name);
    fast_sort_boxes_[name_idx] =
        make_box(x_sort, kIdFastSortBase + static_cast<int>(name_idx), name_tip);
    y += row_h;

    std::wstring const file_size_tip =
        L"Store the size of every file.\r\nUses 8 bytes per file.";
    std::wstring const size_sort_tip =
        L"Keep every file and folder in size order, so that sorting by size is "
        L"immediate.\r\n"
        L"Uses 4 bytes per file or folder, and needs file sizes stored: 12 "
        L"bytes per file in all. Without folder sizes, folders sort before "
        L"files.";
    make_label(x_label, ScaleDip(120, dpi_), L"File size", false, file_size_tip);
    file_size_box_ = make_box(x_store, kIdFileSize, file_size_tip);
    auto const size_idx = fast_sort_index(fsdb::RecordAttribute::Size);
    fast_sort_boxes_[size_idx] = make_box(
        x_sort,
        kIdFastSortBase + static_cast<int>(size_idx),
        size_sort_tip);
    y += row_h;

    std::wstring const dir_size_tip =
        L"Store the total size of the files below every folder.\r\n"
        L"Uses 8 bytes per folder, and needs file sizes stored. Folder sizes "
        L"are calculated from the file sizes, which takes extra time after "
        L"scanning and when files change.";
    make_label(x_label, ScaleDip(120, dpi_), L"Folder size", false, dir_size_tip);
    directory_size_box_ = make_box(x_store, kIdDirSize, dir_size_tip);
    y += row_h;

    auto add_date_row = [&](wchar_t const* label,
                            wchar_t const* kind,
                            int store_id,
                            HWND& store_box,
                            fsdb::RecordAttribute attr) {
      std::wstring const store_tip = StoreDateTip(kind);
      std::wstring const sort_tip = FastSortDateTip(kind);
      make_label(x_label, ScaleDip(120, dpi_), label, false, store_tip);
      store_box = make_box(x_store, store_id, store_tip);
      auto const idx = fast_sort_index(attr);
      fast_sort_boxes_[idx] =
          make_box(x_sort, kIdFastSortBase + static_cast<int>(idx), sort_tip);
      y += row_h;
    };

    add_date_row(
        L"Date modified",
        L"modified",
        kIdModDate,
        modified_date_box_,
        fsdb::RecordAttribute::ModifiedDate);
    add_date_row(
        L"Date created",
        L"created",
        kIdCreDate,
        created_date_box_,
        fsdb::RecordAttribute::CreatedDate);
    add_date_row(
        L"Date accessed",
        L"accessed",
        kIdAccDate,
        accessed_date_box_,
        fsdb::RecordAttribute::AccessedDate);

    memory_estimate_label_ = CreateWindowExW(
        0,
        L"STATIC",
        L"",
        WS_CHILD | WS_VISIBLE | SS_LEFT,
        x_label,
        y + ScaleDip(10, dpi_),
        ScaleDip(540, dpi_),
        ScaleDip(36, dpi_),
        indexes_page_,
        nullptr,
        inst,
        nullptr);
    SendMessageW(
        memory_estimate_label_,
        WM_SETFONT,
        reinterpret_cast<WPARAM>(font_),
        TRUE);

    indexes_note_ = CreateWindowExW(
        0,
        L"STATIC",
        L"Without a fast sort, results are sorted when you sort by the "
        L"column, which takes longer the more results there are.\r\n"
        L"Storing something new rescans the selected volumes. Removing "
        L"things and changing fast sorts doesn't.",
        WS_CHILD | WS_VISIBLE | SS_LEFT,
        x_label,
        y + ScaleDip(52, dpi_),
        ScaleDip(540, dpi_),
        ScaleDip(56, dpi_),
        indexes_page_,
        nullptr,
        inst,
        nullptr);
    SendMessageW(indexes_note_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);

    rescan_button_ = CreateWindowExW(
        0,
        L"BUTTON",
        L"Rescan Now",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        x_label,
        y + ScaleDip(114, dpi_),
        ScaleDip(170, dpi_),
        ScaleDip(26, dpi_),
        indexes_page_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdRescanNow)),
        inst,
        nullptr);
    SendMessageW(rescan_button_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
    AddControlTooltip(
        tooltip_,
        rescan_button_,
        L"Rebuild the index from scratch for the selected volumes when you "
        L"press OK.");

    ApplyIndexSettingsToControls(index_settings_);
  }

  void BuildViewPage() {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    view_page_ = CreatePageWindow();

    int const pad = ScaleDip(14, dpi_);
    view_note_ = CreateWindowExW(
        0,
        L"STATIC",
        L"Right-click a column heading in the results to show, hide or "
        L"arrange the columns.",
        WS_CHILD | WS_VISIBLE | SS_LEFT,
        pad,
        pad,
        ScaleDip(520, dpi_),
        ScaleDip(24, dpi_),
        view_page_,
        nullptr,
        inst,
        nullptr);
    SendMessageW(view_note_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);

    reset_button_ = CreateWindowExW(
        0,
        L"BUTTON",
        L"Reset Columns",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        pad,
        pad + ScaleDip(32, dpi_),
        ScaleDip(160, dpi_),
        ScaleDip(26, dpi_),
        view_page_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdResetColumns)),
        inst,
        nullptr);
    SendMessageW(reset_button_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
    AddControlTooltip(
        tooltip_,
        reset_button_,
        L"Show every column again, in the default order and widths, when you "
        L"press OK.");

    int const row_y = pad + ScaleDip(76, dpi_);
    HWND size_lbl = CreateWindowExW(
        0,
        L"STATIC",
        L"Show sizes:",
        WS_CHILD | WS_VISIBLE,
        pad,
        row_y + ScaleDip(3, dpi_),
        ScaleDip(80, dpi_),
        ScaleDip(20, dpi_),
        view_page_,
        nullptr,
        inst,
        nullptr);
    SendMessageW(size_lbl, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);

    size_scale_combo_ = CreateWindowExW(
        0,
        WC_COMBOBOXW,
        L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
        pad + ScaleDip(84, dpi_),
        row_y,
        ScaleDip(260, dpi_),
        ScaleDip(120, dpi_),
        view_page_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdSizeScale)),
        inst,
        nullptr);
    SendMessageW(size_scale_combo_, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
    SendMessageW(
        size_scale_combo_,
        CB_ADDSTRING,
        0,
        reinterpret_cast<LPARAM>(L"In KiB, so that they line up"));
    SendMessageW(
        size_scale_combo_,
        CB_ADDSTRING,
        0,
        reinterpret_cast<LPARAM>(L"In KiB, MiB or GiB, whichever fits"));
    SendMessageW(size_scale_combo_, CB_SETCURSEL, static_cast<WPARAM>(size_scale_), 0);
  }

  void LayoutControls() {
    if(!tab_hwnd_) {
      return;
    }
    RECT rc = {};
    GetClientRect(hwnd_, &rc);
    int const pad = ScaleDip(10, dpi_);
    int const btn_w = ScaleDip(82, dpi_);
    int const btn_h = ScaleDip(26, dpi_);

    int const tab_h = rc.bottom - 3 * pad - btn_h;
    MoveWindow(tab_hwnd_, pad, pad, rc.right - 2 * pad, tab_h, TRUE);

    RECT page_rc = {pad, pad, rc.right - pad, pad + tab_h};
    TabCtrl_AdjustRect(tab_hwnd_, FALSE, &page_rc);
    int const pw = page_rc.right - page_rc.left;
    int const ph = page_rc.bottom - page_rc.top;

    for(HWND page : {volumes_page_, indexes_page_, view_page_}) {
      if(page) {
        MoveWindow(page, page_rc.left, page_rc.top, pw, ph, TRUE);
      }
    }

    if(volumes_list_ && volumes_note_) {
      int const inner = ScaleDip(8, dpi_);
      int const note_h = ScaleDip(54, dpi_);
      MoveWindow(
          volumes_list_,
          inner,
          inner,
          pw - 2 * inner,
          std::max(ScaleDip(60, dpi_), ph - 3 * inner - note_h),
          TRUE);
      MoveWindow(volumes_note_, inner, ph - inner - note_h, pw - 2 * inner, note_h, TRUE);
    }

    int const btn_y = rc.bottom - pad - btn_h;
    int const cancel_x = rc.right - pad - btn_w;
    int const ok_x = cancel_x - ScaleDip(8, dpi_) - btn_w;
    MoveWindow(ok_button_, ok_x, btn_y, btn_w, btn_h, TRUE);
    MoveWindow(cancel_button_, cancel_x, btn_y, btn_w, btn_h, TRUE);
  }

  void ShowActiveTab() {
    int const sel = TabCtrl_GetCurSel(tab_hwnd_);
    ShowWindow(volumes_page_, sel == 0 ? SW_SHOW : SW_HIDE);
    ShowWindow(indexes_page_, sel == 1 ? SW_SHOW : SW_HIDE);
    ShowWindow(view_page_, sel == 2 ? SW_SHOW : SW_HIDE);
  }

  fission::ui::IndexSettings ReadIndexControls() const {
    auto checked = [](HWND box) {
      return SendMessageW(box, BM_GETCHECK, 0, 0) == BST_CHECKED;
    };
    fission::ui::IndexSettings s;
    s.file_size = checked(file_size_box_);
    s.directory_size = checked(directory_size_box_);
    s.modified_date = checked(modified_date_box_);
    s.created_date = checked(created_date_box_);
    s.accessed_date = checked(accessed_date_box_);
    for(std::size_t i = 0; i < fast_sort_boxes_.size(); ++i) {
      s.set_fast_sort(
          fission::ui::kFastSortAttributes[i],
          checked(fast_sort_boxes_[i]));
    }
    return s;
  }

  void ApplyIndexSettingsToControls(fission::ui::IndexSettings const& settings) {
    auto set = [](HWND box, bool value) {
      SendMessageW(box, BM_SETCHECK, value ? BST_CHECKED : BST_UNCHECKED, 0);
    };
    set(file_size_box_, settings.file_size);
    set(directory_size_box_, settings.directory_size);
    set(modified_date_box_, settings.modified_date);
    set(created_date_box_, settings.created_date);
    set(accessed_date_box_, settings.accessed_date);
    for(std::size_t i = 0; i < fast_sort_boxes_.size(); ++i) {
      set(fast_sort_boxes_[i],
          settings.fast_sorts(fission::ui::kFastSortAttributes[i]));
    }
    UpdateMemoryEstimate();
  }

  void OnIndexOptionChanged(HWND source) {
    auto s = ReadIndexControls();
    bool const is_checked = SendMessageW(source, BM_GETCHECK, 0, 0) == BST_CHECKED;
    if(!is_checked) {
      if(source == file_size_box_) {
        s.directory_size = false;
        s.fast_size_sort = false;
      }
      else if(source == modified_date_box_) {
        s.fast_modified_sort = false;
      }
      else if(source == created_date_box_) {
        s.fast_created_sort = false;
      }
      else if(source == accessed_date_box_) {
        s.fast_accessed_sort = false;
      }
    }
    ApplyIndexSettingsToControls(s.normalised());
  }

  void UpdateMemoryEstimate() {
    std::wstring const text = Utf8ToWide(
        fission::ui::FormatIndexMemoryEstimate(ReadIndexControls(), files_, directories_));
    SetWindowTextW(memory_estimate_label_, text.c_str());
  }

  void ReadControlsIntoState() {
    int const count = ListView_GetItemCount(volumes_list_);
    for(int i = 0; i < count; ++i) {
      LVITEMW item = {};
      item.mask = LVIF_PARAM;
      item.iItem = i;
      if(ListView_GetItem(volumes_list_, &item)) {
        auto const vol_idx = static_cast<std::size_t>(item.lParam);
        if(vol_idx < volume_checked_.size()) {
          volume_checked_[vol_idx] = ListView_GetCheckState(volumes_list_, i) !=
                                     FALSE;
        }
      }
    }
    index_settings_ = ReadIndexControls().normalised();
    LRESULT const sel = SendMessageW(size_scale_combo_, CB_GETCURSEL, 0, 0);
    size_scale_ = (sel == static_cast<LRESULT>(ByteSizeScale::LargestUnit))
                      ? ByteSizeScale::LargestUnit
                      : ByteSizeScale::Kibibytes;
  }

  HWND parent_ = nullptr;
  HWND hwnd_ = nullptr;
  HWND tab_hwnd_ = nullptr;
  HWND ok_button_ = nullptr;
  HWND cancel_button_ = nullptr;
  HWND tooltip_ = nullptr;
  HFONT font_ = nullptr;
  HFONT bold_font_ = nullptr;
  UINT dpi_ = USER_DEFAULT_SCREEN_DPI;

  // Volumes tab
  HWND volumes_page_ = nullptr;
  HWND volumes_list_ = nullptr;
  HWND volumes_note_ = nullptr;
  HIMAGELIST volume_icons_ = nullptr;
  std::span<VolumeInformation const> known_volumes_;
  std::vector<std::size_t> volume_order_;
  std::vector<bool> volume_checked_;

  // Indexes tab
  HWND indexes_page_ = nullptr;
  HWND file_size_box_ = nullptr;
  HWND directory_size_box_ = nullptr;
  HWND modified_date_box_ = nullptr;
  HWND created_date_box_ = nullptr;
  HWND accessed_date_box_ = nullptr;
  std::array<HWND, fission::ui::kFastSortAttributes.size()> fast_sort_boxes_{};
  HWND memory_estimate_label_ = nullptr;
  HWND indexes_note_ = nullptr;
  HWND rescan_button_ = nullptr;
  bool rescan_requested_ = false;
  fission::ui::IndexSettings index_settings_;
  std::uint64_t files_ = 0;
  std::uint64_t directories_ = 0;

  // View tab
  HWND view_page_ = nullptr;
  HWND view_note_ = nullptr;
  HWND reset_button_ = nullptr;
  HWND size_scale_combo_ = nullptr;
  bool reset_columns_ = false;
  ByteSizeScale size_scale_ = ByteSizeScale::Kibibytes;

  bool done_ = false;
  bool accepted_ = false;
};

// ----------------------------------------------------------------------------
// OptionsDialog public C++ API
// ----------------------------------------------------------------------------

OptionsDialog::OptionsDialog()
    : impl_(std::make_unique<Impl>()) {
}

OptionsDialog::~OptionsDialog() = default;

void OptionsDialog::SetVolumeInfo(
    std::span<VolumeInformation const> system_volumes,
    std::span<VolumeInformation const> selected_volumes) {
  impl_->SetVolumeInfo(system_volumes, selected_volumes);
}

std::vector<VolumeInformation> OptionsDialog::GetCheckedVolumes() const {
  return impl_->GetCheckedVolumes();
}

void OptionsDialog::SetIndexSettings(
    fission::ui::IndexSettings const& settings,
    std::uint64_t files,
    std::uint64_t directories) {
  impl_->SetIndexSettings(settings, files, directories);
}

fission::ui::IndexSettings OptionsDialog::GetIndexSettings() const {
  return impl_->GetIndexSettings();
}

bool OptionsDialog::RescanRequested() const {
  return impl_->RescanRequested();
}

bool OptionsDialog::ResetColumnsRequested() const {
  return impl_->ResetColumnsRequested();
}

void OptionsDialog::SetSizeScale(ByteSizeScale scale) {
  impl_->SetSizeScale(scale);
}

ByteSizeScale OptionsDialog::GetSizeScale() const {
  return impl_->GetSizeScale();
}

bool OptionsDialog::ShowModal(void* parent_hwnd) {
  return impl_->ShowModal(static_cast<HWND>(parent_hwnd));
}
