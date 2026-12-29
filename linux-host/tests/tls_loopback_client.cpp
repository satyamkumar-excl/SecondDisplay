#include "../video_wire.hpp"
#include "../tls_client_transport.hpp"

#include <csignal>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 3 && argc != 5) {
        std::cerr << "usage: tls-loopback-client PORT SERVER_CERT [CLIENT_CERT CLIENT_KEY]\n";
        return 2;
    }
    std::signal(SIGPIPE, SIG_IGN);
    try {
        GError* error = nullptr;
        video::Object<GSocket> socket(g_socket_new(G_SOCKET_FAMILY_IPV4, G_SOCKET_TYPE_STREAM,
                                                   G_SOCKET_PROTOCOL_TCP, &error), g_object_unref);
        if (!socket) throw tether::dbus_error(error);
        video::Object<GSocketAddress> target(
            g_inet_socket_address_new_from_string("127.0.0.1", receiver::parse_port(argv[1])), g_object_unref);
        const std::atomic<bool> stopped{false};
        video::TcpTransport(socket.get(), stopped).connect(target.get());
        video::TlsClientTransport transport(socket.get(), argv[2],
                                             argc == 5 ? argv[3] : nullptr, argc == 5 ? argv[4] : nullptr);
        std::cout << "TLS authenticated; starting video protocol" << std::endl;
        video::negotiate(transport);
        constexpr std::array<std::uint8_t, 15> access_unit{0,0,1,103,1,0,0,1,104,1,0,0,1,101,1};
        const auto picture = video::record(video::picture, access_unit.size(), 0);
        const auto end = video::record(video::end, 0, 0);
        const auto deadline = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
        transport.write(picture.data(), picture.size(), deadline);
        transport.write(access_unit.data(), access_unit.size(), deadline);
        transport.write(end.data(), end.size(), deadline);
        video::Ack ack{};
        transport.read(ack.data(), ack.size(), deadline);
        if (!std::equal(video::ack_magic.begin(), video::ack_magic.end(), ack.begin()) ||
            video::get(ack.data() + video::ack_magic.size(), 8) != 1)
            throw std::runtime_error("Invalid SDOK");
        std::cout << "SDOK verified" << std::endl;
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 5;
    }
}
