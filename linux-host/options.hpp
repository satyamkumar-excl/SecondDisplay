#pragma once
#include <charconv>
#include <stdexcept>
#include <string_view>

struct Failure : std::runtime_error {
    int code;
    Failure(int c, const char* message) : std::runtime_error(message), code(c) {}
};
inline constexpr unsigned embedded_cursor_mode = 2;
inline constexpr bool supports_embedded_cursor(unsigned modes) {
    return (modes & embedded_cursor_mode) != 0;
}
enum class StreamQueue { automatic, low_latency, baseline };
inline constexpr std::string_view stream_queue_profile(StreamQueue mode, const char* diagnostic_profile = nullptr) {
    if (mode == StreamQueue::baseline) return "baseline";
    if (mode == StreamQueue::low_latency) return "leaky";
    return diagnostic_profile ? diagnostic_profile : "leaky";
}
struct Options {
    unsigned type;
    int seconds;
    bool request_mode;
    const char* output;
    const char* stream_interface;
    const char* stream_address;
    const char* stream_port;
    StreamQueue stream_queue;
    int lan_socket = -1;
    int tablet_cert = -1;
    int host_identity = -1;
};
inline constexpr auto usage = "usage: host-probe physical|virtual|virtual-default [--seconds 1..600]\n"
                           "       host-probe virtual-encode OUTPUT.h264 [--seconds 1..600]\n"
                           "       host-probe virtual-stream IFACE IP PORT [--seconds 1..600] [--baseline | --low-latency]\n"
                           "       host-probe virtual-stream-local PORT [--seconds 1..600] [--baseline | --low-latency]\n"
                           "Streaming supports --continuous instead of --seconds. Streaming defaults to the two-frame low-latency queue.";
inline Options parse(int argc, const char* const* argv) {
    if (argc < 2) throw Failure(2, usage);
    std::string_view mode(argv[1]);
    if (mode == "virtual-stream-lan") {
        if (argc != 5) throw Failure(2, usage);
        Options lan{4, 0, true, nullptr, nullptr, nullptr, nullptr, StreamQueue::low_latency};
        auto descriptor = [](std::string_view text) {
            int fd;
            auto end = text.data() + text.size();
            auto result = std::from_chars(text.data(), end, fd);
            if (result.ec != std::errc{} || result.ptr != end || fd < 3) throw Failure(2, usage);
            return fd;
        };
        lan.lan_socket = descriptor(argv[2]);
        lan.tablet_cert = descriptor(argv[3]);
        lan.host_identity = descriptor(argv[4]);
        return lan;
    }
    const bool encode = mode == "virtual-encode";
    const bool usb = mode == "virtual-stream";
    const bool local = mode == "virtual-stream-local";
    const int seconds_arg = usb ? 5 : (encode || local ? 3 : 2);
    if (argc < seconds_arg) throw Failure(2, usage);
    Options o{mode == "physical" ? 1u : 4u, 10, mode == "virtual" || encode || usb || local,
              encode ? argv[2] : nullptr, usb ? argv[2] : nullptr,
              usb ? argv[3] : (local ? "127.0.0.1" : nullptr),
              usb ? argv[4] : (local ? argv[2] : nullptr), StreamQueue::automatic};
    if (mode != "physical" && mode != "virtual" && mode != "virtual-default" && !encode && !usb && !local)
        throw Failure(2, usage);
    if (usb && !*o.stream_interface) throw Failure(2, usage);
    if (o.output && !*o.output) throw Failure(2, usage);
    bool duration_set = false;
    // Zero is the internal sentinel for an unlimited streaming session.
    for (int i = seconds_arg; i < argc; ++i) {
        const std::string_view flag(argv[i]);
        if ((flag == "--baseline" || flag == "--low-latency") && (usb || local) &&
            o.stream_queue == StreamQueue::automatic) {
            o.stream_queue = flag == "--baseline" ? StreamQueue::baseline : StreamQueue::low_latency;
            continue;
        }
        if (flag == "--continuous" && (usb || local) && !duration_set) {
            o.seconds = 0; duration_set = true; continue;
        }
        if (flag != "--seconds" || duration_set || i + 1 == argc) throw Failure(2, usage);
        std::string_view s(argv[++i]);
        auto [end, ec] = std::from_chars(s.data(), s.data()+s.size(), o.seconds);
        if (ec != std::errc{} ||
            end != s.data()+s.size() || o.seconds < 1 || o.seconds > 600) throw Failure(2, usage);
        duration_set = true;
    }
    return o;
}
inline void check_response(unsigned code) {
    if (code == 1) throw Failure(3, "portal request cancelled");
    if (code != 0) throw Failure(5, "portal rejected request");
}
