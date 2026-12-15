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
#include "Win32Util.hpp"

#include <commctrl.h>

#include <cstring>

namespace fission::win32 {

std::wstring Utf8ToWide(std::string_view utf8) {
  if(utf8.empty()) {
    return {};
  }
  int const needed = MultiByteToWideChar(
      CP_UTF8,
      0,
      utf8.data(),
      static_cast<int>(utf8.size()),
      nullptr,
      0);
  if(needed <= 0) {
    return {};
  }
  std::wstring result(static_cast<std::size_t>(needed), L'\0');
  MultiByteToWideChar(
      CP_UTF8,
      0,
      utf8.data(),
      static_cast<int>(utf8.size()),
      result.data(),
      needed);
  return result;
}

std::string WideToUtf8(std::wstring_view wide) {
  if(wide.empty()) {
    return {};
  }
  int const needed = WideCharToMultiByte(
      CP_UTF8,
      0,
      wide.data(),
      static_cast<int>(wide.size()),
      nullptr,
      0,
      nullptr,
      nullptr);
  if(needed <= 0) {
    return {};
  }
  std::string result(static_cast<std::size_t>(needed), '\0');
  WideCharToMultiByte(
      CP_UTF8,
      0,
      wide.data(),
      static_cast<int>(wide.size()),
      result.data(),
      needed,
      nullptr,
      nullptr);
  return result;
}

UINT GetWindowDpi(HWND hwnd) {
  if(hwnd) {
    if(UINT const dpi = GetDpiForWindow(hwnd); dpi > 0) {
      return dpi;
    }
  }
  return USER_DEFAULT_SCREEN_DPI;
}

int ScaleDip(int dip, UINT dpi) {
  return MulDiv(dip, static_cast<int>(dpi), USER_DEFAULT_SCREEN_DPI);
}

int UnscaleDip(int px, UINT dpi) {
  return MulDiv(px, USER_DEFAULT_SCREEN_DPI, static_cast<int>(dpi));
}

HFONT CreateUiFont(UINT dpi, bool bold) {
  NONCLIENTMETRICSW ncm = {};
  ncm.cbSize = sizeof(ncm);
  if(SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi)) {
    LOGFONTW lf = ncm.lfMessageFont;
    if(bold) {
      lf.lfWeight = FW_SEMIBOLD;
    }
    return CreateFontIndirectW(&lf);
  }
  return static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
}

HFONT CreateMonoFont(UINT dpi) {
  LOGFONTW lf = {};
  lf.lfHeight = -MulDiv(9, static_cast<int>(dpi), 72);
  lf.lfWeight = FW_NORMAL;
  lf.lfPitchAndFamily = FIXED_PITCH | FF_MODERN;
  wcscpy_s(lf.lfFaceName, L"Consolas");
  return CreateFontIndirectW(&lf);
}

int MeasureTextWidth(HWND hwnd, HFONT font, std::wstring_view text) {
  HDC hdc = GetDC(hwnd);
  if(!hdc) {
    return 0;
  }
  HGDIOBJ old_font = font ? SelectObject(hdc, font) : nullptr;
  SIZE sz = {};
  GetTextExtentPoint32W(hdc, text.data(), static_cast<int>(text.size()), &sz);
  if(old_font) {
    SelectObject(hdc, old_font);
  }
  ReleaseDC(hwnd, hdc);
  return sz.cx;
}

bool SetClipboardText(HWND owner, std::wstring_view text) {
  if(!OpenClipboard(owner)) {
    return false;
  }
  EmptyClipboard();
  std::size_t const bytes = (text.size() + 1) * sizeof(wchar_t);
  HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
  if(!mem) {
    CloseClipboard();
    return false;
  }
  void* dst = GlobalLock(mem);
  if(dst) {
    std::memcpy(dst, text.data(), text.size() * sizeof(wchar_t));
    static_cast<wchar_t*>(dst)[text.size()] = L'\0';
    GlobalUnlock(mem);
    if(!SetClipboardData(CF_UNICODETEXT, mem)) {
      GlobalFree(mem);
    }
  }
  else {
    GlobalFree(mem);
  }
  CloseClipboard();
  return true;
}

HWND CreateTooltipControl(HWND parent) {
  HWND tip = CreateWindowExW(
      WS_EX_TOPMOST,
      TOOLTIPS_CLASSW,
      nullptr,
      WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
      CW_USEDEFAULT,
      CW_USEDEFAULT,
      CW_USEDEFAULT,
      CW_USEDEFAULT,
      parent,
      nullptr,
      GetModuleHandleW(nullptr),
      nullptr);
  if(tip) {
    SendMessageW(tip, TTM_SETMAXTIPWIDTH, 0, 400);
  }
  return tip;
}

void AddControlTooltip(HWND tooltip, HWND target, std::wstring const& text) {
  if(!tooltip || !target) {
    return;
  }
  TOOLINFOW ti = {};
  ti.cbSize = sizeof(ti);
  ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
  ti.hwnd = GetParent(target);
  ti.uId = reinterpret_cast<UINT_PTR>(target);
  ti.lpszText = const_cast<LPWSTR>(text.c_str());
  SendMessageW(tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
}

} // namespace fission::win32
