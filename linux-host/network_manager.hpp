#pragma once

#include "usb_tether.hpp"

#include <stdexcept>

namespace tether {
constexpr auto service = "org.freedesktop.NetworkManager";
constexpr auto manager = "/org/freedesktop/NetworkManager";
constexpr auto device_interface = "org.freedesktop.NetworkManager.Device";
constexpr auto properties = "org.freedesktop.DBus.Properties";
inline std::runtime_error dbus_error(GError* error) {
    std::runtime_error failure(error ? error->message : "D-Bus call failed");
    g_clear_error(&error);
    return failure;
}

class NetworkManager {
    std::unique_ptr<GDBusConnection, decltype(&g_object_unref)> bus{nullptr, g_object_unref};

    tether::Variant call(const char* path, const char* interface, const char* method,
                         GVariant* args, const GVariantType* result) {
        GError* error = nullptr;
        tether::Variant reply(g_dbus_connection_call_sync(bus.get(), service, path, interface,
            method, args, result, G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000, nullptr, &error), g_variant_unref);
        if (!reply) throw dbus_error(error);
        return reply;
    }

    void read_addresses(GVariant* device, const char* property, const char* config_interface,
                        GSocketFamily family, tether::Interface& entry) {
        const gchar* path = nullptr;
        if (!g_variant_lookup(device, property, "&o", &path) || std::string_view(path) == "/")
            return;
        auto reply = call(path, properties, "Get", g_variant_new("(ss)", config_interface, "AddressData"),
                          G_VARIANT_TYPE("(v)"));
        GVariant* value = nullptr;
        g_variant_get(reply.get(), "(v)", &value);
        tether::Variant data(value, g_variant_unref);
        tether::append_addresses(data.get(), family, entry.addresses);
    }

public:
    tether::Snapshot snapshot() {
        if (!bus || g_dbus_connection_is_closed(bus.get())) {
            GError* error = nullptr;
            bus.reset(g_bus_get_sync(G_BUS_TYPE_SYSTEM, nullptr, &error));
            if (!bus) throw dbus_error(error);
        }
        auto reply = call(manager, service, "GetDevices", nullptr, G_VARIANT_TYPE("(ao)"));
        tether::Variant paths(g_variant_get_child_value(reply.get(), 0), g_variant_unref);
        GVariantIter iter;
        g_variant_iter_init(&iter, paths.get());
        const gchar* path = nullptr;
        tether::Snapshot result;
        while (g_variant_iter_next(&iter, "&o", &path)) {
            auto device = call(path, properties, "GetAll", g_variant_new("(s)", device_interface),
                               G_VARIANT_TYPE("(a{sv})"));
            tether::Variant data(g_variant_get_child_value(device.get(), 0), g_variant_unref);
            const gchar* name = nullptr;
            if (!g_variant_lookup(data.get(), "Interface", "&s", &name)) continue;
            auto parent = tether::usb_parent("/sys/class/net", name);
            if (!parent) continue;
            const gchar* ip_name = nullptr;
            g_variant_lookup(data.get(), "IpInterface", "&s", &ip_name);
            tether::Interface entry{*parent, ip_name && *ip_name ? ip_name : name, 0, {}};
            g_variant_lookup(data.get(), "State", "u", &entry.state);
            read_addresses(data.get(), "Ip4Config", "org.freedesktop.NetworkManager.IP4Config",
                           G_SOCKET_FAMILY_IPV4, entry);
            read_addresses(data.get(), "Ip6Config", "org.freedesktop.NetworkManager.IP6Config",
                           G_SOCKET_FAMILY_IPV6, entry);
            result.emplace(name, std::move(entry));
        }
        return result;
    }
};

} // namespace tether
