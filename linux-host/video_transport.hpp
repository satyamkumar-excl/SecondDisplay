#pragma once

#include "network_manager.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <sys/ioctl.h>

namespace video {
class Transport {
public:
    virtual ~Transport() = default;
    virtual void read(void* data, std::size_t size, gint64 deadline) = 0;
    virtual void write(const void* data, std::size_t size, gint64 deadline, gint64* wait_time = nullptr) = 0;
    virtual void check() const = 0;
    virtual int pending_bytes() const = 0;
};

// The socket and cancellation flag are owned by the caller.
class TcpTransport final : public Transport {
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
    TcpTransport(GSocket* connection, const std::atomic<bool>& stop) : socket(connection), stopped(stop) {
        g_socket_set_blocking(socket, FALSE);
    }

    void check() const override {
        constexpr auto incoming = static_cast<GIOCondition>(G_IO_IN | G_IO_HUP | G_IO_ERR);
        if (g_socket_condition_check(socket, incoming) & incoming)
            throw std::runtime_error("receiver disconnected or sent an early response");
    }

    int pending_bytes() const override {
        int bytes = 0;
        return ioctl(g_socket_get_fd(socket), TIOCOUTQ, &bytes) == 0 ? bytes : -1;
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

    void write(const void* data, std::size_t size, gint64 deadline, gint64* wait_time = nullptr) override {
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

    void read(void* data, std::size_t size, gint64 deadline) override {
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

} // namespace video
