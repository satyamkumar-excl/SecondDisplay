#include "network_manager.hpp"

#include <csignal>
#include <iomanip>
#include <iostream>
#include <stdexcept>

namespace {
volatile std::sig_atomic_t stopping = 0;

void stop(int) { stopping = 1; }

void print(const char* event, const std::string& name, const tether::Interface& data) {
    std::cout << event << " interface=" << std::quoted(name)
              << " ip-interface=" << std::quoted(data.ip_interface)
              << " nm-state=" << data.state << " usb=" << std::quoted(data.usb.string());
    if (data.addresses.empty()) std::cout << " addresses=none";
    else
        for (const auto& address : data.addresses) std::cout << " address=" << address;
    std::cout << std::endl;
}
} // namespace

int main(int argc, char** argv) {
    constexpr auto usage = "usage: usb-tether-probe [--watch]";
    const bool watch = argc == 2 && std::string_view(argv[1]) == "--watch";
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::cout << usage << '\n';
        return 0;
    }
    if (argc != 1 && !watch) {
        std::cerr << usage << '\n';
        return 2;
    }

    std::signal(SIGINT, stop);
    std::signal(SIGTERM, stop);
    tether::NetworkManager network;
    tether::Snapshot previous;
    std::string last_error;
    bool initial = true;
    do {
        try {
            auto current = network.snapshot();
            if (initial) {
                if (current.empty()) std::cout << "No USB-backed NetworkManager interfaces" << std::endl;
                for (const auto& [name, data] : current) print("present", name, data);
                initial = false;
            } else {
                tether::report_changes(previous, current, [](auto change, const auto& name, const auto& data) {
                    constexpr const char* names[] = {"connected", "updated", "disconnected"};
                    print(names[static_cast<unsigned>(change)], name, data);
                });
            }
            previous = std::move(current);
            last_error.clear();
        } catch (const std::exception& error) {
            if (last_error != error.what()) std::cerr << "NetworkManager: " << error.what() << '\n';
            last_error = error.what();
            if (!watch) return 1;
        }
        if (watch)
            for (unsigned tick = 0; tick < 10 && !stopping; ++tick) g_usleep(100000);
    } while (watch && !stopping);
    return 0;
}
