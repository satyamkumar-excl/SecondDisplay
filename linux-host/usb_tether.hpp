#pragma once

#include <gio/gio.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace tether {
namespace fs = std::filesystem;
using Variant = std::unique_ptr<GVariant, decltype(&g_variant_unref)>;

inline std::optional<fs::path> usb_parent(const fs::path& net_class, std::string_view interface) {
    const fs::path name(interface);
    if (name.empty() || name != name.filename() || name == "." || name == "..")
        return std::nullopt;
    std::error_code error;
    auto node = fs::canonical(net_class / name, error);
    if (error) return std::nullopt;
    while (node != node.root_path()) {
        const auto subsystem = fs::read_symlink(node / "subsystem", error);
        if (!error && subsystem.filename() == "usb") {
            std::ifstream event(node / "uevent");
            for (std::string field; std::getline(event, field);)
                if (field == "DEVTYPE=usb_device") return node;
        }
        node = node.parent_path();
    }
    return std::nullopt;
}

inline void append_addresses(GVariant* data, GSocketFamily family, std::vector<std::string>& addresses) {
    if (!data || !g_variant_is_of_type(data, G_VARIANT_TYPE("aa{sv}"))) return;
    GVariantIter iter;
    g_variant_iter_init(&iter, data);
    while (auto* entry = g_variant_iter_next_value(&iter)) {
        Variant row(entry, g_variant_unref);
        const gchar* text = nullptr;
        guint32 prefix = 0;
        if (!g_variant_lookup(entry, "address", "&s", &text) ||
            !g_variant_lookup(entry, "prefix", "u", &prefix)) continue;
        std::unique_ptr<GInetAddress, decltype(&g_object_unref)> ip(
            g_inet_address_new_from_string(text), g_object_unref);
        if (!ip || g_inet_address_get_family(ip.get()) != family ||
            prefix > g_inet_address_get_native_size(ip.get()) * 8) continue;
        std::unique_ptr<gchar, decltype(&g_free)> canonical(g_inet_address_to_string(ip.get()), g_free);
        addresses.push_back(std::string(canonical.get()) + "/" + std::to_string(prefix));
    }
    std::sort(addresses.begin(), addresses.end());
    addresses.erase(std::unique(addresses.begin(), addresses.end()), addresses.end());
}

struct Interface {
    fs::path usb;
    std::string ip_interface;
    guint32 state = 0;
    std::vector<std::string> addresses;
};
using Snapshot = std::map<std::string, Interface>;

enum class Change { Connected, Updated, Disconnected };

template<class Report>
void report_changes(const Snapshot& before, const Snapshot& after, Report report) {
    for (const auto& [name, previous] : before) {
        auto next = after.find(name);
        if (next == after.end() || next->second.usb != previous.usb)
            report(Change::Disconnected, name, previous);
    }
    for (const auto& [name, current] : after) {
        auto previous = before.find(name);
        if (previous == before.end() || previous->second.usb != current.usb) {
            report(Change::Connected, name, current);
        } else if (previous->second.ip_interface != current.ip_interface ||
                   previous->second.state != current.state ||
                   previous->second.addresses != current.addresses) {
            report(Change::Updated, name, current);
        }
    }
}
} // namespace tether
