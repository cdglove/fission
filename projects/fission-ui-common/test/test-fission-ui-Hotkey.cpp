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
#include <boost/test/unit_test.hpp>

#include "fission/ui/Hotkey.hpp"

using fission::ui::Hotkey;

BOOST_AUTO_TEST_SUITE(hotkey)

BOOST_AUTO_TEST_CASE(empty_hotkey_is_invalid) {
  Hotkey const hk;
  BOOST_TEST(hk.empty());
  BOOST_TEST(!hk.valid());
  BOOST_TEST(hk.ToString().empty());
  BOOST_TEST(hk.FormatForDisplay(false) == "None");
  BOOST_TEST(hk.FormatForDisplay(true) == "None");
}

BOOST_AUTO_TEST_CASE(parse_and_roundtrip) {
  Hotkey const hk = Hotkey::Parse("Ctrl+Alt+Space");
  BOOST_TEST(hk.valid());
  BOOST_TEST(hk.ctrl);
  BOOST_TEST(hk.alt);
  BOOST_TEST(!hk.shift);
  BOOST_TEST(!hk.super);
  BOOST_TEST(hk.key == "Space");
  BOOST_TEST(hk.ToString() == "Ctrl+Alt+Space");
  BOOST_TEST(hk.FormatForDisplay(false) == "Ctrl+Alt+Space");
  BOOST_TEST(hk.FormatForDisplay(true) == "\xE2\x8C\x83\xE2\x8C\xA5Space");
}

BOOST_AUTO_TEST_CASE(parse_aliases_and_case_insensitivity) {
  Hotkey const hk = Hotkey::Parse("cmd + shift + f");
  BOOST_TEST(hk.valid());
  BOOST_TEST(hk.super);
  BOOST_TEST(hk.shift);
  BOOST_TEST(hk.key == "F");
  BOOST_TEST(hk.ToString() == "Shift+Super+F");
}

BOOST_AUTO_TEST_CASE(rejects_unmodified_or_unknown_keys) {
  BOOST_TEST(!Hotkey::Parse("Space").valid());
  BOOST_TEST(!Hotkey::Parse("Ctrl+").valid());
  BOOST_TEST(!Hotkey::Parse("Ctrl+UnknownKey").valid());
  BOOST_TEST(!Hotkey::Parse("Ctrl+A+B").valid());
  BOOST_TEST(!Hotkey::Parse("").valid());
}

BOOST_AUTO_TEST_CASE(apply_captured_key_state_machine) {
  Hotkey hk = Hotkey::Parse("Ctrl+Alt+Space");

  BOOST_TEST(
      (hk.ApplyCapturedKey(false, false, false, false, "Escape") ==
       Hotkey::CaptureResult::Cancelled));
  BOOST_TEST(hk.ToString() == "Ctrl+Alt+Space");

  BOOST_TEST(
      (hk.ApplyCapturedKey(false, false, false, false, "A") ==
       Hotkey::CaptureResult::Ignored));
  BOOST_TEST(hk.ToString() == "Ctrl+Alt+Space");

  BOOST_TEST(
      (hk.ApplyCapturedKey(true, false, false, false, "") ==
       Hotkey::CaptureResult::Ignored));
  BOOST_TEST(hk.ToString() == "Ctrl+Alt+Space");

  BOOST_TEST(
      (hk.ApplyCapturedKey(false, false, true, true, "F") ==
       Hotkey::CaptureResult::Recorded));
  BOOST_TEST(hk.ToString() == "Shift+Super+F");

  BOOST_TEST(
      (hk.ApplyCapturedKey(false, false, false, false, "Backspace") ==
       Hotkey::CaptureResult::Cleared));
  BOOST_TEST(hk.empty());
}

BOOST_AUTO_TEST_SUITE_END()
