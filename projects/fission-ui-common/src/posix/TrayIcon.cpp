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
#include "fission/ui/TrayIcon.hpp"

#include <gio/gio.h>

#include <cstdint>
#include <string>
#include <utility>

#include "absl/log/log.h"

namespace fission::ui {

namespace {

constexpr char const* kSniPath = "/StatusNotifierItem";
constexpr char const* kMenuPath = "/MenuBar";
constexpr char const* kWatcherBus = "org.kde.StatusNotifierWatcher";
constexpr char const* kWatcherPath = "/StatusNotifierWatcher";
constexpr char const* kWatcherIface = "org.kde.StatusNotifierWatcher";

constexpr char const* kSniIntrospectionXml = R"(
<node>
  <interface name='org.kde.StatusNotifierItem'>
    <property name='Category' type='s' access='read'/>
    <property name='Id' type='s' access='read'/>
    <property name='Title' type='s' access='read'/>
    <property name='Status' type='s' access='read'/>
    <property name='IconName' type='s' access='read'/>
    <property name='ItemIsMenu' type='b' access='read'/>
    <property name='Menu' type='o' access='read'/>
    <method name='Activate'>
      <arg name='x' type='i' direction='in'/>
      <arg name='y' type='i' direction='in'/>
    </method>
    <method name='SecondaryActivate'>
      <arg name='x' type='i' direction='in'/>
      <arg name='y' type='i' direction='in'/>
    </method>
    <method name='ContextMenu'>
      <arg name='x' type='i' direction='in'/>
      <arg name='y' type='i' direction='in'/>
    </method>
    <signal name='NewIcon'/>
    <signal name='NewStatus'>
      <arg name='status' type='s'/>
    </signal>
  </interface>
</node>
)";

constexpr char const* kMenuIntrospectionXml = R"(
<node>
  <interface name='com.canonical.dbusmenu'>
    <property name='Version' type='u' access='read'/>
    <property name='Status' type='s' access='read'/>
    <method name='GetLayout'>
      <arg name='parentId' type='i' direction='in'/>
      <arg name='recursionDepth' type='i' direction='in'/>
      <arg name='propertyNames' type='as' direction='in'/>
      <arg name='revision' type='u' direction='out'/>
      <arg name='layout' type='(ia{sv}av)' direction='out'/>
    </method>
    <method name='GetGroupProperties'>
      <arg name='ids' type='ai' direction='in'/>
      <arg name='propertyNames' type='as' direction='in'/>
      <arg name='properties' type='a(ia{sv})' direction='out'/>
    </method>
    <method name='Event'>
      <arg name='id' type='i' direction='in'/>
      <arg name='eventId' type='s' direction='in'/>
      <arg name='data' type='v' direction='in'/>
      <arg name='timestamp' type='u' direction='in'/>
    </method>
    <method name='AboutToShow'>
      <arg name='id' type='i' direction='in'/>
      <arg name='needUpdate' type='b' direction='out'/>
    </method>
    <signal name='LayoutUpdated'>
      <arg name='revision' type='u'/>
      <arg name='parent' type='i'/>
    </signal>
  </interface>
</node>
)";

enum MenuItemId : gint32 {
  kMenuRoot = 0,
  kMenuToggle = 1,
  kMenuSep1 = 2,
  kMenuPreferences = 3,
  kMenuSep2 = 4,
  kMenuQuit = 5,
};

GVariant* MakeMenuItemProps(gint32 id) {
  GVariantBuilder props;
  g_variant_builder_init(&props, G_VARIANT_TYPE("a{sv}"));
  switch(id) {
    case kMenuRoot:
      g_variant_builder_add(
          &props,
          "{sv}",
          "children-display",
          g_variant_new_string("submenu"));
      break;
    case kMenuToggle:
      g_variant_builder_add(
          &props,
          "{sv}",
          "label",
          g_variant_new_string("Show / Hide Fission"));
      g_variant_builder_add(&props, "{sv}", "enabled", g_variant_new_boolean(TRUE));
      g_variant_builder_add(&props, "{sv}", "visible", g_variant_new_boolean(TRUE));
      break;
    case kMenuSep1:
    case kMenuSep2:
      g_variant_builder_add(
          &props,
          "{sv}",
          "type",
          g_variant_new_string("separator"));
      g_variant_builder_add(&props, "{sv}", "visible", g_variant_new_boolean(TRUE));
      break;
    case kMenuPreferences:
      g_variant_builder_add(
          &props,
          "{sv}",
          "label",
          g_variant_new_string("Preferences\u2026"));
      g_variant_builder_add(&props, "{sv}", "enabled", g_variant_new_boolean(TRUE));
      g_variant_builder_add(&props, "{sv}", "visible", g_variant_new_boolean(TRUE));
      break;
    case kMenuQuit:
      g_variant_builder_add(&props, "{sv}", "label", g_variant_new_string("Quit"));
      g_variant_builder_add(&props, "{sv}", "enabled", g_variant_new_boolean(TRUE));
      g_variant_builder_add(&props, "{sv}", "visible", g_variant_new_boolean(TRUE));
      break;
    default:
      break;
  }
  return g_variant_builder_end(&props);
}

GVariant* MakeMenuItemNode(gint32 id) {
  GVariantBuilder children;
  g_variant_builder_init(&children, G_VARIANT_TYPE("av"));
  if(id == kMenuRoot) {
    for(gint32 child_id :
        {kMenuToggle, kMenuSep1, kMenuPreferences, kMenuSep2, kMenuQuit}) {
      g_variant_builder_add(&children, "v", MakeMenuItemNode(child_id));
    }
  }
  return g_variant_new(
      "(i@a{sv}@av)",
      id,
      MakeMenuItemProps(id),
      g_variant_builder_end(&children));
}

} // namespace

class TrayIcon::Impl {
 public:
  Impl() = default;

  ~Impl() {
    Hide();
  }

  void Show(Callbacks callbacks, std::string_view icon_name) {
    Hide();
    callbacks_ = std::move(callbacks);
    icon_name_ = std::string(icon_name);

    GError* err = nullptr;
    bus_ = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &err);
    if(!bus_) {
      if(err) {
        LOG(WARNING) << "TrayIcon: could not connect to session bus: "
                     << err->message;
        g_error_free(err);
      }
      return;
    }

    sni_node_ = g_dbus_node_info_new_for_xml(kSniIntrospectionXml, &err);
    if(!sni_node_) {
      if(err) {
        LOG(WARNING) << "TrayIcon: SNI XML error: " << err->message;
        g_error_free(err);
      }
      Hide();
      return;
    }

    menu_node_ = g_dbus_node_info_new_for_xml(kMenuIntrospectionXml, &err);
    if(!menu_node_) {
      if(err) {
        LOG(WARNING) << "TrayIcon: Menu XML error: " << err->message;
        g_error_free(err);
      }
      Hide();
      return;
    }

    static GDBusInterfaceVTable const kSniVTable = {
        .method_call = &Impl::OnSniMethodCall,
        .get_property = &Impl::OnSniGetProperty,
        .set_property = nullptr,
        .padding = {nullptr},
    };
    sni_reg_id_ = g_dbus_connection_register_object(
        bus_,
        kSniPath,
        sni_node_->interfaces[0],
        &kSniVTable,
        this,
        nullptr,
        &err);
    if(sni_reg_id_ == 0) {
      if(err) {
        LOG(WARNING) << "TrayIcon: failed to register SNI object: " << err->message;
        g_error_free(err);
      }
      Hide();
      return;
    }

    static GDBusInterfaceVTable const kMenuVTable = {
        .method_call = &Impl::OnMenuMethodCall,
        .get_property = &Impl::OnMenuGetProperty,
        .set_property = nullptr,
        .padding = {nullptr},
    };
    menu_reg_id_ = g_dbus_connection_register_object(
        bus_,
        kMenuPath,
        menu_node_->interfaces[0],
        &kMenuVTable,
        this,
        nullptr,
        &err);
    if(menu_reg_id_ == 0) {
      if(err) {
        LOG(WARNING) << "TrayIcon: failed to register dbusmenu object: "
                     << err->message;
        g_error_free(err);
      }
      Hide();
      return;
    }

    watcher_id_ = g_bus_watch_name_on_connection(
        bus_,
        kWatcherBus,
        G_BUS_NAME_WATCHER_FLAGS_NONE,
        [](GDBusConnection* /*conn*/,
           gchar const* /*name*/,
           gchar const* /*owner*/,
           gpointer data) {
          static_cast<Impl*>(data)->RegisterWithWatcher();
        },
        nullptr,
        this,
        nullptr);
  }

  void Hide() {
    if(watcher_id_ != 0) {
      g_bus_unwatch_name(watcher_id_);
      watcher_id_ = 0;
    }
    if(bus_) {
      if(sni_reg_id_ != 0) {
        g_dbus_connection_unregister_object(bus_, sni_reg_id_);
        sni_reg_id_ = 0;
      }
      if(menu_reg_id_ != 0) {
        g_dbus_connection_unregister_object(bus_, menu_reg_id_);
        menu_reg_id_ = 0;
      }
      g_object_unref(bus_);
      bus_ = nullptr;
    }
    if(sni_node_) {
      g_dbus_node_info_unref(sni_node_);
      sni_node_ = nullptr;
    }
    if(menu_node_) {
      g_dbus_node_info_unref(menu_node_);
      menu_node_ = nullptr;
    }
    callbacks_ = {};
  }

 private:
  void RegisterWithWatcher() {
    if(!bus_) {
      return;
    }
    g_dbus_connection_call(
        bus_,
        kWatcherBus,
        kWatcherPath,
        kWatcherIface,
        "RegisterStatusNotifierItem",
        g_variant_new("(s)", kSniPath),
        nullptr,
        G_DBUS_CALL_FLAGS_NONE,
        -1,
        nullptr,
        nullptr,
        nullptr);
  }

  static void OnSniMethodCall(
      GDBusConnection* /*conn*/,
      gchar const* /*sender*/,
      gchar const* /*path*/,
      gchar const* /*iface*/,
      gchar const* method,
      GVariant* /*params*/,
      GDBusMethodInvocation* invocation,
      gpointer user_data) {
    auto* self = static_cast<Impl*>(user_data);
    if(g_strcmp0(method, "Activate") == 0 ||
       g_strcmp0(method, "SecondaryActivate") == 0) {
      if(self->callbacks_.on_toggle) {
        self->callbacks_.on_toggle();
      }
      g_dbus_method_invocation_return_value(invocation, nullptr);
      return;
    }
    if(g_strcmp0(method, "ContextMenu") == 0) {
      g_dbus_method_invocation_return_value(invocation, nullptr);
      return;
    }
    g_dbus_method_invocation_return_error(
        invocation,
        G_DBUS_ERROR,
        G_DBUS_ERROR_UNKNOWN_METHOD,
        "Unknown method %s",
        method);
  }

  static GVariant* OnSniGetProperty(
      GDBusConnection* /*conn*/,
      gchar const* /*sender*/,
      gchar const* /*path*/,
      gchar const* /*iface*/,
      gchar const* prop,
      GError** /*error*/,
      gpointer user_data) {
    auto* self = static_cast<Impl*>(user_data);
    if(g_strcmp0(prop, "Category") == 0) {
      return g_variant_new_string("ApplicationStatus");
    }
    if(g_strcmp0(prop, "Id") == 0) {
      return g_variant_new_string("com.cdglove.fission");
    }
    if(g_strcmp0(prop, "Title") == 0) {
      return g_variant_new_string("Fission");
    }
    if(g_strcmp0(prop, "Status") == 0) {
      return g_variant_new_string("Active");
    }
    if(g_strcmp0(prop, "IconName") == 0) {
      return g_variant_new_string(self->icon_name_.c_str());
    }
    if(g_strcmp0(prop, "ItemIsMenu") == 0) {
      return g_variant_new_boolean(FALSE);
    }
    if(g_strcmp0(prop, "Menu") == 0) {
      return g_variant_new_object_path(kMenuPath);
    }
    return nullptr;
  }

  static void OnMenuMethodCall(
      GDBusConnection* /*conn*/,
      gchar const* /*sender*/,
      gchar const* /*path*/,
      gchar const* /*iface*/,
      gchar const* method,
      GVariant* params,
      GDBusMethodInvocation* invocation,
      gpointer user_data) {
    auto* self = static_cast<Impl*>(user_data);
    if(g_strcmp0(method, "GetLayout") == 0) {
      gint32 parent_id = 0;
      g_variant_get(params, "(ii@as)", &parent_id, nullptr, nullptr);
      g_dbus_method_invocation_return_value(
          invocation,
          g_variant_new("(u@(ia{sv}av))", 1u, MakeMenuItemNode(parent_id)));
      return;
    }
    if(g_strcmp0(method, "GetGroupProperties") == 0) {
      GVariantIter* id_iter = nullptr;
      g_variant_get(params, "(ai@as)", &id_iter, nullptr);
      GVariantBuilder arr;
      g_variant_builder_init(&arr, G_VARIANT_TYPE("a(ia{sv})"));
      gint32 id = 0;
      while(g_variant_iter_next(id_iter, "i", &id)) {
        g_variant_builder_add(&arr, "(i@a{sv})", id, MakeMenuItemProps(id));
      }
      g_variant_iter_free(id_iter);
      g_dbus_method_invocation_return_value(
          invocation,
          g_variant_new("(@a(ia{sv}))", g_variant_builder_end(&arr)));
      return;
    }
    if(g_strcmp0(method, "Event") == 0) {
      gint32 id = 0;
      gchar const* event_id = nullptr;
      g_variant_get(params, "(i&svu)", &id, &event_id, nullptr, nullptr);
      if(g_strcmp0(event_id, "clicked") == 0) {
        if(id == kMenuToggle && self->callbacks_.on_toggle) {
          self->callbacks_.on_toggle();
        }
        else if(id == kMenuPreferences && self->callbacks_.on_preferences) {
          self->callbacks_.on_preferences();
        }
        else if(id == kMenuQuit && self->callbacks_.on_quit) {
          self->callbacks_.on_quit();
        }
      }
      g_dbus_method_invocation_return_value(invocation, nullptr);
      return;
    }
    if(g_strcmp0(method, "AboutToShow") == 0) {
      g_dbus_method_invocation_return_value(
          invocation,
          g_variant_new("(b)", FALSE));
      return;
    }
    g_dbus_method_invocation_return_error(
        invocation,
        G_DBUS_ERROR,
        G_DBUS_ERROR_UNKNOWN_METHOD,
        "Unknown method %s",
        method);
  }

  static GVariant* OnMenuGetProperty(
      GDBusConnection* /*conn*/,
      gchar const* /*sender*/,
      gchar const* /*path*/,
      gchar const* /*iface*/,
      gchar const* prop,
      GError** /*error*/,
      gpointer /*user_data*/) {
    if(g_strcmp0(prop, "Version") == 0) {
      return g_variant_new_uint32(3);
    }
    if(g_strcmp0(prop, "Status") == 0) {
      return g_variant_new_string("normal");
    }
    return nullptr;
  }

  std::string icon_name_;
  Callbacks callbacks_;
  GDBusConnection* bus_ = nullptr;
  GDBusNodeInfo* sni_node_ = nullptr;
  GDBusNodeInfo* menu_node_ = nullptr;
  guint sni_reg_id_ = 0;
  guint menu_reg_id_ = 0;
  guint watcher_id_ = 0;
};

TrayIcon::TrayIcon()
    : impl_(std::make_unique<Impl>()) {
}

TrayIcon::~TrayIcon() = default;

void TrayIcon::Show(Callbacks callbacks, std::string_view icon_name) {
  impl_->Show(std::move(callbacks), icon_name);
}

void TrayIcon::Hide() {
  impl_->Hide();
}

} // namespace fission::ui
