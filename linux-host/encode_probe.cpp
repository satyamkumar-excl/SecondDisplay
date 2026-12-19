#include "h264.hpp"

using namespace h264;

int main(int argc, char** argv) {
    constexpr auto usage = "usage: va-h264-probe OUTPUT.h264 [SECONDS (1..120)]";
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::cout << usage << '\n';
        return 0;
    }
    unsigned seconds = 10;
    if (argc == 3) {
        std::string_view value(argv[2]);
        auto result = std::from_chars(value.data(), value.data() + value.size(), seconds);
        if (result.ec != std::errc{} || result.ptr != value.data() + value.size()) seconds = 0;
    }
    if ((argc != 2 && argc != 3) || !*argv[1] || seconds < 1 || seconds > 120) {
        std::cerr << usage << '\n';
        return 2;
    }
    struct sigaction action {};
    action.sa_handler = interrupt;
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, nullptr);
    sigaction(SIGTERM, &action, nullptr);
    gst_init(nullptr, nullptr);
    Counts counts;
    try {
        const unsigned expected = seconds * fps;
        std::cout << "Target: NV12 2000x1200@60, 20000 kbps CBR, " << expected << " frames\n";
        Output output(argv[1]);
        encode(output, expected, counts);
        decode(output, expected, counts);
        if (counts.input.frames != expected || counts.encoded.frames != expected ||
            counts.decoded.frames != expected || counts.input.corrupted ||
            counts.encoded.corrupted || counts.decoded.corrupted)
            throw std::runtime_error("frame count or corruption check failed");
        if (interrupted) throw std::runtime_error("interrupted");
        output.publish();
        counts.report();
        std::cout << "PASS: verified 2000x1200@60 H.264 saved to " << argv[1] << '\n';
        return 0;
    } catch (const std::exception& error) {
        counts.report();
        std::cerr << "FAIL: " << error.what() << '\n';
        return interrupted ? 130 : 1;
    }
}
