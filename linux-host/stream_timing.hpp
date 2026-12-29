#pragma once

#include "h264.hpp"

#include <array>
#include <cstdlib>
#include <deque>
#include <iterator>
#include <mutex>
#include <sstream>

namespace video {
class StreamTiming {
    struct Duration {
        // 0.1 ms bins below 200 ms, then 1 ms bins up to 4 seconds.
        static constexpr std::size_t fine_bins = 2000;
        std::array<unsigned, 5801> bins{};
        unsigned count = 0;
        gint64 total = 0, maximum = 0;

        void add(gint64 us) {
            if (us < 0) return;
            const auto bin = us < 200000 ? us / 100 : fine_bins + (us - 200000) / 1000;
            ++bins[std::min<std::size_t>(bin, bins.size() - 1)];
            ++count;
            total += us;
            maximum = std::max(maximum, us);
        }

        void print(const char* name) const {
            std::cout << "  " << name << ": n=" << count;
            if (count) {
                unsigned seen = 0;
                std::size_t bin = 0;
                const auto rank = (95ull * count + 99) / 100;
                for (; bin < bins.size(); ++bin) {
                    seen += bins[bin];
                    if (seen >= rank) break;
                }
                const bool overflow = bin == bins.size() - 1;
                const auto bound = bin < fine_bins ? (bin + 1) / 10.0
                                                  : 200.0 + (bin - fine_bins) + !overflow;
                std::cout << " mean=" << total / (1000.0 * count)
                          << " p95" << (overflow ? ">=" : "<=") << bound
                          << " max=" << maximum / 1000.0 << " ms";
            }
            std::cout << '\n';
        }
    };

    struct Depth {
        std::uint64_t total = 0, count = 0, peak = 0;
        void add(std::uint64_t value) {
            total += value;
            ++count;
            peak = std::max(peak, value);
        }
        void print(const char* name) const {
            std::cout << "  " << name << ": n=" << count;
            if (count) std::cout << " mean=" << double(total) / count << " peak=" << peak;
            std::cout << '\n';
        }
    };

    struct Frame {
        gint64 capture = 0, queued = 0, dequeued = 0, submitted = 0, encoded = 0, parsed = 0;
        GstClockTime pts = GST_CLOCK_TIME_NONE;
    };

    std::mutex lock;
    h264::Object queue{nullptr, gst_object_unref};
    GstCaps* reference = gst_caps_new_empty_simple("timestamp/x-host-probe-monotonic");
    GstCaps* rate_reference = gst_caps_new_empty_simple("timestamp/x-host-probe-rate-input");
    std::deque<Frame> queued, submitted, awaiting_parser;
    Frame after_queue, output;
    Duration preparation, conversion, cadence_wait, queue_wait, after_queue_time, encode_time,
             capture_encode, parser_time, encode_send, dispatch, write_time, writable_wait,
             capture_sent, pts_gap, send_gap, fresh_gap;
    Depth raw_depth, encoder_pending, sink_depth, tcp_pending;
    std::atomic<unsigned> full_events{0};
    unsigned missing_capture = 0, unmatched = 0, blocked = 0, failed_writes = 0;
    unsigned raw_input_count = 0, raw_drop_count = 0, long_pts_gaps = 0, long_send_gaps = 0;
    unsigned fresh_sent = 0, repeated_sent = 0;
    GstClockTime previous_pts = GST_CLOCK_TIME_NONE;
    gint64 previous_send = 0;
    gint64 previous_capture = 0, previous_fresh_send = 0;
    const bool trace_enabled = std::getenv("SECOND_DISPLAY_TRACE") != nullptr;
    std::ostringstream trace;
    unsigned trace_count = 0;

    void flush_trace() {
        if (!trace_count) return;
        std::cout << trace.str() << std::flush;
        trace.str("");
        trace_count = 0;
    }

    static GstPadProbeReturn capture_probe(GstPad*, GstPadProbeInfo* info, gpointer data) {
        auto& timing = *static_cast<StreamTiming*>(data);
        const auto now = g_get_monotonic_time();
        auto* buffer = gst_buffer_make_writable(GST_PAD_PROBE_INFO_BUFFER(info));
        GST_PAD_PROBE_INFO_DATA(info) = buffer;
        gst_buffer_add_reference_timestamp_meta(buffer, timing.reference,
                                               now * GST_USECOND, GST_CLOCK_TIME_NONE);
        return GST_PAD_PROBE_OK;
    }

    template<void (StreamTiming::*Stage)(GstBuffer*, gint64)>
    static GstPadProbeReturn probe(GstPad*, GstPadProbeInfo* info, gpointer data) {
        auto& timing = *static_cast<StreamTiming*>(data);
        const auto now = g_get_monotonic_time();
        std::lock_guard<std::mutex> guard(timing.lock);
        (timing.*Stage)(GST_PAD_PROBE_INFO_BUFFER(info), now);
        return GST_PAD_PROBE_OK;
    }

    static GstPadProbeReturn rate_probe(GstPad*, GstPadProbeInfo* info, gpointer data) {
        auto& timing = *static_cast<StreamTiming*>(data);
        const auto now = g_get_monotonic_time();
        auto* buffer = gst_buffer_make_writable(GST_PAD_PROBE_INFO_BUFFER(info));
        GST_PAD_PROBE_INFO_DATA(info) = buffer;
        if (auto* meta = gst_buffer_get_reference_timestamp_meta(buffer, timing.reference)) {
            std::lock_guard<std::mutex> guard(timing.lock);
            timing.conversion.add(now - static_cast<gint64>(meta->timestamp / GST_USECOND));
        }
        gst_buffer_add_reference_timestamp_meta(buffer, timing.rate_reference,
                                               now * GST_USECOND, GST_CLOCK_TIME_NONE);
        return GST_PAD_PROBE_OK;
    }

    void sample_raw_depth() {
        guint buffers = 0;
        g_object_get(queue.get(), "current-level-buffers", &buffers, nullptr);
        raw_depth.add(buffers);
    }

    void enqueue(GstBuffer* buffer, gint64 now) {
        ++raw_input_count;
        auto* meta = gst_buffer_get_reference_timestamp_meta(buffer, reference);
        const gint64 capture = meta ? meta->timestamp / GST_USECOND : 0;
        if (capture) preparation.add(now - capture);
        else ++missing_capture;
        if (auto* rate = gst_buffer_get_reference_timestamp_meta(buffer, rate_reference))
            cadence_wait.add(now - static_cast<gint64>(rate->timestamp / GST_USECOND));
        sample_raw_depth();
        if (queued.size() == 16) {
            queued.pop_front();
            ++unmatched;
        }
        Frame frame;
        frame.capture = capture;
        frame.queued = now;
        frame.pts = GST_BUFFER_PTS(buffer);
        queued.push_back(frame);
    }

    void dequeue(GstBuffer* buffer, gint64 now) {
        sample_raw_depth();
        after_queue = {};
        const auto pts = GST_BUFFER_PTS(buffer);
        auto match = std::find_if(queued.begin(), queued.end(),
                                  [pts](const Frame& frame) { return frame.pts == pts; });
        if (match == queued.end()) ++unmatched;
        else {
            after_queue = *match;
            raw_drop_count += std::distance(queued.begin(), match);
            queued.erase(queued.begin(), std::next(match));
            queue_wait.add(now - after_queue.queued);
        }
        after_queue.dequeued = now;
    }

    void submit(GstBuffer*, gint64 now) {
        auto frame = after_queue;
        if (frame.dequeued) after_queue_time.add(now - frame.dequeued);
        after_queue = {};
        frame.submitted = now;
        // Bound diagnostic storage independently of the encoder's buffering.
        if (submitted.size() == 64) {
            submitted.pop_front();
            ++unmatched;
        }
        submitted.push_back(frame);
        encoder_pending.add(submitted.size());
    }

    void encoded(GstBuffer* buffer, gint64 now) {
        Frame frame;
        if (submitted.empty()) ++unmatched;
        else {
            frame = submitted.front();
            submitted.pop_front();
            encode_time.add(now - frame.submitted);
            if (frame.capture) capture_encode.add(now - frame.capture);
        }
        frame.encoded = now;
        frame.pts = GST_BUFFER_PTS(buffer);
        if (awaiting_parser.size() == 64) {
            awaiting_parser.pop_front();
            ++unmatched;
        }
        awaiting_parser.push_back(frame);
    }

    void parsed(GstBuffer* buffer, gint64 now) {
        output = {};
        const auto pts = GST_BUFFER_PTS(buffer);
        auto match = std::find_if(awaiting_parser.begin(), awaiting_parser.end(),
                                  [pts](const Frame& frame) { return frame.pts == pts; });
        if (match != awaiting_parser.end()) {
            output = *match;
            awaiting_parser.erase(match);
        } else ++unmatched;
        output.parsed = now;
        if (output.encoded) parser_time.add(now - output.encoded);
    }

    void attach_probe(h264::Pipeline& pipeline, const char* element, const char* pad_name,
                      GstPadProbeCallback callback) {
        auto owner = pipeline.find(element);
        h264::Object pad(GST_OBJECT(gst_element_get_static_pad(GST_ELEMENT(owner.get()), pad_name)),
                         gst_object_unref);
        gst_pad_add_probe(GST_PAD(pad.get()), GST_PAD_PROBE_TYPE_BUFFER, callback, this, nullptr);
    }

public:
    ~StreamTiming() {
        gst_caps_unref(rate_reference);
        gst_caps_unref(reference);
    }

    void attach(h264::Pipeline& pipeline) {
        if (trace_enabled)
            std::cout << "SD_HOST_COLUMNS pts_us bytes capture_us raw_in_us raw_out_us "
                         "encoder_in_us encoder_out_us parsed_us send_start_us send_end_us "
                         "socket_wait_us appsink_buffers tcp_outstanding_bytes raw_drops success\n" << std::flush;
        queue = pipeline.find("encode_queue");
        g_signal_connect(queue.get(), "overrun", G_CALLBACK(+[](GstElement*, gpointer data) {
            auto& timing = *static_cast<StreamTiming*>(data);
            ++timing.full_events;
        }), this);
        attach_probe(pipeline, "captured", "sink", capture_probe);
        attach_probe(pipeline, "rate", "sink", rate_probe);
        attach_probe(pipeline, "encode_queue", "sink", probe<&StreamTiming::enqueue>);
        attach_probe(pipeline, "encode_queue", "src", probe<&StreamTiming::dequeue>);
        attach_probe(pipeline, "encoder", "sink", probe<&StreamTiming::submit>);
        attach_probe(pipeline, "encoder", "src", probe<&StreamTiming::encoded>);
        attach_probe(pipeline, "encoded", "src", probe<&StreamTiming::parsed>);
    }

    void socket_result(GstClockTime pts, gint64 start, gint64 finish, gint64 wait, gint64 buffers,
                       int pending_bytes, bool success, GstClockTime wire_pts, std::size_t size) {
        std::lock_guard<std::mutex> guard(lock);
        if (trace_enabled) {
            trace << "SD_HOST " << wire_pts / GST_USECOND << ' ' << size << ' '
                  << output.capture << ' ' << output.queued << ' ' << output.dequeued << ' '
                  << output.submitted << ' ' << output.encoded << ' ' << output.parsed << ' '
                  << start << ' ' << finish << ' ' << wait << ' ' << buffers << ' ' << pending_bytes
                  << ' ' << raw_drop_count << ' ' << success << '\n';
            if (++trace_count == 24) flush_trace();
        }
        if (output.encoded) encode_send.add(start - output.encoded);
        if (output.parsed) dispatch.add(start - output.parsed);
        write_time.add(finish - start);
        writable_wait.add(wait);
        if (wait) ++blocked;
        if (!success) ++failed_writes;
        if (buffers >= 0) sink_depth.add(buffers);
        if (pending_bytes >= 0) tcp_pending.add(pending_bytes);
        if (success) {
            if (output.capture) {
                capture_sent.add(finish - output.capture);
                if (output.capture == previous_capture) ++repeated_sent;
                else {
                    ++fresh_sent;
                    if (previous_fresh_send) fresh_gap.add(finish - previous_fresh_send);
                    previous_fresh_send = finish;
                    previous_capture = output.capture;
                }
            }
            if (GST_CLOCK_TIME_IS_VALID(previous_pts)) {
                const auto gap = (pts - previous_pts) / GST_USECOND;
                pts_gap.add(gap);
                if (gap > 25000) ++long_pts_gaps;
            }
            if (previous_send) {
                const auto gap = finish - previous_send;
                send_gap.add(gap);
                if (gap > 25000) ++long_send_gaps;
            }
            previous_pts = pts;
            previous_send = finish;
        }
        output = {};
    }

    // Called only after the pipeline has stopped.
    unsigned raw_inputs() const { return raw_input_count; }
    unsigned raw_drops() const { return raw_drop_count; }

    void report() {
        flush_trace();
        std::cout << "Stream timing (host monotonic clock)\n";
        preparation.print("Capture arrival to queue input");
        conversion.print("Capture arrival to videorate input");
        cadence_wait.print("Videorate input to raw queue input");
        queue_wait.print("Raw queue residence");
        after_queue_time.print("Raw queue output to VA encoder input");
        encode_time.print("VA encoder input to output");
        capture_encode.print("Capture arrival to VA encoder output");
        parser_time.print("VA encoder output to parsed access unit");
        dispatch.print("Parsed access unit to socket write start");
        encode_send.print("VA encoder output to socket write start");
        write_time.print("Socket write duration");
        writable_wait.print("Socket wait for writable (includes zero-wait writes)");
        capture_sent.print("Capture arrival to completed socket write");
        pts_gap.print("Sent video PTS interval");
        send_gap.print("Completed socket write interval");
        fresh_gap.print("Socket interval between new capture buffers");
        raw_depth.print("Raw queue buffers sampled before enqueue and at encoder input");
        encoder_pending.print("VA encoder in-flight frames after submission");
        sink_depth.print("Appsink buffers before pull (includes current access unit)");
        tcp_pending.print("TCP bytes outstanding after write (includes unacknowledged)");
        std::cout << "  Raw queue input=" << raw_input_count << ", stale raw frames dropped=" << raw_drop_count
                  << ", fresh source frames sent=" << fresh_sent << ", repeated source frames sent=" << repeated_sent
                  << ", PTS gaps >25 ms=" << long_pts_gaps
                  << ", send gaps >25 ms=" << long_send_gaps << '\n';
        std::cout << "  Raw queue full events=" << full_events << ", socket blocked writes=" << blocked
                  << ", failed writes=" << failed_writes << ", missing capture stamps=" << missing_capture
                  << ", unmatched stages=" << unmatched << ", raw pending at stop=" << queued.size()
                  << ", encoder pending at stop=" << submitted.size()
                  << ", parser pending at stop=" << awaiting_parser.size() << '\n';
    }
};
} // namespace video
