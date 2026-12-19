#include "usb_tether.hpp"

#include <iostream>
#include <stdexcept>

namespace {
using namespace tether;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct Fixture {
    fs::path root;
    Fixture() {
        GError* error = nullptr;
        std::unique_ptr<gchar, decltype(&g_free)> path(g_dir_make_tmp("usb-tether-test-XXXXXX", &error), g_free);
        if (!path) {
            std::string message = error->message;
            g_error_free(error);
            throw std::runtime_error(message);
        }
        root = path.get();
    }
    ~Fixture() {
        std::error_code error;
        fs::remove_all(root, error);
    }
};

void address_row(GVariantBuilder& all, const char* address, guint32 prefix) {
    GVariantBuilder row;
    g_variant_builder_init(&row, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&row, "{sv}", "address", g_variant_new_string(address));
    g_variant_builder_add(&row, "{sv}", "prefix", g_variant_new_uint32(prefix));
    g_variant_builder_add_value(&all, g_variant_builder_end(&row));
}

void addresses_test() {
    GVariantBuilder builder;
    g_variant_builder_init(&builder, G_VARIANT_TYPE("aa{sv}"));
    address_row(builder, "203.0.113.42", 27);
    address_row(builder, "203.0.113.42", 27);
    address_row(builder, "2001:0db8::7", 61);
    address_row(builder, "fe80::9", 64);
    address_row(builder, "192.0.2.7", 33);
    address_row(builder, "2001:db8::8", 129);
    address_row(builder, "invalid", 24);
    Variant data(g_variant_ref_sink(g_variant_builder_end(&builder)), g_variant_unref);
    std::vector<std::string> addresses;
    append_addresses(data.get(), G_SOCKET_FAMILY_IPV4, addresses);
    require(addresses == std::vector<std::string>{"203.0.113.42/27"}, "IPv4 validation or deduplication failed");
    append_addresses(data.get(), G_SOCKET_FAMILY_IPV6, addresses);
    require(addresses == std::vector<std::string>{"2001:db8::7/61", "203.0.113.42/27", "fe80::9/64"},
            "IPv6 validation or normalization failed");
}

void ancestry_and_hotplug_test() {
    Fixture fixture;
    auto root = fixture.root;
    const auto net = root / "class/net";
    const auto usb = root / "devices/pci/usb1/1-6/1-6.2";
    const auto function = usb / "1-6.2:1.0";
    const auto attached = function / "net/linkdevice37";
    const auto non_usb = root / "devices/pci/net/unrelated";
    fs::create_directories(net);
    fs::create_directories(attached);
    fs::create_directories(non_usb);
    fs::create_directories(root / "bus/usb");
    fs::create_directories(root / "bus/pci");
    fs::create_directory_symlink(root / "bus/usb", usb / "subsystem");
    fs::create_directory_symlink(root / "bus/usb", function / "subsystem");
    fs::create_directory_symlink(root / "bus/pci", non_usb.parent_path().parent_path() / "subsystem");
    std::ofstream(usb / "uevent") << "DEVTYPE=usb_device\n";
    std::ofstream(function / "uevent") << "DEVTYPE=usb_interface\n";
    fs::create_directory_symlink(non_usb, net / "unrelated");

    require(!usb_parent(net, "unrelated"), "PCI interface mistaken for USB");
    require(!usb_parent(net, "../outside"), "interface path traversal accepted");
    require(!usb_parent(net, "linkdevice37"), "absent interface resolved");
    fs::create_directory_symlink(fs::relative(attached, net), net / "linkdevice37");
    auto parent = usb_parent(net, "linkdevice37");
    require(parent && *parent == usb, "USB ancestor through interface and hub was not detected");

    Snapshot empty;
    Snapshot pending{{"linkdevice37", {*parent, "linkdevice37", 30, {}}}};
    Snapshot ready{{"linkdevice37", {*parent, "linkdevice37", 100, {"203.0.113.42/27"}}}};
    const auto verify = [](const Snapshot& before, const Snapshot& after, std::vector<Change> expected) {
        std::vector<Change> actual;
        report_changes(before, after, [&](auto change, const auto& name, const auto&) {
            require(name == "linkdevice37", "unexpected interface name");
            actual.push_back(change);
        });
        require(actual == expected, "unexpected hotplug or address event");
    };
    verify(empty, pending, {Change::Connected});
    verify(pending, ready, {Change::Updated});
    verify(ready, ready, {});
    auto renewed = ready;
    renewed.begin()->second.addresses = {"2001:db8::7/61"};
    verify(ready, renewed, {Change::Updated});
    auto replaced = ready;
    replaced.begin()->second.usb = root / "other-usb";
    verify(ready, replaced, {Change::Disconnected, Change::Connected});
    fs::remove_all(function);
    require(!usb_parent(net, "linkdevice37"), "dangling net class symlink treated as attached");
    verify(ready, empty, {Change::Disconnected});
}
} // namespace

int main() {
    try {
        addresses_test();
        ancestry_and_hotplug_test();
        std::cout << "USB ancestry, IPv4/IPv6, cable lifecycle and address changes passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
