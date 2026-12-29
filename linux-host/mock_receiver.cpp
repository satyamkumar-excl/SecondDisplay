#include "video_receive.hpp"

#include <csignal>
#include <cstring>
#include <ifaddrs.h>
#include <iostream>
#include <netinet/in.h>
#include <unistd.h>

namespace {
using namespace receiver;
std::atomic<bool> stopped{false};
void stop(int) { stopped = 1; }

bool assigned_to(const char* name, GInetAddress* ip) {
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0) throw std::runtime_error("could not enumerate local interface addresses");
    std::unique_ptr<ifaddrs, decltype(&freeifaddrs)> owner(list, freeifaddrs);
    const bool v4 = g_inet_address_get_family(ip) == G_SOCKET_FAMILY_IPV4;
    for (auto* item = list; item; item = item->ifa_next) {
        if (!item->ifa_addr || std::string_view(item->ifa_name) != name ||
            item->ifa_addr->sa_family != (v4 ? AF_INET : AF_INET6)) continue;
        const auto* addr = v4
            ? static_cast<const void*>(&reinterpret_cast<const sockaddr_in*>(item->ifa_addr)->sin_addr)
            : static_cast<const void*>(&reinterpret_cast<const sockaddr_in6*>(item->ifa_addr)->sin6_addr);
        if (!std::memcmp(addr, g_inet_address_to_bytes(ip), g_inet_address_get_native_size(ip))) return true;
    }
    return false;
}

GVariant* service_txt(bool decode) {
    GVariantBuilder txt;
    g_variant_builder_init(&txt, G_VARIANT_TYPE("aay"));
    for (std::string_view item : {"txtvers=1", decode ? "proto=2" : "proto=1"})
        g_variant_builder_add_value(&txt, g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE,
                                                                   item.data(), item.size(), 1));
    return g_variant_builder_end(&txt);
}

void on_group(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* signal,
              GVariant* args, gpointer context) {
    if (std::string_view(signal) != "StateChanged" ||
        !g_variant_is_of_type(args, G_VARIANT_TYPE("(is)"))) return;
    gint state;
    const gchar* error;
    g_variant_get(args, "(i&s)", &state, &error);
    *static_cast<int*>(context) = state;
    if (state >= 3) std::cerr << "Avahi advertisement: " << error << '\n';
}

void accept_client(GSocket* listener, bool decode) {
    GError* error = nullptr;
    Object<GSocket> accepted(g_socket_accept(listener, nullptr, &error), g_object_unref);
    if (error && !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK))
        throw tether::dbus_error(error);
    g_clear_error(&error);
    if (accepted && decode) {
        try {
            video::TcpTransport transport(accepted.get(), stopped);
            video::receive_video(transport, stopped);
        } catch (const std::exception& failure) {
            std::cerr << "Session rejected: " << failure.what() << std::endl;
        }
    }
}

int run(const char* interface, const char* address, guint16 port, bool decode, bool local = false) {
    auto ip = local ? Object<GInetAddress>(g_inet_address_new_loopback(G_SOCKET_FAMILY_IPV4), g_object_unref)
                    : parse_ip(address);
    const auto index = if_nametoindex(interface);
    if (!index || !assigned_to(interface, ip.get()))
        throw std::invalid_argument("the address must be assigned to the named interface");
    auto family = g_inet_address_get_family(ip.get());
    const int protocol = family == G_SOCKET_FAMILY_IPV4 ? ipv4 : ipv6;
    GError* error = nullptr;
    Object<GSocket> listener(g_socket_new(family, G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_TCP, &error), g_object_unref);
    if (!listener) throw tether::dbus_error(error);
    const auto scoped = address_text(ip.get(), interface);
    Object<GSocketAddress> bind_address(g_inet_socket_address_new_from_string(scoped.c_str(), port), g_object_unref);
    if (!bind_address) throw std::runtime_error("could not construct the TCP bind address");
    if (!g_socket_bind(listener.get(), bind_address.get(), FALSE, &error) ||
        !g_socket_listen(listener.get(), &error)) throw tether::dbus_error(error);
    g_socket_set_blocking(listener.get(), FALSE);

    if (local) {
        std::cout << "Listening for local video on 127.0.0.1:" << port << std::endl;
        while (!stopped) {
            accept_client(listener.get(), true);
            g_usleep(2000);
        }
        return 0;
    }

    Avahi client;
    int state = 0;
    auto created = client.call("/", server, "EntryGroupNew", nullptr, G_VARIANT_TYPE("(o)"));
    AvahiObject advertisement(client, group, created.get());
    advertisement.listen(on_group, &state);
    std::string id = std::to_string(getpid());
    const auto name = "SecondDisp Mock " + id;
    const auto host = "seconddisp-mock-" + id + ".local";
    constexpr guint no_reverse = 16; // AVAHI_PUBLISH_NO_REVERSE
    constexpr guint no_cookie = 32;  // AVAHI_PUBLISH_NO_COOKIE
    advertisement.call("AddAddress", g_variant_new("(iiuss)", static_cast<int>(index), protocol,
                                                    no_reverse, host.c_str(), address));
    advertisement.call("AddService", g_variant_new("(iiussssq@aay)", static_cast<int>(index), protocol,
        no_cookie, name.c_str(), service_type, domain, host.c_str(), port, service_txt(decode)));
    advertisement.call("Commit");

    constexpr int established = 2;
    const auto deadline = g_get_monotonic_time() + 8 * G_TIME_SPAN_SECOND;
    bool announced = false;
    while (!stopped) {
        while (g_main_context_iteration(nullptr, FALSE)) {}
        if (state > established || (!announced && g_get_monotonic_time() >= deadline))
            throw std::runtime_error("Avahi failed to establish mock service");
        if (state == established && !announced) {
            std::cout << "Advertising " << name << " " << service_type << " txtvers=1 proto=" << (decode ? stream_version : 1)
                      << " interface=" << interface << " ifindex=" << index
                      << " address=" << scoped << " port=" << port << std::endl;
            announced = true;
        }
        if (if_nametoindex(interface) != index) throw std::runtime_error("mock interface disappeared");
        accept_client(listener.get(), decode);
        g_usleep(20000);
    }
    advertisement.call("Reset");
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    constexpr auto usage = "usage: mock-receiver [--decode] IFACE LOCAL_IP PORT\n"
                           "       mock-receiver --local-decode PORT";
    const bool decode = argc == 5 && std::string_view(argv[1]) == "--decode";
    const bool local = argc == 3 && std::string_view(argv[1]) == "--local-decode";
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::cout << usage << '\n';
        return 0;
    }
    if (argc != 4 && !decode && !local) {
        std::cerr << usage << '\n';
        return 2;
    }
    std::signal(SIGPIPE, SIG_IGN);
    std::signal(SIGINT, stop);
    std::signal(SIGTERM, stop);
    try {
        if (local || decode) gst_init(nullptr, nullptr);
        if (local) return run("lo", "127.0.0.1", parse_port(argv[2]), true, true);
        const int first = decode ? 2 : 1;
        return run(argv[first], argv[first + 1], parse_port(argv[first + 2]), decode);
    } catch (const std::invalid_argument& error) {
        std::cerr << error.what() << '\n';
        return 2;
    } catch (const std::exception& error) {
        std::cerr << "Mock receiver: " << error.what() << '\n';
        return 1;
    }
}
