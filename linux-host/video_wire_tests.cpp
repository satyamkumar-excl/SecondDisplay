#include "video_receive.hpp"

#include <iostream>
#include <cstring>

namespace {
void handshake(const video::Ack* response, bool eof, const char* error_text) {
    struct Transport {
        const video::Ack* response;
        bool eof;
        unsigned writes = 0;
        void write(const void* data, std::size_t size, gint64) {
            if (++writes != 1 || size != video::config.size() ||
                std::memcmp(data, video::config.data(), size))
                throw std::runtime_error("invalid hello or unexpected pre-stream data");
        }
        void read(void* data, std::size_t size, gint64) {
            if (writes != 1 || size != video::Ack{}.size())
                throw std::runtime_error("invalid handshake sequence");
            if (eof) throw std::runtime_error("unexpected TCP EOF");
            if (!response) throw std::runtime_error("TCP I/O deadline exceeded");
            std::memcpy(data, response->data(), size);
        }
    } link{response, eof};
    bool accepted = false;
    try {
        video::negotiate(link);
        accepted = true;
    } catch (const std::exception& error) {
        if (!error_text || std::string_view(error.what()).find(error_text) == std::string_view::npos) throw;
        std::cout << error.what() << '\n';
    }
    if (accepted == bool(error_text)) throw std::runtime_error("unexpected handshake result");

}
}

int main() {
    const auto header = video::record(video::picture, 0x010203, 0x0102030405060708ULL);
    constexpr video::Header expected{0,0,0,1, 0,1,2,3, 1,2,3,4,5,6,7,8};
    if (header != expected || video::get(header.data() + 4, 4) != 0x010203 ||
        video::get(header.data() + 8, 8) != 0x0102030405060708ULL ||
        video::get(video::config.data() + 4, 2) != 2 ||
        video::get(video::config.data() + 6, 2) != 2000 ||
        video::get(video::config.data() + 8, 2) != 1200 ||
        video::get(video::config.data() + 10, 2) != 60)
        return 1;
    constexpr std::uint8_t access_unit[]{0,0,0,1,0x67,0xff, 0,0,1,0x68,0xff, 0,0,1,0x65};
    constexpr std::uint8_t no_pps[]{0,0,1,0x67,0xff, 0,0,1,0x65};
    if (!video::initial_access_unit(access_unit, sizeof access_unit) ||
        video::initial_access_unit(no_pps, sizeof no_pps) ||
        video::initial_access_unit(access_unit, sizeof access_unit - 1))
        return 1;
    const auto accept = video::handshake_reply(video::Status::accept);
    const auto reject = video::handshake_reply(video::Status::configuration);
    auto invalid = accept;
    invalid.back() = 1;
    try {
        handshake(&accept, false, nullptr);
        handshake(&reject, false, "rejected stream configuration");
        handshake(&invalid, false, "invalid receiver handshake response");
        handshake(nullptr, false, "deadline exceeded");
        handshake(nullptr, true, "unexpected TCP EOF");
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cout << "v2 header, Annex B, acceptance, rejection, malformed reply, timeout and disconnect passed\n";
}
