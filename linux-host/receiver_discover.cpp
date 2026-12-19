#include "receiver_dns.hpp"

#include <csignal>
#include <iomanip>
#include <iostream>
#include <set>
#include <tuple>

namespace {
using namespace receiver;
volatile std::sig_atomic_t stopped = 0;
void stop(int) { stopped = 1; }

struct Candidate {
    int protocol;
    std::string name;
    bool operator<(const Candidate& other) const {
        return std::tie(protocol, name) < std::tie(other.protocol, other.name);
    }
};
struct BrowserState {
    int index;
    std::set<Candidate> pending;
    bool failed = false;
};

void on_browser(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* signal,
                GVariant* args, gpointer context) {
    auto& state = *static_cast<BrowserState*>(context);
    const std::string_view event(signal);
    if (event == "Failure") state.failed = true;
    if ((event != "ItemNew" && event != "ItemRemove") ||
        !g_variant_is_of_type(args, G_VARIANT_TYPE("(iisssu)"))) return;
    gint index, protocol;
    const gchar *name, *type, *record_domain;
    guint flags;
    g_variant_get(args, "(ii&s&s&su)", &index, &protocol, &name, &type, &record_domain, &flags);
    if (index != state.index || (protocol != ipv4 && protocol != ipv6) ||
        std::string_view(type) != service_type || std::string_view(record_domain) != domain) return;
    if (event == "ItemNew") state.pending.insert({protocol, name});
    else state.pending.erase({protocol, name});
}

void print(const char* method, const Interface& interface, GInetAddress* ip, guint16 port,
           const char* name = nullptr, unsigned wire_version = 0) {
    std::cout << "source=" << method << " interface=" << interface.name << " ifindex=" << interface.index
              << " address=" << address_text(ip, interface.name) << " port=" << port;
    if (name) std::cout << " name=" << std::quoted(name) << " txtvers=1 proto=" << wire_version;
    std::cout << '\n';
}

bool resolve(Avahi& client, const Interface& interface, const Candidate& record, int timeout, bool stream_only) {
    try {
        auto reply = client.call("/", server, "ResolveService",
            g_variant_new("(iisssiu)", interface.index, record.protocol, record.name.c_str(),
                          service_type, domain, record.protocol, multicast),
            G_VARIANT_TYPE("(iissssisqaayu)"), timeout);
        gint index, protocol, address_protocol;
        const gchar *name, *type, *record_domain, *host, *address;
        guint16 port;
        GVariant* txt_value;
        guint flags;
        g_variant_get(reply.get(), "(ii&s&s&s&si&sq@aayu)", &index, &protocol, &name, &type,
                      &record_domain, &host, &address_protocol, &address, &port, &txt_value, &flags);
        tether::Variant txt(txt_value, g_variant_unref);
        const auto wire_version = txt_protocol(txt.get());
        if (index != interface.index || protocol != record.protocol || address_protocol != protocol ||
            std::string_view(name) != record.name || std::string_view(type) != service_type ||
            std::string_view(record_domain) != domain || !port || !wire_version || (stream_only && wire_version != stream_version)) return false;
        auto ip = parse_ip(address);
        if ((g_inet_address_get_family(ip.get()) == G_SOCKET_FAMILY_IPV4 ? ipv4 : ipv6) != protocol ||
            if_nametoindex(interface.name.c_str()) != static_cast<unsigned>(index) ||
            !tether::usb_parent("/sys/class/net", interface.name)) return false;
        print("mdns", interface, ip.get(), port, name, wire_version);
        return true;
    } catch (const std::exception& error) {
        std::cerr << "Could not resolve " << std::quoted(record.name) << ": " << error.what() << '\n';
        return false;
    }
}

int discover(const Interface& interface, bool stream_only) {
    Avahi client;
    BrowserState state{interface.index, {}, false};
    auto prepared = client.call("/", server, "ServiceBrowserPrepare",
        g_variant_new("(iissu)", interface.index, any_protocol, service_type, domain, multicast),
        G_VARIANT_TYPE("(o)"));
    AvahiObject object(client, browser, prepared.get());
    object.listen(on_browser, &state);
    object.call("Start");
    const auto deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (!stopped && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(nullptr, FALSE)) {}
        if (state.failed) throw std::runtime_error("Avahi browser failed on the selected USB interface");
        if (if_nametoindex(interface.name.c_str()) != static_cast<unsigned>(interface.index))
            throw std::runtime_error("USB interface disappeared during discovery");
        if (state.pending.empty()) {
            g_usleep(20000);
            continue;
        }
        auto candidate = state.pending.extract(state.pending.begin());
        int remaining = static_cast<int>((deadline - g_get_monotonic_time()) / 1000);
        if (remaining < 1) break;
        if (resolve(client, interface, candidate.value(), std::min(remaining, 1200), stream_only)) return 0;
    }
    if (stopped) return 130;
    std::cerr << "No compatible receiver on " << interface.name << "; use --manual IP PORT\n";
    return 1;
}
} // namespace

int main(int argc, char** argv) {
    constexpr auto usage = "usage: receiver-discover [--interface IFACE] [--stream | --manual IP PORT]";
    std::string requested;
    bool stream_only = false;
    const char* address = nullptr;
    const char* port = nullptr;
    for (int index = 1; index < argc; ++index) {
        const std::string_view option(argv[index]);
        if (option == "--help" && argc == 2) {
            std::cout << usage << '\n';
            return 0;
        }
        if (option == "--interface" && requested.empty() && index + 1 < argc && *argv[index + 1]) {
            requested = argv[++index];
        } else if (option == "--stream" && !stream_only && !address) {
            stream_only = true;
        } else if (option == "--manual" && !stream_only && !address && index + 2 < argc) {
            address = argv[++index];
            port = argv[++index];
        } else {
            std::cerr << usage << '\n';
            return 2;
        }
    }
    std::signal(SIGINT, stop);
    std::signal(SIGTERM, stop);
    try {
        if (address) {
            auto ip = parse_ip(address);
            auto number = parse_port(port);
            print("manual", select_usb(requested), ip.get(), number);
            return 0;
        }
        return discover(select_usb(requested), stream_only);
    } catch (const std::invalid_argument& error) {
        std::cerr << error.what() << '\n';
        return 2;
    } catch (const std::exception& error) {
        std::cerr << "Discovery: " << error.what() << '\n';
        return 1;
    }
}
