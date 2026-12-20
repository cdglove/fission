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
#include "GlobalHotkey.hpp"

#include <dlfcn.h>
#include <gio/gio.h>
#include <glib-unix.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>

#include "absl/log/log.h"

namespace {

// Minimal X11 ABI definitions so we don't require libx11-dev at build time.
struct XDisplay;
using XWindow = unsigned long;
using XKeySym = unsigned long;
using XKeyCode = unsigned char;
using XBool = int;

constexpr int kXKeyPress = 2;
constexpr unsigned int kXShiftMask = 1u << 0;
constexpr unsigned int kXLockMask = 1u << 1;
constexpr unsigned int kXControlMask = 1u << 2;
constexpr unsigned int kXMod1Mask = 1u << 3;
constexpr unsigned int kXMod2Mask = 1u << 4;
constexpr unsigned int kXMod4Mask = 1u << 6;
constexpr int kXGrabModeAsync = 1;

union XEventBuf {
  int type;
  long pad[24];
};

struct X11Api {
  void* lib = nullptr;
  XDisplay* (*open_display)(char const*) = nullptr;
  int (*close_display)(XDisplay*) = nullptr;
  XWindow (*default_root_window)(XDisplay*) = nullptr;
  int (*connection_number)(XDisplay*) = nullptr;
  XKeySym (*string_to_keysym)(char const*) = nullptr;
  XKeyCode (*keysym_to_keycode)(XDisplay*, XKeySym) = nullptr;
  int (*grab_key)(XDisplay*, int, unsigned int, XWindow, XBool, int, int) = nullptr;
  int (*ungrab_key)(XDisplay*, int, unsigned int, XWindow) = nullptr;
  int (*pending)(XDisplay*) = nullptr;
  int (*next_event)(XDisplay*, XEventBuf*) = nullptr;
  int (*flush)(XDisplay*) = nullptr;

  bool Load() {
    if(lib) {
      return true;
    }
    lib = dlopen("libX11.so.6", RTLD_LAZY | RTLD_LOCAL);
    if(!lib) {
      return false;
    }
    auto sym = [&](char const* name, auto& fn) -> bool {
      fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(
          dlsym(lib, name));
      return fn != nullptr;
    };
    if(!sym("XOpenDisplay", open_display) ||
       !sym("XCloseDisplay", close_display) ||
       !sym("XDefaultRootWindow", default_root_window) ||
       !sym("XConnectionNumber", connection_number) ||
       !sym("XStringToKeysym", string_to_keysym) ||
       !sym("XKeysymToKeycode", keysym_to_keycode) ||
       !sym("XGrabKey", grab_key) ||
       !sym("XUngrabKey", ungrab_key) ||
       !sym("XPending", pending) ||
       !sym("XNextEvent", next_event) ||
       !sym("XFlush", flush)) {
      dlclose(lib);
      lib = nullptr;
      return false;
    }
    return true;
  }

  ~X11Api() {
    if(lib) {
      dlclose(lib);
    }
  }
};

std::string X11KeysymName(std::string_view key) {
  if(key.size() == 1) {
    char const c = key[0];
    if((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
      return std::string(1, c);
    }
    switch(c) {
      case '-': return "minus";
      case '=': return "equal";
      case '[': return "bracketleft";
      case ']': return "bracketright";
      case '\\': return "backslash";
      case ';': return "semicolon";
      case '\'': return "apostrophe";
      case ',': return "comma";
      case '.': return "period";
      case '/': return "slash";
      case '`': return "grave";
      default: return {};
    }
  }
  if(key == "Space") return "space";
  if(key == "Tab") return "Tab";
  if(key == "Enter") return "Return";
  if(key == "Backspace") return "BackSpace";
  if(key == "Delete") return "Delete";
  if(key == "Insert") return "Insert";
  if(key == "Home") return "Home";
  if(key == "End") return "End";
  if(key == "PageUp") return "Page_Up";
  if(key == "PageDown") return "Page_Down";
  if(key == "Up") return "Up";
  if(key == "Down") return "Down";
  if(key == "Left") return "Left";
  if(key == "Right") return "Right";
  if(key.size() >= 2 && key[0] == 'F') {
    return std::string(key);
  }
  return {};
}

std::string PortalTriggerString(fission::ui::Hotkey const& hk) {
  std::string out;
  if(hk.ctrl) out += "CTRL+";
  if(hk.alt) out += "ALT+";
  if(hk.shift) out += "SHIFT+";
  if(hk.super) out += "LOGO+";
  out += X11KeysymName(hk.key);
  return out;
}

constexpr char const* kPortalBus = "org.freedesktop.portal.Desktop";
constexpr char const* kPortalPath = "/org/freedesktop/portal/desktop";
constexpr char const* kPortalIface = "org.freedesktop.portal.GlobalShortcuts";
constexpr char const* kPortalShortcutId = "toggle-fission";

} // namespace

class GlobalHotkey::Impl {
 public:
  Impl() = default;

  ~Impl() {
    Unregister();
  }

  bool Register(
      fission::ui::Hotkey const& hotkey,
      std::function<void()> callback) {
    Unregister();
    if(!hotkey.valid()) {
      return true;
    }

    callback_ = std::move(callback);

    char const* wayland = std::getenv("WAYLAND_DISPLAY");
    if(wayland && wayland[0] != '\0') {
      if(RegisterPortal(hotkey)) {
        return true;
      }
    }
    if(RegisterX11(hotkey)) {
      return true;
    }
    callback_ = nullptr;
    return false;
  }

  void Unregister() {
    UnregisterX11();
    UnregisterPortal();
    callback_ = nullptr;
  }

 private:
  bool RegisterX11(fission::ui::Hotkey const& hotkey) {
    if(!x11_.Load()) {
      return false;
    }
    x_display_ = x11_.open_display(nullptr);
    if(!x_display_) {
      return false;
    }
    std::string const sym_name = X11KeysymName(hotkey.key);
    if(sym_name.empty()) {
      x11_.close_display(x_display_);
      x_display_ = nullptr;
      return false;
    }
    XKeySym const keysym = x11_.string_to_keysym(sym_name.c_str());
    if(keysym == 0) {
      x11_.close_display(x_display_);
      x_display_ = nullptr;
      return false;
    }
    x_keycode_ = x11_.keysym_to_keycode(x_display_, keysym);
    if(x_keycode_ == 0) {
      x11_.close_display(x_display_);
      x_display_ = nullptr;
      return false;
    }

    x_mods_ = 0;
    if(hotkey.ctrl) x_mods_ |= kXControlMask;
    if(hotkey.alt) x_mods_ |= kXMod1Mask;
    if(hotkey.shift) x_mods_ |= kXShiftMask;
    if(hotkey.super) x_mods_ |= kXMod4Mask;

    XWindow const root = x11_.default_root_window(x_display_);
    for(unsigned int extra : {0u, kXLockMask, kXMod2Mask, kXLockMask | kXMod2Mask}) {
      x11_.grab_key(
          x_display_,
          x_keycode_,
          x_mods_ | extra,
          root,
          1,
          kXGrabModeAsync,
          kXGrabModeAsync);
    }
    x11_.flush(x_display_);

    int const fd = x11_.connection_number(x_display_);
    x_fd_source_ = g_unix_fd_add(
        fd,
        G_IO_IN,
        [](gint /*fd*/, GIOCondition /*cond*/, gpointer data) -> gboolean {
          static_cast<Impl*>(data)->OnX11Readable();
          return G_SOURCE_CONTINUE;
        },
        this);
    return true;
  }

  void OnX11Readable() {
    if(!x_display_) {
      return;
    }
    while(x11_.pending(x_display_) > 0) {
      XEventBuf ev{};
      x11_.next_event(x_display_, &ev);
      if(ev.type == kXKeyPress && callback_) {
        callback_();
      }
    }
  }

  void UnregisterX11() {
    if(x_fd_source_ != 0) {
      g_source_remove(x_fd_source_);
      x_fd_source_ = 0;
    }
    if(x_display_) {
      if(x_keycode_ != 0) {
        XWindow const root = x11_.default_root_window(x_display_);
        for(unsigned int extra : {0u, kXLockMask, kXMod2Mask, kXLockMask | kXMod2Mask}) {
          x11_.ungrab_key(x_display_, x_keycode_, x_mods_ | extra, root);
        }
        x11_.flush(x_display_);
        x_keycode_ = 0;
      }
      x11_.close_display(x_display_);
      x_display_ = nullptr;
    }
  }

  bool RegisterPortal(fission::ui::Hotkey const& hotkey) {
    GError* err = nullptr;
    portal_bus_ = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &err);
    if(!portal_bus_) {
      if(err) {
        g_error_free(err);
      }
      return false;
    }

    std::string const trigger = PortalTriggerString(hotkey);
    if(trigger.empty()) {
      UnregisterPortal();
      return false;
    }

    ++portal_token_seq_;
    std::string const req_token =
        "fission_gs_req_" + std::to_string(portal_token_seq_);
    std::string const sess_token =
        "fission_gs_sess_" + std::to_string(portal_token_seq_);

    char const* unique_name = g_dbus_connection_get_unique_name(portal_bus_);
    if(!unique_name || unique_name[0] != ':') {
      UnregisterPortal();
      return false;
    }
    std::string sender(unique_name + 1);
    for(char& c : sender) {
      if(c == '.') c = '_';
    }
    std::string const expected_req =
        "/org/freedesktop/portal/desktop/request/" + sender + "/" + req_token;

    portal_pending_trigger_ = trigger;
    portal_resp_sub_ = g_dbus_connection_signal_subscribe(
        portal_bus_,
        kPortalBus,
        "org.freedesktop.portal.Request",
        "Response",
        expected_req.c_str(),
        nullptr,
        G_DBUS_SIGNAL_FLAGS_NO_MATCH_RULE,
        [](GDBusConnection* /*conn*/,
           gchar const* /*sender*/,
           gchar const* /*path*/,
           gchar const* /*iface*/,
           gchar const* /*signal*/,
           GVariant* params,
           gpointer data) {
          static_cast<Impl*>(data)->OnCreateSessionResponse(params);
        },
        this,
        nullptr);

    GVariantBuilder opts;
    g_variant_builder_init(&opts, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(
        &opts,
        "{sv}",
        "handle_token",
        g_variant_new_string(req_token.c_str()));
    g_variant_builder_add(
        &opts,
        "{sv}",
        "session_handle_token",
        g_variant_new_string(sess_token.c_str()));

    GVariant* reply = g_dbus_connection_call_sync(
        portal_bus_,
        kPortalBus,
        kPortalPath,
        kPortalIface,
        "CreateSession",
        g_variant_new("(@a{sv})", g_variant_builder_end(&opts)),
        G_VARIANT_TYPE("(o)"),
        G_DBUS_CALL_FLAGS_NONE,
        2000,
        nullptr,
        &err);
    if(!reply) {
      if(err) {
        LOG(INFO) << "GlobalShortcuts portal unavailable: " << err->message;
        g_error_free(err);
      }
      UnregisterPortal();
      return false;
    }
    g_variant_unref(reply);
    return true;
  }

  void OnCreateSessionResponse(GVariant* params) {
    if(portal_resp_sub_ != 0 && portal_bus_) {
      g_dbus_connection_signal_unsubscribe(portal_bus_, portal_resp_sub_);
      portal_resp_sub_ = 0;
    }
    guint32 response = 1;
    GVariant* results = nullptr;
    g_variant_get(params, "(u@a{sv})", &response, &results);
    if(response != 0 || !results) {
      if(results) g_variant_unref(results);
      return;
    }
    gchar const* session_handle = nullptr;
    if(g_variant_lookup(results, "session_handle", "&s", &session_handle) &&
       session_handle) {
      portal_session_path_ = session_handle;
    }
    g_variant_unref(results);
    if(portal_session_path_.empty() || !portal_bus_) {
      return;
    }

    portal_activated_sub_ = g_dbus_connection_signal_subscribe(
        portal_bus_,
        kPortalBus,
        kPortalIface,
        "Activated",
        kPortalPath,
        nullptr,
        G_DBUS_SIGNAL_FLAGS_NONE,
        [](GDBusConnection* /*conn*/,
           gchar const* /*sender*/,
           gchar const* /*path*/,
           gchar const* /*iface*/,
           gchar const* /*signal*/,
           GVariant* act_params,
           gpointer data) {
          auto* self = static_cast<Impl*>(data);
          gchar const* sess = nullptr;
          gchar const* shortcut_id = nullptr;
          g_variant_get(
              act_params,
              "(&o&st@a{sv})",
              &sess,
              &shortcut_id,
              nullptr,
              nullptr);
          if(sess && shortcut_id &&
             self->portal_session_path_ == sess &&
             std::string_view(shortcut_id) == kPortalShortcutId &&
             self->callback_) {
            self->callback_();
          }
        },
        this,
        nullptr);

    GVariantBuilder shortcut_props;
    g_variant_builder_init(&shortcut_props, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(
        &shortcut_props,
        "{sv}",
        "description",
        g_variant_new_string("Toggle Fission window"));
    g_variant_builder_add(
        &shortcut_props,
        "{sv}",
        "preferred_trigger",
        g_variant_new_string(portal_pending_trigger_.c_str()));

    GVariantBuilder shortcuts;
    g_variant_builder_init(&shortcuts, G_VARIANT_TYPE("a(sa{sv})"));
    g_variant_builder_add(
        &shortcuts,
        "(s@a{sv})",
        kPortalShortcutId,
        g_variant_builder_end(&shortcut_props));

    GVariantBuilder bind_opts;
    g_variant_builder_init(&bind_opts, G_VARIANT_TYPE("a{sv}"));

    g_dbus_connection_call(
        portal_bus_,
        kPortalBus,
        kPortalPath,
        kPortalIface,
        "BindShortcuts",
        g_variant_new(
            "(o@a(sa{sv})s@a{sv})",
            portal_session_path_.c_str(),
            g_variant_builder_end(&shortcuts),
            "",
            g_variant_builder_end(&bind_opts)),
        nullptr,
        G_DBUS_CALL_FLAGS_NONE,
        -1,
        nullptr,
        nullptr,
        nullptr);
  }

  void UnregisterPortal() {
    if(portal_bus_) {
      if(portal_resp_sub_ != 0) {
        g_dbus_connection_signal_unsubscribe(portal_bus_, portal_resp_sub_);
        portal_resp_sub_ = 0;
      }
      if(portal_activated_sub_ != 0) {
        g_dbus_connection_signal_unsubscribe(portal_bus_, portal_activated_sub_);
        portal_activated_sub_ = 0;
      }
      if(!portal_session_path_.empty()) {
        g_dbus_connection_call(
            portal_bus_,
            kPortalBus,
            portal_session_path_.c_str(),
            "org.freedesktop.portal.Session",
            "Close",
            nullptr,
            nullptr,
            G_DBUS_CALL_FLAGS_NONE,
            -1,
            nullptr,
            nullptr,
            nullptr);
        portal_session_path_.clear();
      }
      g_object_unref(portal_bus_);
      portal_bus_ = nullptr;
    }
  }

  std::function<void()> callback_;

  // X11 backend state
  X11Api x11_;
  XDisplay* x_display_ = nullptr;
  XKeyCode x_keycode_ = 0;
  unsigned int x_mods_ = 0;
  guint x_fd_source_ = 0;

  // Wayland GlobalShortcuts portal backend state
  GDBusConnection* portal_bus_ = nullptr;
  guint portal_resp_sub_ = 0;
  guint portal_activated_sub_ = 0;
  std::string portal_session_path_;
  std::string portal_pending_trigger_;
  std::uint32_t portal_token_seq_ = 0;
};

GlobalHotkey::GlobalHotkey()
    : impl_(std::make_unique<Impl>()) {
}

GlobalHotkey::~GlobalHotkey() = default;

bool GlobalHotkey::Register(
    fission::ui::Hotkey const& hotkey,
    std::function<void()> callback) {
  return impl_->Register(hotkey, std::move(callback));
}

void GlobalHotkey::Unregister() {
  impl_->Unregister();
}
