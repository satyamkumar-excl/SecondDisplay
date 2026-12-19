#pragma once

#include "video_wire.hpp"
#include "h264.hpp"

namespace video {
inline bool initial_access_unit(const std::uint8_t* data, std::size_t size) {
    bool sps = false, pps = false;
    for (std::size_t i = 2; i + 1 < size; ++i) {
        if (data[i - 2] || data[i - 1] || data[i] != 1) continue;
        switch (data[i + 1] & 31) {
        case 7: sps = true; break;
        case 8: pps = true; break;
        case 5: return sps && pps;
        }
    }
    return false;
}

inline void check_decoder(GstBus* bus, bool draining = false, const std::atomic<bool>* stopped = nullptr) {
    auto deadline = g_get_monotonic_time() + 8 * G_TIME_SPAN_SECOND;
    do {
        if (stopped && *stopped) throw std::runtime_error("interrupted");
        auto* message = gst_bus_timed_pop_filtered(bus, draining ? 50 * GST_MSECOND : 0,
            static_cast<GstMessageType>(GST_MESSAGE_ERROR | GST_MESSAGE_EOS));
        if (message) {
            auto type = GST_MESSAGE_TYPE(message);
            GError* error = nullptr;
            if (type == GST_MESSAGE_ERROR) gst_message_parse_error(message, &error, nullptr);
            gst_message_unref(message);
            if (error) throw tether::dbus_error(error);
            if (!draining) throw std::runtime_error("unexpected decoder EOS");
            return;
        }
    } while (draining && g_get_monotonic_time() < deadline);
    if (draining) throw std::runtime_error("decoder drain timed out");
}

inline void receive_video(GSocket* socket, const std::atomic<bool>& stopped) {
    Link link(socket, stopped);
    Header header{};
    link.read(header.data(), header.size(), g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND);
    if (header != config) {
        const bool has_magic = std::equal(config.begin(), config.begin() + 4, header.begin());
        const bool wrong_version = get(header.data() + 4, 2) != version;
        if (has_magic) reply_to_hello(link, wrong_version ? Status::version : Status::configuration);
        throw std::runtime_error("unsupported TCP video configuration");
    }
    h264::Stats decoded;
    std::unique_ptr<h264::Pipeline> decoder;
    h264::Object source(nullptr, gst_object_unref), bus(nullptr, gst_object_unref);
    try {
        decoder = std::make_unique<h264::Pipeline>(std::string(
            "appsrc name=network format=time max-buffers=8 max-bytes=0 block=false ! ") +
            h264::au_caps + ",width=2000,height=1200,framerate=60/1 ! h264parse ! "
            "avdec_h264 max-errors=0 output-corrupt=false discard-corrupted-frames=true ! " +
            h264::raw_mode + " ! identity name=decoded ! fakesink sync=false enable-last-sample=false");
        source = decoder->find("network");
        auto* caps = gst_caps_from_string(
            "video/x-h264,stream-format=byte-stream,alignment=au,width=2000,height=1200,framerate=60/1");
        g_object_set(source.get(), "caps", caps, nullptr);
        gst_caps_unref(caps);
        decoder->count("decoded", decoded);
        bus.reset(GST_OBJECT(gst_element_get_bus(decoder->element())));
        if (gst_element_set_state(decoder->element(), GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
            throw std::runtime_error("could not start receiver decoder");
        check_decoder(GST_BUS(bus.get()));
    } catch (...) {
        reply_to_hello(link, Status::unavailable);
        throw;
    }
    reply_to_hello(link, Status::accept);
    std::cout << "Accepted protocol=" << unsigned(version)
              << ", 2000x1200@60, decoder input limit=8 access units" << std::endl;
    std::uint64_t received = 0, previous = 0, bytes = 0;
    const auto session_deadline = g_get_monotonic_time() + 640 * G_TIME_SPAN_SECOND;
    try {
        for (;;) {
            link.read(header.data(), 1, session_deadline);
            const auto deadline = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
            link.read(header.data() + 1, header.size() - 1, deadline);
            auto type = get(header.data(), 4);
            auto size = get(header.data() + 4, 4);
            auto pts = get(header.data() + 8, 8);
            if (type == end && !size && !pts && received) break;
            if (type != picture || !size || size > max_payload || (received ? pts <= previous : pts != 0) ||
                pts >= GST_CLOCK_TIME_NONE - GST_SECOND)
                throw std::runtime_error("invalid TCP video record");
            std::unique_ptr<GstBuffer, decltype(&gst_buffer_unref)> buffer(
                gst_buffer_new_allocate(nullptr, size, nullptr), gst_buffer_unref);
            GstMapInfo map{};
            if (!buffer || !gst_buffer_map(buffer.get(), &map, GST_MAP_WRITE))
                throw std::runtime_error("could not allocate an access unit");
            try {
                link.read(map.data, map.size, deadline);
                if (!received && !initial_access_unit(map.data, map.size))
                    throw std::runtime_error("first access unit lacks SPS, PPS, or IDR");
            } catch (...) {
                gst_buffer_unmap(buffer.get(), &map);
                throw;
            }
            gst_buffer_unmap(buffer.get(), &map);
            GST_BUFFER_PTS(buffer.get()) = pts;
            GST_BUFFER_DTS(buffer.get()) = pts;
            GST_BUFFER_DURATION(buffer.get()) = GST_SECOND / 60;
            auto enqueue_deadline = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
            for (;;) {
                check_decoder(GST_BUS(bus.get()));
                guint64 queued = 0;
                g_object_get(source.get(), "current-level-buffers", &queued, nullptr);
                if (queued < 8) break;
                if (stopped || g_get_monotonic_time() >= enqueue_deadline)
                    throw std::runtime_error("decoder input queue stalled");
                g_usleep(1000);
            }
            GstFlowReturn flow;
            g_signal_emit_by_name(source.get(), "push-buffer", buffer.get(), &flow);
            if (flow != GST_FLOW_OK) throw std::runtime_error("decoder rejected the access unit");
            previous = pts;
            bytes += size;
            ++received;
        }
        GstFlowReturn flow;
        g_signal_emit_by_name(source.get(), "end-of-stream", &flow);
        if (flow != GST_FLOW_OK) throw std::runtime_error("decoder rejected EOS");
        check_decoder(GST_BUS(bus.get()), true, &stopped);
        if (received != decoded.frames || decoded.corrupted)
            throw std::runtime_error("decoded frame count or corruption check failed");
        Ack ack{};
        std::copy(ack_magic.begin(), ack_magic.end(), ack.begin());
        put(ack.data() + ack_magic.size(), 8, decoded.frames);
        link.write(ack.data(), ack.size(), g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND);
        std::cout << "PASS: received=" << received << " decoded=" << decoded.frames
                  << " corrupt=" << decoded.corrupted << " bytes=" << bytes << std::endl;
    } catch (...) {
        gst_element_set_state(decoder->element(), GST_STATE_NULL);
        std::cout << "Aborted: received=" << received << " decoded=" << decoded.frames
                  << " corrupt=" << decoded.corrupted << std::endl;
        throw;
    }
}
} // namespace video
