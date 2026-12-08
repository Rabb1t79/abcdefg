#include "topbot/live_runtime.hpp"
#include "topbot/types.hpp"
#include <algorithm>
#include <iostream>
#include <exception>

int main(int argc, char** argv) {
    topbot::LiveConfig config;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--hold" && i + 1 < argc) {
            const std::string value = argv[++i];
            if (value.size() != 1 || !topbot::piece_from_char(value.front())) {
                std::cerr << "--hold expects one of I/J/L/O/S/T/Z\n";
                return 2;
            }
            config.initial_hold = value.front();
        } else if (arg == "--depth" && i + 1 < argc) {
            config.search_depth = std::max(1, std::stoi(argv[++i]));
        } else if (arg == "--beam" && i + 1 < argc) {
            config.beam_width = std::max(1, std::stoi(argv[++i]));
        } else if (arg == "--help") {
            std::cout << "topbot_live [--hold I/J/L/O/S/T/Z] [--depth N] [--beam N]\n";
            return 0;
        } else {
            std::cerr << "Unknown argument: " << arg << "\n";
            return 2;
        }
    }
    try {
        return topbot::run_live_bot(config);
    } catch (const std::exception& ex) {
        std::cerr << "Fatal runtime exception: " << ex.what() << "\n";
        return 3;
    } catch (...) {
        std::cerr << "Fatal runtime exception: unknown error\n";
        return 3;
    }
}
