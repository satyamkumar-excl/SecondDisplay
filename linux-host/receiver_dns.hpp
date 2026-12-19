#pragma once

#include "network_manager.hpp"

#include <charconv>
#include <net/if.h>
#include <stdexcept>

namespace receiver {
constexpr unsigned stream_version = 2;
constexpr auto service_type = "_seconddisp._tcp";
constexpr auto domain = "local";
constexpr auto avahi = "org.freedesktop.Avahi";
constexpr auto server = "org.freedesktop.Avahi.Server2";
constexpr auto browser = "org.freedesktop.Avahi.ServiceBrowser";
constexpr auto group = "org.freedesktop.Avahi.EntryGroup";
constexpr guint multicast = 2; // AVAHI_LOOKUP_USE_MULTICAST
constexpr gint any_protocol = -1;
constexpr gint ipv4 = 0;
constexpr gint ipv6 = 1;

template<class T>
using Object = std::unique_ptr<T, decltype(&g_object_unref)>;

inline guint16 parse_port(std::string_view text) {
    unsigned port = 0;
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, port);
    if (result.ec != std::errc{} || result.ptr != end || port == 0 || port > 65535)
        throw std::invalid_argument("port must be an integer from 1 to 65535");
    return static_cast<guint16>(port);
}

inline Object<GInetAddress> parse_ip(const char* text) {
    Object<GInetAddress> ip(g_inet_address_new_from_string(text), g_object_unref);
    if (!ip || g_inet_address_get_is_any(ip.get()) || g_inet_address_get_is_multicast(ip.get()) ||
        g_inet_address_get_is_loopback(ip.get()))
        throw std::invalid_argument("expected a unicast IPv4 or IPv6 address");
    return ip;
}

inline std::string address_text(GInetAddress* ip, const std::string& interface) {
    std::unique_ptr<gchar, decltype(&g_free)> address(g_inet_address_to_string(ip), g_free);
    std::string text(address.get());
    if (g_inet_address_get_family(ip) == G_SOCKET_FAMILY_IPV6 && g_inet_address_get_is_link_local(ip))
        text += "%" + interface;
    return text;
}

inline unsigned txt_protocol(GVariant* records) {
    if (!records || !g_variant_is_of_type(records, G_VARIANT_TYPE("aay"))) return 0;
    bool version = false;
    unsigned protocol = 0;
    GVariantIter iter;
    g_variant_iter_init(&iter, records);
    while (auto* value = g_variant_iter_next_value(&iter)) {
        tether::Variant field(value, g_variant_unref);
        gsize size = 0;
        const auto* data = static_cast<const char*>(g_variant_get_fixed_array(value, &size, 1));
        if (!size) continue;
        const std::string_view item(data, size);
        auto equal = item.find('=');
        auto key = item.substr(0, equal);
        if (key.size() == 7 && g_ascii_strncasecmp(key.data(), "txtvers", key.size()) == 0) {
            if (version || equal == std::string_view::npos || item.substr(equal + 1) != "1") return 0;
            version = true;
        } else if (key.size() == 5 && g_ascii_strncasecmp(key.data(), "proto", key.size()) == 0) {
            if (protocol || equal == std::string_view::npos) return 0;
            const auto value = item.substr(equal + 1);
            if (value == "1") protocol = 1;
            else if (value == "2") protocol = stream_version;
            else return 0;
        }
    }
    return version ? protocol : 0;
}

class Avahi {
    Object<GDBusConnection> connection{nullptr, g_object_unref};

public:
    Avahi() {
        GError* error = nullptr;
        connection.reset(g_bus_get_sync(G_BUS_TYPE_SYSTEM, nullptr, &error));
        if (!connection) throw tether::dbus_error(error);
    }
    GDBusConnection* bus() const { return connection.get(); }

    tether::Variant call(const char* path, const char* interface, const char* method,
                         GVariant* args, const GVariantType* result, int timeout = 2000) {
        GError* error = nullptr;
        tether::Variant reply(g_dbus_connection_call_sync(bus(), avahi, path, interface, method,
            args, result, G_DBUS_CALL_FLAGS_NO_AUTO_START, timeout, nullptr, &error), g_variant_unref);
        if (!reply) throw tether::dbus_error(error);
        return reply;
    }
};

class AvahiObject {
    Avahi& client;
    const char* interface;
    guint subscription = 0;

public:
    const std::string path;
    AvahiObject(Avahi& avahi_client, const char* iface, GVariant* created)
        : client(avahi_client), interface(iface), path(object_path(created)) {}
    AvahiObject(const AvahiObject&) = delete;
    ~AvahiObject() {
        if (subscription) g_dbus_connection_signal_unsubscribe(client.bus(), subscription);
        try { call("Free"); } catch (const std::exception&) {}
    }
    void listen(GDBusSignalCallback callback, void* context) {
        subscription = g_dbus_connection_signal_subscribe(client.bus(), avahi, interface,
            nullptr, path.c_str(), nullptr, G_DBUS_SIGNAL_FLAGS_NONE, callback, context, nullptr);
    }
    void call(const char* method, GVariant* args = nullptr) {
        client.call(path.c_str(), interface, method, args, G_VARIANT_TYPE_UNIT);
    }

private:
    static std::string object_path(GVariant* reply) {
        const gchar* value = nullptr;
        g_variant_get(reply, "(&o)", &value);
        return value;
    }
};
struct Interface {
    std::string name;
    int index;
};
inline Interface select_usb(const std::string& requested) {
    tether::NetworkManager network;
    std::map<std::string, int> usable;
    for (const auto& [name, data] : network.snapshot()) {
        if (data.addresses.empty() || (!requested.empty() && requested != name &&
                                       requested != data.ip_interface)) continue;
        if (auto index = if_nametoindex(data.ip_interface.c_str());
            index && tether::usb_parent("/sys/class/net", data.ip_interface) ==
                     std::optional<tether::fs::path>(data.usb))
            usable.emplace(data.ip_interface, static_cast<int>(index));
    }
    if (usable.empty()) throw std::runtime_error("no USB interface with an IP address matches; run usb-tether-probe");
    if (usable.size() != 1) throw std::runtime_error("multiple USB interfaces have addresses; specify --interface");
    return {usable.begin()->first, usable.begin()->second};
}

} // namespace receiver
