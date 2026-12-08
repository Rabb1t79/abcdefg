#pragma once
#include "topbot/types.hpp"
#include <array>
#include <chrono>

namespace topbot {

class Win32Input {
public:
    Win32Input() = default;
    ~Win32Input() { release_all(); }
    Win32Input(const Win32Input&) = delete;
    Win32Input& operator=(const Win32Input&) = delete;
    bool send(Action action, std::chrono::milliseconds hold = std::chrono::milliseconds{16});
    void release_all() noexcept;
private:
    // Track key-down state so every error/pause path can explicitly release keys.
    [[maybe_unused]] std::array<bool, 7> pressed_{};
};

} // namespace topbot
