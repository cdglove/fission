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
#ifndef FISSION_UI_HOTKEY_HPP
#define FISSION_UI_HOTKEY_HPP
#pragma once

#include <string>
#include <string_view>

namespace fission::ui {

// Platform-independent representation of a global keyboard shortcut.
// Canonical key names:
//   "A".."Z", "0".."9", "F1".."F12", "Space", "Tab", "Enter", "Backspace",
//   "Delete", "Insert", "Home", "End", "PageUp", "PageDown", "Up", "Down",
//   "Left", "Right", "-", "=", "[", "]", "\\", ";", "'", ",", ".", "/", "`".
struct Hotkey {
  bool ctrl = false;
  bool alt = false;    // Option on macOS.
  bool shift = false;
  bool super = false;  // Command on macOS, Win on Windows, Super on Linux.
  std::string key;     // Canonical key name; empty means disabled.

  bool empty() const { return key.empty(); }
  bool has_modifier() const { return ctrl || alt || shift || super; }
  bool valid() const { return !key.empty() && has_modifier(); }

  bool operator==(Hotkey const&) const = default;

  // Canonical serialization, e.g. "Ctrl+Alt+Space". Empty if not valid().
  std::string ToString() const;

  // Human-readable display label (e.g. "⌃⌥Space" with macos_symbols=true,
  // "Ctrl+Alt+Space" otherwise). Returns "None" when empty.
  std::string FormatForDisplay(bool macos_symbols = false) const;

  // Parses a canonical string produced by ToString(). Returns an empty Hotkey
  // if the input is empty or invalid.
  static Hotkey Parse(std::string_view text);

  // Normalizes a key token to its canonical name, or returns "" if unsupported.
  static std::string CanonicalKeyName(std::string_view token);

  // Outcome of feeding a key press into a shortcut recorder.
  enum class CaptureResult {
    Ignored,    // Stay in recording mode (e.g. bare modifier or unsupported key).
    Cancelled,  // Escape pressed: leave hotkey unchanged and stop recording.
    Cleared,    // Unmodified Backspace/Delete: cleared hotkey, stop recording.
    Recorded,   // Valid modifier+key combination recorded, stop recording.
  };

  // Updates *this according to a captured key press. `key_name` should be a
  // canonical key name (or "Escape" to cancel).
  CaptureResult ApplyCapturedKey(
      bool ctrl_down,
      bool alt_down,
      bool shift_down,
      bool super_down,
      std::string_view key_name);
};

} // namespace fission::ui

#endif // FISSION_UI_HOTKEY_HPP
