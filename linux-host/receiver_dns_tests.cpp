#include "receiver_dns.hpp"

#include <initializer_list>
#include <iostream>

namespace {
void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

bool accepts(std::initializer_list<std::string_view> fields) {
    GVariantBuilder txt;
    g_variant_builder_init(&txt, G_VARIANT_TYPE("aay"));
    for (auto field : fields)
        g_variant_builder_add_value(&txt, g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE,
                                                                    field.data(), field.size(), 1));
    tether::Variant value(g_variant_ref_sink(g_variant_builder_end(&txt)), g_variant_unref);
    return receiver::txt_protocol(value.get());
}
} // namespace

int main() {
    try {
        check(accepts({"txtvers=1", "proto=1"}), "expected TXT rejected");
        check(accepts({"txtvers=1", "proto=2"}), "stream protocol TXT rejected");
        check(accepts({"extra=foo", "PROTO=1", "TXTvers=1"}), "compatible extended TXT rejected");
        check(!accepts({"txtvers=1"}) && !accepts({"txtvers=1", "proto=3"})
              && !accepts({"txtvers=2", "proto=1"}), "missing or unsupported version accepted");
        check(!accepts({"txtvers=1", "proto=1", "PROTO=1"}), "duplicate version accepted");
        check(!accepts({"txtvers=1", std::string_view("proto=1\0junk", 12)}), "binary version accepted");
        check(!accepts({"txtvers=1", "proto"}), "valueless version accepted");
        check(receiver::parse_port("1") == 1 && receiver::parse_port("65535") == 65535,
              "valid port rejected");
        for (auto invalid : {"0", "65536", "-2", "12x", ""}) {
            bool rejected = false;
            try { receiver::parse_port(invalid); } catch (const std::invalid_argument&) { rejected = true; }
            check(rejected, "invalid port accepted");
        }
        auto ip = receiver::parse_ip("fe80::123");
        check(receiver::address_text(ip.get(), "example-usb") == "fe80::123%example-usb",
              "IPv6 link-local scope missing");
        for (auto invalid : {"example.local", "0.0.0.0", "ff02::1", "127.0.0.1"}) {
            bool rejected = false;
            try { receiver::parse_ip(invalid); } catch (const std::invalid_argument&) { rejected = true; }
            check(rejected, "invalid fallback address accepted");
        }
        std::cout << "DNS-SD TXT compatibility, manual endpoints, and IPv6 scope passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
