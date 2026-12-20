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
#include "MainWindow.hpp"

#include <windows.h>

#include <commctrl.h>
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include <boost/filesystem/operations.hpp>
#include <boost/system/error_code.hpp>

#include "OptionsDialog.hpp"
#include "RecordListView.hpp"
#include "Win32Util.hpp"
#include "absl/log/log.h"
#include "fission/ui/AppSettings.hpp"
#include "fission/ui/DatabaseOperator.hpp"
#include "fission/ui/LogWindowSink.hpp"
#include "fission/ui/ProcessMemory.hpp"
#include "fission/ui/SessionLog.hpp"
#include "fission/ui/StatusFormatting.hpp"
#include "fsdb/Database.hpp"
#include "fsdb/SynchronisedDatabase.hpp"

namespace {

using fission::win32::CreateMonoFont;
using fission::win32::CreateTooltipControl;
using fission::win32::CreateUiFont;
using fission::win32::GetWindowDpi;
using fission::win32::kActivateMessageName;
using fission::win32::kMainWindowClassName;
using fission::win32::kWmLogLine;
using fission::win32::kWmPostCallback;
using fission::win32::kWmTrayIcon;
using fission::win32::MeasureTextWidth;
using fission::win32::ScaleDip;
using fission::win32::Utf8ToWide;
using fission::win32::WideToUtf8;

constexpr wchar_t const* kMainClassName = kMainWindowClassName;
constexpr UINT_PTR kTimerPoll = 1;
constexpr UINT_PTR kTimerMemory = 2;
constexpr UINT kMemoryUpdateIntervalMs = 2000;
constexpr UINT kTrayIconId = 1;
constexpr int kToggleHotkeyId = 1;

std::optional<UINT> VkFromCanonicalKey(std::string_view key) {
  if(key.size() == 1) {
    char const c = key[0];
    if((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
      return static_cast<UINT>(c);
    }
    switch(c) {
      case '-': return VK_OEM_MINUS;
      case '=': return VK_OEM_PLUS;
      case '[': return VK_OEM_4;
      case ']': return VK_OEM_6;
      case '\\': return VK_OEM_5;
      case ';': return VK_OEM_1;
      case '\'': return VK_OEM_7;
      case ',': return VK_OEM_COMMA;
      case '.': return VK_OEM_PERIOD;
      case '/': return VK_OEM_2;
      case '`': return VK_OEM_3;
      default: return std::nullopt;
    }
  }
  if(key.size() >= 2 && key[0] == 'F') {
    int const num = std::atoi(std::string(key.substr(1)).c_str());
    if(num >= 1 && num <= 12) {
      return static_cast<UINT>(VK_F1 + (num - 1));
    }
  }
  if(key == "Space") return VK_SPACE;
  if(key == "Tab") return VK_TAB;
  if(key == "Enter") return VK_RETURN;
  if(key == "Backspace") return VK_BACK;
  if(key == "Delete") return VK_DELETE;
  if(key == "Insert") return VK_INSERT;
  if(key == "Home") return VK_HOME;
  if(key == "End") return VK_END;
  if(key == "PageUp") return VK_PRIOR;
  if(key == "PageDown") return VK_NEXT;
  if(key == "Up") return VK_UP;
  if(key == "Down") return VK_DOWN;
  if(key == "Left") return VK_LEFT;
  if(key == "Right") return VK_RIGHT;
  return std::nullopt;
}

enum ControlId : int {
  kIdSearchEdit = 1001,
  kIdRecordList = 1002,
  kIdLogEdit = 1003,
  kIdStatusBar = 1004,
};

enum MenuId : UINT {
  kIdmExit = 2001,
  kIdmViewLogWindow = 2002,
  kIdmSearchFiles = 2003,
  kIdmSearchDirectories = 2004,
  kIdmSearchPaths = 2005,
  kIdmSearchCaseSensitive = 2006,
  kIdmSearchRegex = 2007,
  kIdmOptions = 2008,
  kIdmAbout = 2009,
  kIdmOpenLogFolder = 2010,
  kIdmOpenDaemonLogFolder = 2011,
  kIdmTrayToggle = 2012,
};

enum StatusField : int {
  kFieldStatus = 0,
  kFieldSelection = 1,
  kFieldObjects = 2,
  kFieldSearchTime = 3,
  kFieldOptions = 4,
  kFieldMemory = 5,
  kFieldCount = 6,
};

} // namespace

class MainWindow::Impl {
 public:
  explicit Impl(MainWindow* owner)
      : owner_(owner)
      , settings_(fission::ui::AppSettings::Load()) {
    filter_options_.files = true;
    filter_options_.directories = true;
    filter_options_.paths = true;
    filter_options_.case_sensitive = false;
    filter_options_.regex = false;

    RegisterWindowClass();

    HINSTANCE inst = GetModuleHandleW(nullptr);
    HMENU menu_bar = BuildMenuBar();
    BuildAccelerators();

    UINT const initial_dpi = GetDpiForSystem();
    int const init_w = ScaleDip(960, initial_dpi);
    int const init_h = ScaleDip(540, initial_dpi);

    hwnd_ = CreateWindowExW(
        0,
        kMainClassName,
        L"Fission",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        init_w,
        init_h,
        nullptr,
        menu_bar,
        inst,
        this);

    if(settings_.window_bounds && settings_.window_bounds->has_position) {
      auto const& b = *settings_.window_bounds;
      RECT target = {b.left, b.top, b.left + b.width, b.top + b.height};
      if(MonitorFromRect(&target, MONITOR_DEFAULTTONULL) != nullptr) {
        WINDOWPLACEMENT wp = {};
        wp.length = sizeof(wp);
        wp.rcNormalPosition = target;
        wp.showCmd = b.maximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
        SetWindowPlacement(hwnd_, &wp);
      }
    }

    db_operator_ = DatabaseOperator::create();
    session_ = std::make_unique<FissionSession>(
        owner_,
        db_operator_.get(),
        fission::ui::DefaultDatabasePath());

    record_list_->SetDatabaseOperator(db_operator_.get());
    record_list_->SetColumnLayout(settings_.columns);
    record_list_->SetSizeScale(settings_.size_scale);
    record_list_->ShowSortIndicatorFor(
        session_->GetSortColumn(),
        session_->IsSortAscending());

    record_list_->SetColumnClickHandler([this](fsdb::RecordAttribute attr) {
      if(session_) {
        session_->SortBy(attr);
      }
    });
    record_list_->SetColumnLayoutChangedHandler([this] {
      settings_.columns = record_list_->GetColumnLayout();
      settings_.Save();
    });
    record_list_->SetSelectionChangedHandler([this] { UpdateStatusSelection(); });

    HWND main_hwnd = hwnd_;
    log_sink_ = std::make_unique<fission::ui::LogWindowSink>([main_hwnd](
                                                                 std::string line) {
      std::wstring wide = Utf8ToWide(line);
      std::wstring crlf;
      crlf.reserve(wide.size() + 4);
      for(wchar_t ch : wide) {
        if(ch == L'\n') {
          crlf += L"\r\n";
        }
        else if(ch != L'\r') {
          crlf += ch;
        }
      }
      auto* payload = new std::wstring(std::move(crlf));
      if(!PostMessageW(main_hwnd, kWmLogLine, 0, reinterpret_cast<LPARAM>(payload))) {
        delete payload;
      }
    });

    session_->SetFilterOptions(filter_options_);
    if(settings_.mount_points) {
      session_->SetPreferredMountPoints(*settings_.mount_points);
    }
    session_->SetIndexSettings(settings_.index);

    UpdateStatusOperation("Idle");
    UpdateStatusSearchOptions();
    UpdateStatusObjects();
    UpdateStatusSelection();
    UpdateStatusSearchTime();
    UpdateStatusMemory();
    SetTimer(hwnd_, kTimerMemory, kMemoryUpdateIntervalMs, nullptr);

    SetFocus(search_hwnd_);

    wm_activate_ = RegisterWindowMessageW(kActivateMessageName);
    wm_taskbar_created_ = RegisterWindowMessageW(L"TaskbarCreated");
    ApplyTrayAndHotkeySettings();

    // Defer session startup until the message loop begins.
    Post([this] {
      if(!shut_down_ && session_) {
        session_->Start();
      }
    });
  }

  ~Impl() {
    Shutdown();
    if(accel_) {
      DestroyAcceleratorTable(accel_);
    }
    if(ui_font_) {
      DeleteObject(ui_font_);
    }
    if(mono_font_) {
      DeleteObject(mono_font_);
    }
  }

  void Show(int show_cmd) {
    if(settings_.window_bounds && settings_.window_bounds->maximized) {
      ShowWindow(hwnd_, SW_SHOWMAXIMIZED);
    }
    else {
      ShowWindow(hwnd_, show_cmd);
    }
    UpdateWindow(hwnd_);
  }

  void* NativeHandle() const {
    return hwnd_;
  }

  void* AcceleratorTable() const {
    return accel_;
  }

  void Post(std::function<void()> f) {
    auto alive_flag = alive_;
    auto* cb = new std::function<void()>([alive_flag, fn = std::move(f)]() {
      if(!alive_flag->load(std::memory_order_acquire)) {
        return;
      }
      fn();
    });
    if(!PostMessageW(hwnd_, kWmPostCallback, 0, reinterpret_cast<LPARAM>(cb))) {
      delete cb;
    }
  }

  void UpdateStatusOperation(std::string_view op) {
    SetStatusText(kFieldStatus, op.empty() ? L"Idle" : Utf8ToWide(op));
  }

  void ShowErrorAlert(std::string_view message) {
    MessageBoxW(hwnd_, Utf8ToWide(message).c_str(), L"Fission", MB_OK | MB_ICONWARNING);
  }

  void HandleViewUpdated() {
    if(!session_) {
      return;
    }
    bool const sort_changed = record_list_->ShowSortIndicatorFor(
        session_->GetSortColumn(),
        session_->IsSortAscending());
    record_list_->HandleDataViewUpdated(
        session_->GetDatabase(),
        session_->GetView(),
        session_->IsSortAscending(),
        sort_changed ? RecordListView::ScrollTo::Start
                     : RecordListView::ScrollTo::SameRecord);
    UpdateStatusObjects();
    UpdateStatusSelection();
    UpdateStatusSearchTime();
  }

  void HandleViewChanged(fsdb::ViewChanges const& changes) {
    record_list_->HandleViewChanged(changes);
    UpdateStatusObjects();
    UpdateStatusSelection();
  }

  void ScheduleTimer(std::chrono::milliseconds delay, std::function<void()> callback) {
    poll_timer_callback_ = std::move(callback);
    UINT const ms = static_cast<UINT>(std::max<long long>(delay.count(), 1));
    SetTimer(hwnd_, kTimerPoll, ms, nullptr);
  }

  void CancelTimer() {
    KillTimer(hwnd_, kTimerPoll);
    poll_timer_callback_ = nullptr;
  }

 private:
  static void RegisterWindowClass() {
    static bool registered = false;
    if(registered) {
      return;
    }
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &Impl::WndProc;
    wc.hInstance = inst;
    wc.hIcon = LoadIconW(inst, L"DefaultTitleBar");
    wc.hIconSm = LoadIconW(inst, L"DefaultTitleBar");
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kMainClassName;
    RegisterClassExW(&wc);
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

  HMENU BuildMenuBar() {
    HMENU bar = CreateMenu();

    HMENU file_menu = CreatePopupMenu();
    AppendMenuW(file_menu, MF_STRING, kIdmExit, L"E&xit\tAlt+X");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(file_menu), L"&File");

    HMENU view_menu = CreatePopupMenu();
    AppendMenuW(
        view_menu,
        MF_STRING | MF_CHECKED,
        kIdmViewLogWindow,
        L"Event Log\tCtrl+L");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(view_menu), L"&View");

    HMENU search_menu = CreatePopupMenu();
    AppendMenuW(search_menu, MF_STRING | MF_CHECKED, kIdmSearchFiles, L"Files");
    AppendMenuW(
        search_menu,
        MF_STRING | MF_CHECKED,
        kIdmSearchDirectories,
        L"Directories");
    AppendMenuW(search_menu, MF_STRING | MF_CHECKED, kIdmSearchPaths, L"Paths");
    AppendMenuW(search_menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(
        search_menu,
        MF_STRING | MF_UNCHECKED,
        kIdmSearchCaseSensitive,
        L"Case Sensitive");
    AppendMenuW(
        search_menu,
        MF_STRING | MF_UNCHECKED,
        kIdmSearchRegex,
        L"Regular Expression");
    AppendMenuW(
        bar,
        MF_POPUP,
        reinterpret_cast<UINT_PTR>(search_menu),
        L"&Search");

    HMENU tools_menu = CreatePopupMenu();
    AppendMenuW(tools_menu, MF_STRING, kIdmOptions, L"&Options...\tCtrl+,");
    AppendMenuW(
        bar,
        MF_POPUP,
        reinterpret_cast<UINT_PTR>(tools_menu),
        L"&Tools");

    HMENU help_menu = CreatePopupMenu();
    AppendMenuW(help_menu, MF_STRING, kIdmOpenLogFolder, L"Open &Log Folder");
    AppendMenuW(
        help_menu,
        MF_STRING,
        kIdmOpenDaemonLogFolder,
        L"Open &Daemon Log Folder");
    AppendMenuW(help_menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(help_menu, MF_STRING, kIdmAbout, L"&About Fission");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(help_menu), L"&Help");

    return bar;
  }

  void BuildAccelerators() {
    std::array<ACCEL, 3> accels = {{
        {FVIRTKEY | FCONTROL, 'L', static_cast<WORD>(kIdmViewLogWindow)},
        {FVIRTKEY | FCONTROL, VK_OEM_COMMA, static_cast<WORD>(kIdmOptions)},
        {FVIRTKEY | FALT, 'X', static_cast<WORD>(kIdmExit)},
    }};
    accel_ = CreateAcceleratorTableW(accels.data(), static_cast<int>(accels.size()));
  }

  LRESULT HandleMessage(UINT msg, WPARAM wparam, LPARAM lparam) {
    switch(msg) {
      case WM_CREATE:
        dpi_ = GetWindowDpi(hwnd_);
        BuildControls();
        LayoutControls();
        return 0;
      case WM_SIZE:
        LayoutControls();
        return 0;
      case WM_DPICHANGED: {
        dpi_ = HIWORD(wparam);
        ApplyFontsForDpi();
        record_list_->SetDpi(dpi_);
        auto const* suggested = reinterpret_cast<RECT const*>(lparam);
        SetWindowPos(
            hwnd_,
            nullptr,
            suggested->left,
            suggested->top,
            suggested->right - suggested->left,
            suggested->bottom - suggested->top,
            SWP_NOZORDER | SWP_NOACTIVATE);
        LayoutControls();
        return 0;
      }
      case WM_COMMAND: {
        int const id = LOWORD(wparam);
        int const code = HIWORD(wparam);
        if(id == kIdSearchEdit && code == EN_CHANGE) {
          OnSearchTextChanged();
          return 0;
        }
        return OnMenuCommand(static_cast<UINT>(id));
      }
      case WM_NOTIFY: {
        std::intptr_t notify_result = 0;
        if(record_list_ && record_list_->HandleNotify(
                               reinterpret_cast<void*>(lparam),
                               &notify_result)) {
          return static_cast<LRESULT>(notify_result);
        }
        break;
      }
      case WM_TIMER: {
        if(wparam == kTimerPoll) {
          KillTimer(hwnd_, kTimerPoll);
          if(poll_timer_callback_) {
            auto cb = std::move(poll_timer_callback_);
            poll_timer_callback_ = nullptr;
            cb();
          }
          return 0;
        }
        if(wparam == kTimerMemory) {
          UpdateStatusMemory();
          return 0;
        }
        break;
      }
      case kWmPostCallback: {
        std::unique_ptr<std::function<void()>> cb(
            reinterpret_cast<std::function<void()>*>(lparam));
        if(cb && *cb) {
          (*cb)();
        }
        return 0;
      }
      case kWmLogLine: {
        std::unique_ptr<std::wstring> line(reinterpret_cast<std::wstring*>(lparam));
        if(line && log_hwnd_) {
          int const len = GetWindowTextLengthW(log_hwnd_);
          SendMessageW(log_hwnd_, EM_SETSEL, len, len);
          SendMessageW(
              log_hwnd_,
              EM_REPLACESEL,
              FALSE,
              reinterpret_cast<LPARAM>(line->c_str()));
        }
        return 0;
      }
      case kWmTrayIcon:
        OnTrayIconEvent(lparam);
        return 0;
      case WM_HOTKEY:
        if(wparam == kToggleHotkeyId) {
          ToggleVisible();
          return 0;
        }
        break;
      case WM_CLOSE:
        if(!quitting_ && settings_.show_tray_icon && settings_.close_to_tray) {
          ShowWindow(hwnd_, SW_HIDE);
          return 0;
        }
        Shutdown();
        DestroyWindow(hwnd_);
        return 0;
      case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
      default:
        if(wm_activate_ != 0 && msg == wm_activate_) {
          ShowAndActivate();
          return 0;
        }
        if(wm_taskbar_created_ != 0 && msg == wm_taskbar_created_) {
          tray_icon_added_ = false;
          if(settings_.show_tray_icon) {
            EnsureTrayIcon();
          }
          return 0;
        }
        break;
    }
    return DefWindowProcW(hwnd_, msg, wparam, lparam);
  }

  void BuildControls() {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    ui_font_ = CreateUiFont(dpi_);
    mono_font_ = CreateMonoFont(dpi_);

    search_hwnd_ = CreateWindowExW(
        WS_EX_CLIENTEDGE,
        L"EDIT",
        L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        0,
        0,
        100,
        24,
        hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdSearchEdit)),
        inst,
        nullptr);
    SendMessageW(search_hwnd_, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_), TRUE);
    SendMessageW(
        search_hwnd_,
        EM_SETCUEBANNER,
        TRUE,
        reinterpret_cast<LPARAM>(L"Search files and folders"));

    record_list_ = std::make_unique<RecordListView>(hwnd_, kIdRecordList);
    record_list_->SetFont(ui_font_);

    log_hwnd_ = CreateWindowExW(
        WS_EX_CLIENTEDGE,
        L"EDIT",
        L"",
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY |
            ES_AUTOVSCROLL,
        0,
        0,
        100,
        100,
        hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdLogEdit)),
        inst,
        nullptr);
    SendMessageW(log_hwnd_, WM_SETFONT, reinterpret_cast<WPARAM>(mono_font_), TRUE);
    SendMessageW(log_hwnd_, EM_SETLIMITTEXT, 0, 0);

    status_hwnd_ = CreateWindowExW(
        0,
        STATUSCLASSNAMEW,
        L"",
        WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
        0,
        0,
        0,
        0,
        hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdStatusBar)),
        inst,
        nullptr);
    SendMessageW(status_hwnd_, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_), TRUE);

    status_tooltip_ = CreateTooltipControl(hwnd_);
    TOOLINFOW ti = {};
    ti.cbSize = sizeof(ti);
    ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd = hwnd_;
    ti.uId = reinterpret_cast<UINT_PTR>(status_hwnd_);
    ti.lpszText = const_cast<LPWSTR>(L"");
    SendMessageW(status_tooltip_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
  }

  void ApplyFontsForDpi() {
    HFONT new_ui = CreateUiFont(dpi_);
    HFONT new_mono = CreateMonoFont(dpi_);
    if(ui_font_) {
      DeleteObject(ui_font_);
    }
    if(mono_font_) {
      DeleteObject(mono_font_);
    }
    ui_font_ = new_ui;
    mono_font_ = new_mono;

    SendMessageW(search_hwnd_, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_), TRUE);
    record_list_->SetFont(ui_font_);
    SendMessageW(log_hwnd_, WM_SETFONT, reinterpret_cast<WPARAM>(mono_font_), TRUE);
    SendMessageW(status_hwnd_, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_), TRUE);
  }

  void LayoutControls() {
    if(!hwnd_ || !search_hwnd_ || !record_list_ || !status_hwnd_) {
      return;
    }
    SendMessageW(status_hwnd_, WM_SIZE, 0, 0);

    RECT rc = {};
    GetClientRect(hwnd_, &rc);
    RECT sb_rc = {};
    GetWindowRect(status_hwnd_, &sb_rc);
    int const status_h = sb_rc.bottom - sb_rc.top;

    UpdateStatusBarParts(rc.right);

    int const pad = ScaleDip(6, dpi_);
    int const search_h = ScaleDip(24, dpi_);
    int const avail_h = std::max<int>(
        0,
        static_cast<int>(rc.bottom) - status_h - 3 * pad - search_h);

    MoveWindow(search_hwnd_, pad, pad, rc.right - 2 * pad, search_h, TRUE);

    int const list_top = 2 * pad + search_h;
    HWND list_hwnd = static_cast<HWND>(record_list_->NativeHandle());
    if(log_visible_) {
      int const log_h = std::max(ScaleDip(60, dpi_), avail_h / 5);
      int const list_h = std::max(ScaleDip(60, dpi_), avail_h - log_h - pad);
      MoveWindow(list_hwnd, pad, list_top, rc.right - 2 * pad, list_h, TRUE);
      MoveWindow(log_hwnd_, pad, list_top + list_h + pad, rc.right - 2 * pad, log_h, TRUE);
    }
    else {
      MoveWindow(list_hwnd, pad, list_top, rc.right - 2 * pad, avail_h, TRUE);
    }
  }

  void UpdateStatusBarParts(int total_width) {
    auto field_w = [&](int min_dip, std::wstring_view sample, int extra_dip = 0) {
      int const padding = ScaleDip(16 + extra_dip, dpi_);
      return std::max(
          ScaleDip(min_dip, dpi_),
          MeasureTextWidth(status_hwnd_, ui_font_, sample) + padding);
    };

    int const w_sel = field_w(200, L"99,999 items selected (1,023.9 MiB)");
    int const w_obj = field_w(180, L"9,999,999 / 9,999,999 objects");
    int const w_time = field_w(70, L"99.999s");
    int const w_opt = field_w(75, L"[F D P C R]");
    int const w_mem = field_w(170, L"1,023.9 MiB (fsdb 1,023.9 MiB)", 20);

    std::array<int, kFieldCount> edges = {};
    edges[kFieldMemory] = -1;
    edges[kFieldOptions] = std::max(0, total_width - w_mem);
    edges[kFieldSearchTime] = std::max(0, edges[kFieldOptions] - w_opt);
    edges[kFieldObjects] = std::max(0, edges[kFieldSearchTime] - w_time);
    edges[kFieldSelection] = std::max(0, edges[kFieldObjects] - w_obj);
    edges[kFieldStatus] = std::max(0, edges[kFieldSelection] - w_sel);

    SendMessageW(
        status_hwnd_,
        SB_SETPARTS,
        kFieldCount,
        reinterpret_cast<LPARAM>(edges.data()));
  }

  void SetStatusText(StatusField field, std::wstring const& text) {
    if(status_hwnd_) {
      SendMessageW(
          status_hwnd_,
          SB_SETTEXTW,
          static_cast<WPARAM>(field),
          reinterpret_cast<LPARAM>(text.c_str()));
    }
  }

  LRESULT OnMenuCommand(UINT id) {
    switch(id) {
      case kIdmExit:
        quitting_ = true;
        PostMessageW(hwnd_, WM_CLOSE, 0, 0);
        return 0;
      case kIdmTrayToggle:
        ToggleVisible();
        return 0;
      case kIdmViewLogWindow: {
        log_visible_ = !log_visible_;
        CheckMenuItem(
            GetMenu(hwnd_),
            kIdmViewLogWindow,
            MF_BYCOMMAND | (log_visible_ ? MF_CHECKED : MF_UNCHECKED));
        ShowWindow(log_hwnd_, log_visible_ ? SW_SHOW : SW_HIDE);
        LayoutControls();
        if(log_visible_) {
          int const len = GetWindowTextLengthW(log_hwnd_);
          SendMessageW(log_hwnd_, EM_SETSEL, len, len);
          SendMessageW(log_hwnd_, EM_SCROLLCARET, 0, 0);
        }
        return 0;
      }
      case kIdmSearchFiles:
        ToggleSearchOption(kIdmSearchFiles, &DatabaseOperator::FilterOptions::files);
        return 0;
      case kIdmSearchDirectories:
        ToggleSearchOption(
            kIdmSearchDirectories,
            &DatabaseOperator::FilterOptions::directories);
        return 0;
      case kIdmSearchPaths:
        ToggleSearchOption(kIdmSearchPaths, &DatabaseOperator::FilterOptions::paths);
        return 0;
      case kIdmSearchCaseSensitive:
        ToggleSearchOption(
            kIdmSearchCaseSensitive,
            &DatabaseOperator::FilterOptions::case_sensitive);
        return 0;
      case kIdmSearchRegex:
        ToggleSearchOption(kIdmSearchRegex, &DatabaseOperator::FilterOptions::regex);
        return 0;
      case kIdmOptions:
        OnClickOptions();
        return 0;
      case kIdmOpenLogFolder:
        OpenLogDirectory(fission::ui::LogDirectory(), "Log folder");
        return 0;
      case kIdmOpenDaemonLogFolder:
        OpenLogDirectory(fission::ui::DaemonLogDirectory(), "Daemon log folder");
        return 0;
      case kIdmAbout:
        MessageBoxW(
            hwnd_,
            L"Fission\r\n\r\n"
            L"Finds files and folders by name, instantly.\r\n"
            L"Copyright (c) 2026 Christopher Glover\r\n"
            L"Licensed under the Apache License, Version 2.0.",
            L"About Fission",
            MB_OK | MB_ICONINFORMATION);
        return 0;
      default:
        break;
    }
    return 0;
  }

  void OpenLogDirectory(boost::filesystem::path const& dir, std::string_view label) {
    if(dir.empty()) {
      ShowErrorAlert("Could not determine " + std::string(label) + ".");
      return;
    }
    boost::system::error_code ec;
    if(!boost::filesystem::is_directory(dir, ec)) {
      ShowErrorAlert(std::string(label) + " does not exist:\n" + dir.string());
      return;
    }
    ShellExecuteW(hwnd_, L"open", dir.native().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
  }

  void ToggleSearchOption(UINT menu_id, bool DatabaseOperator::FilterOptions::* field) {
    filter_options_.*field = !(filter_options_.*field);
    CheckMenuItem(
        GetMenu(hwnd_),
        menu_id,
        MF_BYCOMMAND | (filter_options_.*field ? MF_CHECKED : MF_UNCHECKED));
    if(session_) {
      session_->SetFilterOptions(filter_options_);
    }
    UpdateStatusSearchOptions();
  }

  void OnSearchTextChanged() {
    if(!session_) {
      return;
    }
    int const len = GetWindowTextLengthW(search_hwnd_);
    std::wstring text(static_cast<std::size_t>(len), L'\0');
    if(len > 0) {
      GetWindowTextW(search_hwnd_, text.data(), len + 1);
    }
    session_->SetSearchTerm(WideToUtf8(text));
  }

  void OnClickOptions() {
    if(!session_) {
      return;
    }
    OptionsDialog options;
    options.SetVolumeInfo(
        session_->GetSystemVolumes(),
        session_->GetSelectedVolumes());
    {
      auto const db = session_->GetDatabase().reader();
      options.SetIndexSettings(
          session_->GetIndexSettings(),
          db->file_count(),
          db->directory_count());
    }
    options.SetSizeScale(settings_.size_scale);
    options.SetShowTrayIcon(settings_.show_tray_icon);
    options.SetCloseToTray(settings_.close_to_tray);
    options.SetToggleHotkey(settings_.toggle_hotkey);

    if(options.ShowModal(hwnd_)) {
      session_->SetSelectedVolumes(options.GetCheckedVolumes());
      session_->SetIndexSettings(options.GetIndexSettings());
      if(options.RescanRequested()) {
        session_->Rescan();
      }

      if(options.ResetColumnsRequested()) {
        settings_.columns = fission::ui::RecordListLayout();
        record_list_->SetColumnLayout(settings_.columns);
      }
      settings_.size_scale = options.GetSizeScale();
      record_list_->SetSizeScale(settings_.size_scale);

      settings_.show_tray_icon = options.GetShowTrayIcon();
      settings_.close_to_tray = options.GetCloseToTray();
      settings_.toggle_hotkey = options.GetToggleHotkey();
      ApplyTrayAndHotkeySettings();

      settings_.mount_points = session_->GetSelectedMountPoints();
      settings_.index = session_->GetIndexSettings();
      settings_.Save();
    }
  }

  void UpdateStatusSearchOptions() {
    auto const options = session_ ? session_->GetFilterOptions() : filter_options_;
    SetStatusText(
        kFieldOptions,
        Utf8ToWide(fission::ui::FormatSearchOptions(options)));
  }

  void UpdateStatusObjects() {
    if(!session_) {
      return;
    }
    std::size_t filtered_count = 0;
    std::size_t total_count = 0;
    {
      auto const db = session_->GetDatabase().reader();
      total_count = db->file_count() + db->directory_count();
      filtered_count = session_->GetView().get(db).size();
    }
    SetStatusText(
        kFieldObjects,
        Utf8ToWide(fission::ui::FormatObjectCount(filtered_count, total_count)));
  }

  void UpdateStatusSelection() {
    SetStatusText(
        kFieldSelection,
        Utf8ToWide(
            fission::ui::FormatSelectionStats(record_list_->GetSelectionStats())));
  }

  void UpdateStatusSearchTime() {
    SetStatusText(
        kFieldSearchTime,
        Utf8ToWide(
            fission::ui::FormatSearchDuration(
                session_ ? session_->GetLastSearchDuration() : std::nullopt)));
  }

  void UpdateStatusMemory() {
    auto const status = fission::ui::FormatMemoryStatus(get_process_memory_usage());
    SetStatusText(kFieldMemory, Utf8ToWide(status.summary));
    // Win32 tooltips render \r\n cleanly.
    std::wstring wide = Utf8ToWide(status.tooltip);
    memory_tooltip_.clear();
    memory_tooltip_.reserve(wide.size() + 8);
    for(wchar_t ch : wide) {
      if(ch == L'\n') {
        memory_tooltip_ += L"\r\n";
      }
      else {
        memory_tooltip_ += ch;
      }
    }
    UpdateStatusTooltip();
  }

  void UpdateStatusTooltip() {
    if(!status_tooltip_ || !status_hwnd_) {
      return;
    }
    TOOLINFOW ti = {};
    ti.cbSize = sizeof(ti);
    ti.hwnd = hwnd_;
    ti.uId = reinterpret_cast<UINT_PTR>(status_hwnd_);
    ti.lpszText = const_cast<LPWSTR>(memory_tooltip_.c_str());
    SendMessageW(status_tooltip_, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&ti));
  }

  void ShowAndActivate() {
    if(shut_down_ || !hwnd_) {
      return;
    }
    if(IsIconic(hwnd_)) {
      ShowWindow(hwnd_, SW_RESTORE);
    }
    else {
      ShowWindow(hwnd_, SW_SHOW);
    }
    SetForegroundWindow(hwnd_);
    SetFocus(search_hwnd_);
    SendMessageW(search_hwnd_, EM_SETSEL, 0, -1);
  }

  void ToggleVisible() {
    if(shut_down_ || !hwnd_) {
      return;
    }
    if(IsWindowVisible(hwnd_) && !IsIconic(hwnd_) && GetForegroundWindow() == hwnd_) {
      ShowWindow(hwnd_, SW_HIDE);
    }
    else {
      ShowAndActivate();
    }
  }

  void ApplyTrayAndHotkeySettings() {
    if(settings_.show_tray_icon) {
      EnsureTrayIcon();
    }
    else {
      RemoveTrayIcon();
    }

    if(hotkey_registered_ && hwnd_) {
      UnregisterHotKey(hwnd_, kToggleHotkeyId);
      hotkey_registered_ = false;
    }
    if(settings_.toggle_hotkey.valid() && hwnd_) {
      if(auto const vk = VkFromCanonicalKey(settings_.toggle_hotkey.key)) {
        UINT mods = MOD_NOREPEAT;
        if(settings_.toggle_hotkey.ctrl) mods |= MOD_CONTROL;
        if(settings_.toggle_hotkey.alt) mods |= MOD_ALT;
        if(settings_.toggle_hotkey.shift) mods |= MOD_SHIFT;
        if(settings_.toggle_hotkey.super) mods |= MOD_WIN;
        if(RegisterHotKey(hwnd_, kToggleHotkeyId, mods, *vk)) {
          hotkey_registered_ = true;
        }
        else {
          LOG(WARNING) << "RegisterHotKey(" << settings_.toggle_hotkey.ToString()
                       << ") failed: " << GetLastError();
        }
      }
    }
  }

  void EnsureTrayIcon() {
    if(tray_icon_added_ || !hwnd_) {
      return;
    }
    if(!tray_icon_) {
      HINSTANCE inst = GetModuleHandleW(nullptr);
      tray_icon_ = static_cast<HICON>(LoadImageW(
          inst,
          L"aaaaaaaa",
          IMAGE_ICON,
          GetSystemMetrics(SM_CXSMICON),
          GetSystemMetrics(SM_CYSMICON),
          LR_DEFAULTCOLOR));
      if(!tray_icon_) {
        tray_icon_ = LoadIconW(nullptr, IDI_APPLICATION);
        tray_icon_owned_ = false;
      }
      else {
        tray_icon_owned_ = true;
      }
    }
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.uCallbackMessage = kWmTrayIcon;
    nid.hIcon = tray_icon_;
    wcscpy_s(nid.szTip, L"Fission");
    if(Shell_NotifyIconW(NIM_ADD, &nid)) {
      nid.uVersion = NOTIFYICON_VERSION_4;
      Shell_NotifyIconW(NIM_SETVERSION, &nid);
      tray_icon_added_ = true;
    }
  }

  void RemoveTrayIcon() {
    if(tray_icon_added_ && hwnd_) {
      NOTIFYICONDATAW nid = {};
      nid.cbSize = sizeof(nid);
      nid.hWnd = hwnd_;
      nid.uID = kTrayIconId;
      Shell_NotifyIconW(NIM_DELETE, &nid);
      tray_icon_added_ = false;
    }
    if(tray_icon_ && tray_icon_owned_) {
      DestroyIcon(tray_icon_);
      tray_icon_ = nullptr;
      tray_icon_owned_ = false;
    }
  }

  void OnTrayIconEvent(LPARAM lparam) {
    UINT const evt = LOWORD(lparam);
    if(evt == WM_LBUTTONUP || evt == NIN_SELECT) {
      ToggleVisible();
    }
    else if(evt == WM_RBUTTONUP || evt == WM_CONTEXTMENU) {
      ShowTrayMenu();
    }
  }

  void ShowTrayMenu() {
    HMENU menu = CreatePopupMenu();
    if(!menu) {
      return;
    }
    bool const visible = IsWindowVisible(hwnd_) && !IsIconic(hwnd_);
    AppendMenuW(
        menu,
        MF_STRING,
        kIdmTrayToggle,
        visible ? L"Hide Fission" : L"Show Fission");
    SetMenuDefaultItem(menu, kIdmTrayToggle, FALSE);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kIdmOptions, L"Options...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kIdmExit, L"Exit");

    POINT pt = {};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd_);
    UINT const cmd = TrackPopupMenu(
        menu,
        TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
        pt.x,
        pt.y,
        0,
        hwnd_,
        nullptr);
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    DestroyMenu(menu);

    if(cmd == kIdmOptions) {
      ShowAndActivate();
      OnClickOptions();
    }
    else if(cmd != 0) {
      OnMenuCommand(cmd);
    }
  }

  void Shutdown() {
    if(shut_down_) {
      return;
    }
    shut_down_ = true;
    alive_->store(false, std::memory_order_release);

    if(hotkey_registered_ && hwnd_) {
      UnregisterHotKey(hwnd_, kToggleHotkeyId);
      hotkey_registered_ = false;
    }
    RemoveTrayIcon();

    if(hwnd_) {
      KillTimer(hwnd_, kTimerMemory);
      KillTimer(hwnd_, kTimerPoll);
      WINDOWPLACEMENT wp = {};
      wp.length = sizeof(wp);
      if(GetWindowPlacement(hwnd_, &wp)) {
        fission::ui::AppSettings::WindowBounds b;
        b.left = wp.rcNormalPosition.left;
        b.top = wp.rcNormalPosition.top;
        b.width = wp.rcNormalPosition.right - wp.rcNormalPosition.left;
        b.height = wp.rcNormalPosition.bottom - wp.rcNormalPosition.top;
        b.has_position = true;
        b.maximized = (wp.showCmd == SW_SHOWMAXIMIZED);
        settings_.window_bounds = b;
      }
    }
    if(record_list_) {
      settings_.columns = record_list_->GetColumnLayout();
    }
    settings_.Save();

    log_sink_.reset();
    if(record_list_) {
      record_list_->Shutdown();
    }
    if(session_) {
      session_->Shutdown();
      session_->SaveChanges();
      session_.reset();
    }
    db_operator_.reset();
  }

  MainWindow* owner_ = nullptr;
  std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(
      true);

  HWND hwnd_ = nullptr;
  HWND search_hwnd_ = nullptr;
  HWND log_hwnd_ = nullptr;
  HWND status_hwnd_ = nullptr;
  HWND status_tooltip_ = nullptr;
  HACCEL accel_ = nullptr;
  HFONT ui_font_ = nullptr;
  HFONT mono_font_ = nullptr;
  UINT dpi_ = USER_DEFAULT_SCREEN_DPI;
  bool log_visible_ = true;
  std::wstring memory_tooltip_;

  std::unique_ptr<RecordListView> record_list_;
  std::function<void()> poll_timer_callback_;

  DatabaseOperator::FilterOptions filter_options_;
  fission::ui::AppSettings settings_;
  std::unique_ptr<fission::ui::LogWindowSink> log_sink_;
  std::unique_ptr<DatabaseOperator> db_operator_;
  std::unique_ptr<FissionSession> session_;
  bool shut_down_ = false;
  bool quitting_ = false;
  UINT wm_activate_ = 0;
  UINT wm_taskbar_created_ = 0;
  HICON tray_icon_ = nullptr;
  bool tray_icon_owned_ = false;
  bool tray_icon_added_ = false;
  bool hotkey_registered_ = false;
};

// ----------------------------------------------------------------------------
// FissionSessionProvider integration
// ----------------------------------------------------------------------------

// NOLINTNEXTLINE(performance-unnecessary-value-param)
void FissionSessionProvider::Post(std::function<void()> f) {
  static_cast<MainWindow*>(this)->impl_->Post(std::move(f));
}

void FissionSessionProvider::SetStatus(std::string_view status) {
  static_cast<MainWindow*>(this)->impl_->UpdateStatusOperation(status);
}

void FissionSessionProvider::ShowError(std::string_view message) {
  static_cast<MainWindow*>(this)->impl_->ShowErrorAlert(message);
}

void FissionSessionProvider::FatalError(std::string_view message) {
  ShowError(message);
  std::exit(1);
}

void FissionSessionProvider::ViewUpdated() {
  static_cast<MainWindow*>(this)->impl_->HandleViewUpdated();
}

void FissionSessionProvider::ViewChanged(fsdb::ViewChanges const& changes) {
  static_cast<MainWindow*>(this)->impl_->HandleViewChanged(changes);
}

void FissionSessionProvider::ScheduleTimer(
    std::chrono::milliseconds delay,
    std::function<void()> callback) {
  static_cast<MainWindow*>(this)->impl_->ScheduleTimer(delay, std::move(callback));
}

void FissionSessionProvider::CancelTimer() {
  static_cast<MainWindow*>(this)->impl_->CancelTimer();
}

// ----------------------------------------------------------------------------
// MainWindow public C++ API
// ----------------------------------------------------------------------------

MainWindow::MainWindow()
    : impl_(std::make_unique<Impl>(this)) {
}

MainWindow::~MainWindow() = default;

void MainWindow::Show(int show_cmd) {
  impl_->Show(show_cmd);
}

void* MainWindow::NativeHandle() const {
  return impl_->NativeHandle();
}

void* MainWindow::AcceleratorTable() const {
  return impl_->AcceleratorTable();
}
