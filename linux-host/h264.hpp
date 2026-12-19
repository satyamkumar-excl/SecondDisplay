#pragma once

#include <gst/gst.h>

#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>

#include <atomic>
#include <cerrno>
#include <charconv>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <memory>
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace h264 {
constexpr int fps = 60;
constexpr int bitrate_kbps = 20000;
constexpr auto raw_mode = "video/x-raw,width=2000,height=1200,framerate=60/1";
constexpr auto encode_queue = "queue max-size-buffers=8 max-size-bytes=0 max-size-time=0 leaky=no";
inline std::atomic<bool> interrupted{false};

inline void interrupt(int) { interrupted = 1; }

struct Stats {
    std::atomic<unsigned> frames{0};
    std::atomic<unsigned> corrupted{0};
    std::atomic<gint64> first{0};
};

inline void count_frame(GstElement*, GstBuffer* buffer, gpointer data) {
    auto& stats = *static_cast<Stats*>(data);
    if (++stats.frames == 1) stats.first = g_get_monotonic_time();
    if (GST_BUFFER_FLAG_IS_SET(buffer, GST_BUFFER_FLAG_CORRUPTED))
        ++stats.corrupted;
}

using Object = std::unique_ptr<GstObject, decltype(&gst_object_unref)>;

class Pipeline {
    Object pipeline{nullptr, gst_object_unref};

public:
    explicit Pipeline(const std::string& description) {
        GError* error = nullptr;
        auto* element = gst_parse_launch(description.c_str(), &error);
        pipeline.reset(element ? GST_OBJECT(element) : nullptr);
        if (error) {
            std::string message = error->message;
            g_error_free(error);
            throw std::runtime_error(message);
        }
        if (!element) throw std::runtime_error("could not create pipeline");
    }

    ~Pipeline() { gst_element_set_state(GST_ELEMENT(pipeline.get()), GST_STATE_NULL); }

    GstElement* element() const { return GST_ELEMENT(pipeline.get()); }

    Object find(const char* name) {
        return Object(GST_OBJECT(gst_bin_get_by_name(GST_BIN(pipeline.get()), name)), gst_object_unref);
    }

    void count(const char* name, Stats& stats) {
        auto element = find(name);
        g_signal_connect(element.get(), "handoff", G_CALLBACK(count_frame), &stats);
    }

    double run(const char* phase, unsigned expected, const std::function<void(GstElement*)>& tick = {}) {
        auto* element = GST_ELEMENT(pipeline.get());
        Object bus(GST_OBJECT(gst_element_get_bus(element)), gst_object_unref);
        const auto start = g_get_monotonic_time();
        const auto deadline = start + (120 + expected / 10) * G_TIME_SPAN_SECOND;
        const bool started = gst_element_set_state(element, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE;
        for (;;) {
            if (interrupted) throw std::runtime_error("interrupted");
            if (tick) tick(element);
            if (expected && g_get_monotonic_time() >= deadline)
                throw std::runtime_error(std::string(phase) + " timed out");
            auto* message = gst_bus_timed_pop_filtered(GST_BUS(bus.get()), started ? 100 * GST_MSECOND : 0,
                static_cast<GstMessageType>(GST_MESSAGE_EOS | GST_MESSAGE_ERROR | GST_MESSAGE_WARNING));
            if (!message) {
                if (!started) throw std::runtime_error(std::string(phase) + " failed to start");
                continue;
            }
            auto type = GST_MESSAGE_TYPE(message);
            if (type == GST_MESSAGE_EOS) {
                gst_message_unref(message);
                return (g_get_monotonic_time() - start) / double(G_TIME_SPAN_SECOND);
            }
            GError* error = nullptr;
            gchar* debug = nullptr;
            if (type == GST_MESSAGE_ERROR)
                gst_message_parse_error(message, &error, &debug);
            else
                gst_message_parse_warning(message, &error, &debug);
            std::cerr << phase << (type == GST_MESSAGE_ERROR ? " error" : " warning")
                      << " [" << GST_OBJECT_NAME(GST_MESSAGE_SRC(message)) << "] "
                      << error->message << '\n';
            if (debug) std::cerr << debug << '\n';
            g_clear_error(&error);
            g_free(debug);
            gst_message_unref(message);
            if (type == GST_MESSAGE_ERROR)
                throw std::runtime_error(std::string(phase) + " pipeline failed");
        }
    }
};

class Output {
    std::string destination;
    std::string temporary;

public:
    int fd;
    explicit Output(const char* path) : destination(path), temporary(destination + ".part.XXXXXX") {
        fd = g_mkstemp_full(temporary.data(), O_RDWR | O_CLOEXEC, 0600);
        if (fd < 0) throw std::runtime_error("create temporary output: " + std::string(std::strerror(errno)));
    }

    ~Output() {
        if (close(fd) != 0) std::cerr << "Could not close temporary output\n";
        if (unlink(temporary.c_str()) == 0)
            std::cout << "Cleanup: removed temporary output\n";
        else
            std::cerr << "Cleanup error: " << temporary << ": " << std::strerror(errno) << '\n';
    }

    const char* path() const { return temporary.c_str(); }

    void publish() {
        if (fsync(fd) != 0 || link(temporary.c_str(), destination.c_str()) != 0)
            throw std::runtime_error("publish output: " + std::string(std::strerror(errno)));
    }
};

struct Counts {
    Stats input, encoded, decoded;

    void report() const {
        std::cout << "Frames: input=" << input.frames << " encoded AUs=" << encoded.frames
                  << " decoded=" << decoded.frames << '\n'
                  << "Corrupt flags: input=" << input.corrupted << " encoded=" << encoded.corrupted
                  << " decoded=" << decoded.corrupted << '\n';
    }
};

inline const std::string va_encoder =
    "vah264enc name=encoder rate-control=cbr bitrate=" + std::to_string(bitrate_kbps);
inline const std::string va_encode = std::string(encode_queue) + " name=encode_queue ! " + va_encoder;
constexpr auto au_caps = "video/x-h264,stream-format=byte-stream,alignment=au";
inline const std::string encode_tail = va_encode + " ! h264parse ! " + au_caps +
    " ! identity name=encoded ! fdsink name=output sync=false";

inline void configure_encoder(Pipeline& pipeline, Counts& counts) {
    auto encoder = pipeline.find("encoder");
    auto* factory = gst_element_get_factory(GST_ELEMENT(encoder.get()));
    auto* name = gst_element_factory_get_longname(factory);
    gchar* device = nullptr;
    g_object_get(encoder.get(), "device-path", &device, nullptr);
    std::unique_ptr<gchar, decltype(&g_free)> device_path(device, g_free);
    std::cout << "Encoder: vah264enc (" << name << "), DRM device "
              << (device ? device : "unknown") << std::endl;
    if (!device || std::string_view(name).find("AMD Radeon 780M") == std::string_view::npos)
        throw std::runtime_error("vah264enc must resolve to the AMD Radeon 780M DRM device");
    pipeline.count("input", counts.input);
    pipeline.count("encoded", counts.encoded);
}

inline void encode(Output& output, unsigned expected, Counts& counts) {
    std::cout << "Encode queue: " << encode_queue << std::endl;
    Pipeline pipeline(std::string("videotestsrc name=source pattern=ball is-live=false ! ")
        + raw_mode + ",format=NV12 ! identity name=input ! " + encode_tail);
    configure_encoder(pipeline, counts);
    g_object_set(pipeline.find("output").get(), "fd", output.fd, nullptr);
    g_object_set(pipeline.find("source").get(), "num-buffers", static_cast<int>(expected), nullptr);
    const auto elapsed = pipeline.run("Encode", expected);
    struct stat info {};
    if (fstat(output.fd, &info) != 0 || info.st_size <= 0)
        throw std::runtime_error("could not measure encoded file or file is empty");
    std::cout << std::fixed << std::setprecision(2)
              << "Encode wall time: " << elapsed << " s, "
              << counts.encoded.frames / elapsed << " fps end-to-end\n"
              << "Output: " << info.st_size << " bytes, "
              << info.st_size * 8.0 * fps / expected / 1000000 << " Mbps over source duration\n";
}

inline void decode(Output& output, unsigned expected, Counts& counts) {
    Pipeline pipeline(std::string("filesrc name=input ! h264parse ! "
        "avdec_h264 max-errors=0 output-corrupt=false discard-corrupted-frames=true ! ")
        + raw_mode + " ! identity name=decoded ! fakesink sync=false");
    g_object_set(pipeline.find("input").get(), "location", output.path(), nullptr);
    pipeline.count("decoded", counts.decoded);
    const auto elapsed = pipeline.run("Decode", expected);
    std::cout << "Decode wall time: " << elapsed << " s, "
              << counts.decoded.frames / elapsed << " fps (avdec_h264)\n";
}
} // namespace h264

