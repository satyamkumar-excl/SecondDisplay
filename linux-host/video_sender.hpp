#pragma once

#include "video_wire.hpp"
#include "h264.hpp"
#include "stream_timing.hpp"

#include <sys/ioctl.h>
#include <sys/socket.h>

namespace video {
struct Connection {
    Object<GSocket> socket;
    receiver::Interface interface;

    void check() const {
        if (if_nametoindex(interface.name.c_str()) != static_cast<unsigned>(interface.index))
            throw std::runtime_error("stream interface disappeared");
        constexpr auto incoming = static_cast<GIOCondition>(G_IO_IN | G_IO_HUP | G_IO_ERR);
        if (g_socket_condition_check(socket.get(), incoming) & incoming)
            throw std::runtime_error("receiver disconnected or sent an early response");
    }
};

inline Connection connect_receiver(const char* interface, const char* address, guint16 port) {
    auto selected = interface ? receiver::select_usb(interface)
                              : receiver::Interface{"lo", static_cast<int>(if_nametoindex("lo"))};
    const auto& scope = selected.name;
    const std::string literal(address);
    auto zone = literal.find('%');
    auto ip = interface ? receiver::parse_ip(literal.substr(0, zone).c_str())
                        : Object<GInetAddress>(g_inet_address_new_loopback(G_SOCKET_FAMILY_IPV4), g_object_unref);
    if (zone != std::string::npos && (literal.substr(zone + 1) != scope ||
        g_inet_address_get_family(ip.get()) != G_SOCKET_FAMILY_IPV6 ||
        !g_inet_address_get_is_link_local(ip.get())))
        throw std::invalid_argument("IPv6 zone must name the selected USB interface");

    GError* error = nullptr;
    Object<GSocket> socket(g_socket_new(g_inet_address_get_family(ip.get()), G_SOCKET_TYPE_STREAM,
                                      G_SOCKET_PROTOCOL_TCP, &error), g_object_unref);
    if (!socket) throw tether::dbus_error(error);
    if (interface && setsockopt(g_socket_get_fd(socket.get()), SOL_SOCKET, SO_BINDTODEVICE,
                               scope.c_str(), scope.size() + 1) != 0)
        throw std::runtime_error("could not bind TCP to USB interface " + scope + ": " + std::strerror(errno));
    auto scoped = receiver::address_text(ip.get(), scope);
    Object<GSocketAddress> destination(g_inet_socket_address_new_from_string(scoped.c_str(), port),
                                       g_object_unref);
    if (!destination) throw std::runtime_error("invalid receiver socket address");
    Link(socket.get(), h264::interrupted).connect(destination.get());
    std::cout << "TCP connected interface=" << scope << " address=" << scoped << " port=" << port
              << " protocol=" << unsigned(version) << std::endl;
    return {std::move(socket), std::move(selected)};
}

class Sender {
    Link link;
    GSocket* socket;
    StreamTiming& timing;
    GstClockTime origin = GST_CLOCK_TIME_NONE;
    GstClockTime previous = 0;

    int pending_bytes() const {
        int bytes = 0;
        return ioctl(g_socket_get_fd(socket), TIOCOUTQ, &bytes) == 0 ? bytes : -1;
    }

    void write_picture(GstBuffer* buffer, gint64 depth) {
        const auto pts = GST_BUFFER_PTS(buffer);
        const auto size = gst_buffer_get_size(buffer);
        if (!GST_CLOCK_TIME_IS_VALID(pts) || !size || size > max_payload ||
            GST_BUFFER_FLAG_IS_SET(buffer, GST_BUFFER_FLAG_CORRUPTED))
            throw std::runtime_error("invalid encoded access unit");
        if (!sent) {
            if (GST_BUFFER_FLAG_IS_SET(buffer, GST_BUFFER_FLAG_DELTA_UNIT))
                throw std::runtime_error("first access unit is not a keyframe");
            origin = pts;
        } else if (pts <= previous) {
            throw std::runtime_error("encoded timestamps are not strictly increasing");
        }
        GstMapInfo map{};
        if (!gst_buffer_map(buffer, &map, GST_MAP_READ)) throw std::runtime_error("cannot map encoded buffer");
        auto header = record(picture, size, pts - origin);
        auto start = g_get_monotonic_time();
        auto deadline = start + 3 * G_TIME_SPAN_SECOND;
        gint64 wait = 0;
        try {
            link.write(header.data(), header.size(), deadline, &wait);
            link.write(map.data, map.size, deadline, &wait);
        } catch (...) {
            timing.socket_result(pts, start, g_get_monotonic_time(), wait, depth, pending_bytes(), false);
            gst_buffer_unmap(buffer, &map);
            throw;
        }
        timing.socket_result(pts, start, g_get_monotonic_time(), wait, depth, pending_bytes(), true);
        gst_buffer_unmap(buffer, &map);
        previous = pts;
        ++sent;
        bytes += size;
    }

    static GstFlowReturn sample(GstElement* sink, gpointer context) {
        guint64 buffers = 0;
        const bool reports_depth = g_object_class_find_property(G_OBJECT_GET_CLASS(sink), "current-level-buffers");
        if (reports_depth) g_object_get(sink, "current-level-buffers", &buffers, nullptr);
        GstSample* raw = nullptr;
        g_signal_emit_by_name(sink, "pull-sample", &raw);
        if (!raw) return GST_FLOW_EOS;
        std::unique_ptr<GstSample, decltype(&gst_sample_unref)> owned(raw, gst_sample_unref);
        try {
            static_cast<Sender*>(context)->write_picture(gst_sample_get_buffer(raw),
                                                        reports_depth ? static_cast<gint64>(buffers) : -1);
            return GST_FLOW_OK;
        } catch (const std::exception& error) {
            GST_ELEMENT_ERROR(sink, RESOURCE, WRITE, ("%s", error.what()), (nullptr));
            return GST_FLOW_ERROR;
        }
    }

public:
    std::uint64_t sent = 0, bytes = 0;
    Sender(GSocket* connection, StreamTiming& measurements)
        : link(connection, h264::interrupted), socket(connection), timing(measurements) {
        negotiate(link);
        std::cout << "Receiver accepted protocol=" << unsigned(version)
                  << " H.264 2000x1200@60" << std::endl;
    }
    void attach(h264::Pipeline& pipeline) {
        g_signal_connect(pipeline.find("transport").get(), "new-sample", G_CALLBACK(sample), this);
    }
    std::uint64_t finish() {
        auto header = record(end, 0, 0);
        link.write(header.data(), header.size(), g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND);
        Ack ack{};
        link.read(ack.data(), ack.size(), g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND);
        auto decoded = get(ack.data() + ack_magic.size(), 8);
        if (!std::equal(ack_magic.begin(), ack_magic.end(), ack.begin()) || !sent || decoded != sent)
            throw std::runtime_error("receiver acknowledgment did not match the sent frame count");
        return decoded;
    }
};
} // namespace video
