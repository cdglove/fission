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
#ifndef FISSION_WIN32_WIN32UTIL_HPP
#define FISSION_WIN32_WIN32UTIL_HPP
#pragma once

#include <windows.h>

#include <string>
#include <string_view>

namespace fission::win32 {

// Custom window messages posted to the main window.
inline constexpr UINT kWmPostCallback = WM_APP + 1;
inline constexpr UINT kWmLogLine = WM_APP + 2;
inline constexpr UINT kWmTrayIcon = WM_APP + 3;

inline constexpr wchar_t const* kMainWindowClassName = L"FissionMainWindow";
inline constexpr wchar_t const* kSingleInstanceMutexName =
    L"Local\\FissionSingleInstanceMutex";
inline constexpr wchar_t const* kActivateMessageName = L"FissionActivateWindow";

std::wstring Utf8ToWide(std::string_view utf8);
std::string WideToUtf8(std::wstring_view wide);

UINT GetWindowDpi(HWND hwnd);
int ScaleDip(int dip, UINT dpi);
int UnscaleDip(int px, UINT dpi);

HFONT CreateUiFont(UINT dpi, bool bold = false);
HFONT CreateMonoFont(UINT dpi);

int MeasureTextWidth(HWND hwnd, HFONT font, std::wstring_view text);

bool SetClipboardText(HWND owner, std::wstring_view text);

HWND CreateTooltipControl(HWND parent);
void AddControlTooltip(HWND tooltip, HWND target, std::wstring const& text);

} // namespace fission::win32

#endif // FISSION_WIN32_WIN32UTIL_HPP
