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

inline Ack handshake_reply(Status status) {
    Ack reply{'S','D','H','A', 0,version, 0,0, 0,0,0,0};
    put(reply.data() + 6, 2, static_cast<std::uint16_t>(status));
    return reply;
}

template<class Transport>
void reply_to_hello(Transport& link, Status status) {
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
