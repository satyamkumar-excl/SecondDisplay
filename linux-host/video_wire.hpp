#pragma once

#include "receiver_dns.hpp"

#include <array>
#include <atomic>
#include <cstdint>

namespace video {
static_assert(std::atomic<bool>::is_always_lock_free);
using receiver::Object;
using Header = std::array<std::uint8_t, 16>;
using Ack = std::array<std::uint8_t, 12>;
constexpr std::uint8_t version = receiver::stream_version;
constexpr Header config{'S','D','S','P', 0,version, 7,208, 4,176, 0,60, 0,1, 0,0};
constexpr std::array<std::uint8_t, 4> ack_magic{'S','D','O','K'};
constexpr std::uint32_t picture = 1, end = 2, max_payload = 8 * 1024 * 1024;
enum class Status : std::uint16_t { accept, version, configuration, unavailable };

inline void put(std::uint8_t* bytes, unsigned width, std::uint64_t value) {
    for (unsigned i = width; i > 0; --i) {
        bytes[i - 1] = static_cast<std::uint8_t>(value);
        value >>= 8;
    }
}
inline std::uint64_t get(const std::uint8_t* bytes, unsigned width) {
    std::uint64_t value = 0;
    for (unsigned i = 0; i < width; ++i) value = (value << 8) | bytes[i];
    return value;
}
inline Header record(std::uint32_t type, std::uint32_t size, std::uint64_t pts) {
    Header header{};
    put(header.data(), 4, type);
    put(header.data() + 4, 4, size);
    put(header.data() + 8, 8, pts);
    return header;
}

class Link {
    GSocket* socket;
    const std::atomic<bool>& stopped;

    void wait(GIOCondition condition, gint64 deadline) {
        while (!stopped) {
            auto remaining = deadline - g_get_monotonic_time();
            if (remaining <= 0) throw std::runtime_error("TCP I/O deadline exceeded");
            GError* error = nullptr;
            if (g_socket_condition_timed_wait(socket, condition, std::min<gint64>(remaining, 100000),
                                              nullptr, &error)) return;
            if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT))
                throw tether::dbus_error(error);
            g_clear_error(&error);
        }
        throw std::runtime_error("interrupted");
    }

public:
    Link(GSocket* connection, const std::atomic<bool>& stop) : socket(connection), stopped(stop) {
        g_socket_set_blocking(socket, FALSE);
    }

    void connect(GSocketAddress* address) {
        GError* error = nullptr;
        if (g_socket_connect(socket, address, nullptr, &error)) return;
        if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_PENDING) &&
            !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK))
            throw tether::dbus_error(error);
        g_clear_error(&error);
        wait(G_IO_OUT, g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND);
        if (!g_socket_check_connect_result(socket, &error)) throw tether::dbus_error(error);
    }

    void write(const void* data, std::size_t size, gint64 deadline, gint64* wait_time = nullptr) {
        const auto* bytes = static_cast<const char*>(data);
        while (size) {
            if (stopped || g_get_monotonic_time() >= deadline)
                throw std::runtime_error("TCP send interrupted or timed out");
            GError* error = nullptr;
            auto written = g_socket_send(socket, bytes, size, nullptr, &error);
            if (written <= 0) {
                if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK))
                    throw tether::dbus_error(error);
                g_clear_error(&error);
                const auto start = wait_time ? g_get_monotonic_time() : 0;
                try {
                    wait(G_IO_OUT, deadline);
                } catch (...) {
                    if (wait_time) *wait_time += g_get_monotonic_time() - start;
                    throw;
                }
                if (wait_time) *wait_time += g_get_monotonic_time() - start;
                continue;
            }
            bytes += written;
            size -= written;
        }
    }

    void read(void* data, std::size_t size, gint64 deadline) {
        auto* bytes = static_cast<char*>(data);
        while (size) {
            if (stopped || g_get_monotonic_time() >= deadline)
                throw std::runtime_error("TCP receive interrupted or timed out");
            GError* error = nullptr;
            auto received = g_socket_receive(socket, bytes, size, nullptr, &error);
            if (received == 0) throw std::runtime_error("unexpected TCP EOF");
            if (received < 0) {
                if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK))
                    throw tether::dbus_error(error);
                g_clear_error(&error);
                wait(G_IO_IN, deadline);
                continue;
            }
            bytes += received;
            size -= received;
        }
    }
};

inline Ack handshake_reply(Status status) {
    Ack reply{'S','D','H','A', 0,version, 0,0, 0,0,0,0};
    put(reply.data() + 6, 2, static_cast<std::uint16_t>(status));
    return reply;
}

inline void reply_to_hello(Link& link, Status status) {
    auto reply = handshake_reply(status);
    link.write(reply.data(), reply.size(), g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND);
}

template<class Transport>
void negotiate(Transport& link, gint64 timeout = 3 * G_TIME_SPAN_SECOND) {
    link.write(config.data(), config.size(), g_get_monotonic_time() + timeout);
    Ack reply{};
    try {
        link.read(reply.data(), reply.size(), g_get_monotonic_time() + timeout);
    } catch (const std::exception& error) {
        throw std::runtime_error(std::string("receiver handshake: ") + error.what());
    }
    const auto status = get(reply.data() + 6, 2);
    if (status > static_cast<unsigned>(Status::unavailable) ||
        reply != handshake_reply(static_cast<Status>(status)))
        throw std::runtime_error("invalid receiver handshake response");
    switch (static_cast<Status>(status)) {
    case Status::accept: return;
    case Status::version: throw std::runtime_error("receiver rejected protocol version");
    case Status::configuration: throw std::runtime_error("receiver rejected stream configuration");
    case Status::unavailable: throw std::runtime_error("receiver decoder unavailable");
    }
}
} // namespace video
