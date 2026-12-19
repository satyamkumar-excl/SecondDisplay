#include "options.hpp"
#include <iostream>
int main() {
    if (supports_embedded_cursor(0) || supports_embedded_cursor(5) ||
        !supports_embedded_cursor(2) || !supports_embedded_cursor(7)) return 1;
    const char* a[] = {"probe", "physical", "--seconds", "600"};
    if (parse(2,a).type != 1 || parse(2,a).seconds != 10 || parse(2,a).request_mode) return 1;
    a[1] = "virtual";
    if (parse(4,a).type != 4 || parse(4,a).seconds != 600 || !parse(4,a).request_mode) return 1;
    a[1] = "virtual-default";
    if (parse(2,a).type != 4 || parse(2,a).request_mode) return 1;
    a[1] = "virtual";
    for (auto invalid : {"0","601","-2","2x",""}) {
        a[3] = invalid;
        try { parse(4,a); return 1; } catch (const Failure& e) { if(e.code!=2) return 1; }
    }
    a[1]="window";
    try { parse(2,a); return 1; } catch (const Failure& e) { if(e.code!=2) return 1; }
    const char* recording[] = {"probe", "virtual-encode", "test.h264", "--seconds", "20"};
    auto output = parse(5,recording);
    if (output.type != 4 || !output.request_mode || output.seconds != 20 ||
        std::string_view(output.output) != "test.h264" || parse(3,recording).seconds != 10) return 1;
    try { parse(2,recording); return 1; } catch(const Failure& e) { if(e.code!=2) return 1; }
    recording[2] = "";
    try { parse(3,recording); return 1; } catch(const Failure& e) { if(e.code!=2) return 1; }
    const char* stream[] = {"probe", "virtual-stream", "usb-test", "192.0.2.5", "47858", "--seconds", "12"};
    auto live = parse(7,stream);
    if (live.type != 4 || !live.request_mode || live.output || live.seconds != 12 ||
        std::string_view(live.stream_interface) != "usb-test" ||
        std::string_view(live.stream_address) != "192.0.2.5" ||
        std::string_view(live.stream_port) != "47858" ||
        stream_queue_profile(live.stream_queue) != "leaky") return 1;
    const char* local[] = {"probe", "virtual-stream-local", "47858"};
    auto loopback = parse(3,local);
    if (loopback.stream_interface || std::string_view(loopback.stream_address) != "127.0.0.1") return 1;
    const char* low[] = {"probe", "virtual-stream-local", "47858", "--low-latency", "--seconds", "12"};
    if (parse(6,low).stream_queue != StreamQueue::low_latency || parse(6,low).seconds != 12) return 1;
    const char* baseline[] = {"probe", "virtual-stream-local", "47858", "--baseline"};
    if (stream_queue_profile(parse(4,baseline).stream_queue, "leaky") != "baseline" ||
        stream_queue_profile(parse(6,low).stream_queue, "baseline") != "leaky") return 1;
    const char* conflict[] = {"probe", "virtual-stream-local", "47858", "--baseline", "--low-latency"};
    try { parse(5,conflict); return 1; } catch (const Failure& e) { if(e.code!=2) return 1; }
    const char* invalid_low[] = {"probe", "physical", "--low-latency"};
    try { parse(3,invalid_low); return 1; } catch (const Failure& e) { if(e.code!=2) return 1; }
    const char* duplicate_low[] = {"probe", "virtual-stream-local", "47858", "--low-latency", "--low-latency"};
    try { parse(5,duplicate_low); return 1; } catch (const Failure& e) { if(e.code!=2) return 1; }
    const char* continuous[] = {"probe", "virtual-stream-local", "47858", "--continuous"};
    if (parse(4,continuous).seconds != 0) return 1;
    const char* mixed[] = {"probe", "virtual-stream-local", "47858", "--continuous", "--seconds", "12"};
    try { parse(6,mixed); return 1; } catch(const Failure& e) { if(e.code!=2) return 1; }
    check_response(0);
    for (unsigned code : {1u,2u,99u}) {
        try { check_response(code); return 1; } catch(const Failure& e) {
            if(e.code != (code==1 ? 3 : 5)) return 1;
        }
    }
    std::cout << "Option and portal response checks passed\n";
}
