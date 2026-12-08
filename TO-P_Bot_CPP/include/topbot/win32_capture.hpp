#pragma once
#include "topbot/vision.hpp"
#include <string>

namespace topbot {

class Win32WindowCapture {
public:
    explicit Win32WindowCapture(std::wstring title_token = L"tetris");
    bool locate(std::string* error = nullptr);
    bool bring_to_front(std::string* error = nullptr);
    bool is_foreground() const noexcept;
    bool capture(Frame& frame, std::string* error = nullptr);
    bool valid() const noexcept { return window_ != nullptr; }
    void* native_handle() const noexcept { return window_; }
private:
    std::wstring title_token_;
    void* window_{nullptr};
    [[maybe_unused]] std::uint64_t sequence_{0};
};

} // namespace topbot
