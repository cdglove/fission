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
#include "fission/ui/Hotkey.hpp"

#include <array>
#include <cctype>
#include <string>
#include <string_view>

namespace fission::ui {

namespace {

std::string ToLowerAscii(std::string_view sv) {
  std::string out;
  out.reserve(sv.size());
  for (unsigned char c : sv) {
    out.push_back(static_cast<char>(std::tolower(c)));
  }
  return out;
}

std::string_view TrimAscii(std::string_view sv) {
  while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) {
    sv.remove_prefix(1);
  }
  while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) {
    sv.remove_suffix(1);
  }
  return sv;
}

struct NamedKey {
  char const* lower;
  char const* canonical;
};

constexpr std::array kNamedKeys = {
    NamedKey{.lower = "space", .canonical = "Space"},
    NamedKey{.lower = "tab", .canonical = "Tab"},
    NamedKey{.lower = "enter", .canonical = "Enter"},
    NamedKey{.lower = "return", .canonical = "Enter"},
    NamedKey{.lower = "backspace", .canonical = "Backspace"},
    NamedKey{.lower = "delete", .canonical = "Delete"},
    NamedKey{.lower = "insert", .canonical = "Insert"},
    NamedKey{.lower = "home", .canonical = "Home"},
    NamedKey{.lower = "end", .canonical = "End"},
    NamedKey{.lower = "pageup", .canonical = "PageUp"},
    NamedKey{.lower = "pagedown", .canonical = "PageDown"},
    NamedKey{.lower = "up", .canonical = "Up"},
    NamedKey{.lower = "down", .canonical = "Down"},
    NamedKey{.lower = "left", .canonical = "Left"},
    NamedKey{.lower = "right", .canonical = "Right"},
    NamedKey{.lower = "f1", .canonical = "F1"},
    NamedKey{.lower = "f2", .canonical = "F2"},
    NamedKey{.lower = "f3", .canonical = "F3"},
    NamedKey{.lower = "f4", .canonical = "F4"},
    NamedKey{.lower = "f5", .canonical = "F5"},
    NamedKey{.lower = "f6", .canonical = "F6"},
    NamedKey{.lower = "f7", .canonical = "F7"},
    NamedKey{.lower = "f8", .canonical = "F8"},
    NamedKey{.lower = "f9", .canonical = "F9"},
    NamedKey{.lower = "f10", .canonical = "F10"},
    NamedKey{.lower = "f11", .canonical = "F11"},
    NamedKey{.lower = "f12", .canonical = "F12"},
};

bool IsPunctuationKey(char c) {
  constexpr std::string_view kAllowed = "-=[]\\;',./`";
  return kAllowed.contains(c);
}

} // namespace

std::string Hotkey::CanonicalKeyName(std::string_view token) {
  token = TrimAscii(token);
  if (token.empty()) {
    return {};
  }
  if (token.size() == 1) {
    auto const c = static_cast<unsigned char>(token[0]);
    if (std::isalpha(c)) {
      return {static_cast<char>(std::toupper(c))};
    }
    if (std::isdigit(c) || IsPunctuationKey(static_cast<char>(c))) {
      return {static_cast<char>(c)};
    }
    return {};
  }
  std::string const lower = ToLowerAscii(token);
  for (auto const& [name, canonical] : kNamedKeys) {
    if (lower == name) {
      return canonical;
    }
  }
  return {};
}

std::string Hotkey::ToString() const {
  if (!valid()) {
    return {};
  }
  std::string out;
  if (ctrl) {
    out += "Ctrl+";
  }
  if (alt) {
    out += "Alt+";
  }
  if (shift) {
    out += "Shift+";
  }
  if (super) {
    out += "Super+";
  }
  out += key;
  return out;
}

std::string Hotkey::FormatForDisplay(bool macos_symbols) const {
  if (!valid()) {
    return "None";
  }
  if (macos_symbols) {
    std::string out;
    if (ctrl) {
      out += "\xE2\x8C\x83";  // ⌃
    }
    if (alt) {
      out += "\xE2\x8C\xA5";  // ⌥
    }
    if (shift) {
      out += "\xE2\x87\xA7";  // ⇧
    }
    if (super) {
      out += "\xE2\x8C\x98";  // ⌘
    }
    out += key;
    return out;
  }
  return ToString();
}

Hotkey Hotkey::Parse(std::string_view text) {
  text = TrimAscii(text);
  if (text.empty()) {
    return {};
  }

  Hotkey result;
  std::size_t pos = 0;
  while (pos <= text.size()) {
    std::size_t const plus = text.find('+', pos);
    std::string_view const part = TrimAscii(
        plus == std::string_view::npos ? text.substr(pos)
                                       : text.substr(pos, plus - pos));
    if (!part.empty()) {
      std::string const lower = ToLowerAscii(part);
      if (lower == "ctrl" || lower == "control") {
        result.ctrl = true;
      } else if (lower == "alt" || lower == "option" || lower == "opt") {
        result.alt = true;
      } else if (lower == "shift") {
        result.shift = true;
      } else if (lower == "super" || lower == "cmd" || lower == "command" ||
                 lower == "win" || lower == "meta") {
        result.super = true;
      } else {
        std::string canonical = CanonicalKeyName(part);
        if (canonical.empty() || !result.key.empty()) {
          return {};
        }
        result.key = std::move(canonical);
      }
    }
    if (plus == std::string_view::npos) {
      break;
    }
    pos = plus + 1;
  }

  return result.valid() ? result : Hotkey{};
}

Hotkey::CaptureResult Hotkey::ApplyCapturedKey(
    bool ctrl_down,
    bool alt_down,
    bool shift_down,
    bool super_down,
    std::string_view key_name) {
  if (key_name == "Escape") {
    return CaptureResult::Cancelled;
  }
  if (!ctrl_down && !alt_down && !shift_down && !super_down) {
    if (key_name == "Backspace" || key_name == "Delete") {
      *this = {};
      return CaptureResult::Cleared;
    }
    return CaptureResult::Ignored;
  }
  std::string canonical = CanonicalKeyName(key_name);
  if (canonical.empty()) {
    return CaptureResult::Ignored;
  }
  ctrl = ctrl_down;
  alt = alt_down;
  shift = shift_down;
  super = super_down;
  key = std::move(canonical);
  return CaptureResult::Recorded;
}

} // namespace fission::ui
