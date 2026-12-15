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
#include "fission/ui/Formatting.hpp"

#include <windows.h>

#include <cstdio>
#include <cwchar>
#include <string>
#include <string_view>

namespace fission::ui {

namespace {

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

NUMBERFMTW MakeNumberFormat(UINT num_digits) {
  static wchar_t decimal_sep[16] = L".";
  static wchar_t thousand_sep[16] = L",";
  static UINT grouping = 3;
  static bool initialized = [] {
    GetLocaleInfoEx(
        LOCALE_NAME_USER_DEFAULT,
        LOCALE_SDECIMAL,
        decimal_sep,
        static_cast<int>(std::size(decimal_sep)));
    GetLocaleInfoEx(
        LOCALE_NAME_USER_DEFAULT,
        LOCALE_STHOUSAND,
        thousand_sep,
        static_cast<int>(std::size(thousand_sep)));
    wchar_t grp[16] = {};
    if(GetLocaleInfoEx(
           LOCALE_NAME_USER_DEFAULT,
           LOCALE_SGROUPING,
           grp,
           static_cast<int>(std::size(grp))) > 0) {
      int parsed = 0;
      if(std::swscanf(grp, L"%d", &parsed) == 1 && parsed > 0) {
        grouping = static_cast<UINT>(parsed);
      }
    }
    return true;
  }();
  (void)initialized;

  NUMBERFMTW fmt = {};
  fmt.NumDigits = num_digits;
  fmt.LeadingZero = 1;
  fmt.Grouping = grouping;
  fmt.lpDecimalSep = decimal_sep;
  fmt.lpThousandSep = thousand_sep;
  fmt.NegativeOrder = 1;
  return fmt;
}

std::string FormatNumberString(std::wstring const& raw, UINT decimals) {
  NUMBERFMTW fmt = MakeNumberFormat(decimals);
  wchar_t buf[128] = {};
  if(GetNumberFormatEx(
         LOCALE_NAME_USER_DEFAULT,
         0,
         raw.c_str(),
         &fmt,
         buf,
         static_cast<int>(std::size(buf))) > 0) {
    return WideToUtf8(buf);
  }
  return WideToUtf8(raw);
}

} // namespace

std::string FormatCount(std::uint64_t n) {
  return FormatNumberString(std::to_wstring(n), 0);
}

std::string FormatFractionPlatform(double value, int precision) {
  wchar_t raw[64] = {};
  std::swprintf(raw, std::size(raw), L"%.*f", precision, value);
  return FormatNumberString(raw, static_cast<UINT>(precision));
}

std::string FormatTime(std::time_t t) {
  std::tm local_tm = {};
  if(localtime_s(&local_tm, &t) != 0) {
    return {};
  }
  SYSTEMTIME st = {};
  st.wYear = static_cast<WORD>(local_tm.tm_year + 1900);
  st.wMonth = static_cast<WORD>(local_tm.tm_mon + 1);
  st.wDay = static_cast<WORD>(local_tm.tm_mday);
  st.wHour = static_cast<WORD>(local_tm.tm_hour);
  st.wMinute = static_cast<WORD>(local_tm.tm_min);
  st.wSecond = static_cast<WORD>(local_tm.tm_sec);

  wchar_t date_buf[64] = {};
  wchar_t time_buf[64] = {};
  GetDateFormatEx(
      LOCALE_NAME_USER_DEFAULT,
      DATE_SHORTDATE,
      &st,
      nullptr,
      date_buf,
      static_cast<int>(std::size(date_buf)),
      nullptr);
  GetTimeFormatEx(
      LOCALE_NAME_USER_DEFAULT,
      0,
      &st,
      nullptr,
      time_buf,
      static_cast<int>(std::size(time_buf)));

  std::wstring result(date_buf);
  if(!result.empty() && time_buf[0] != L'\0') {
    result += L' ';
  }
  result += time_buf;
  return WideToUtf8(result);
}

} // namespace fission::ui
