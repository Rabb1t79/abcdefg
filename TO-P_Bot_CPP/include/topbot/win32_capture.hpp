#pragma once
#include "topbot/vision.hpp"
#include <string>

namespace topbot {

class Win32WindowCapture {
public:
    explicit Win32WindowCapture(std::wstring title_token = L"tetris");
    ~Win32WindowCapture();
    Win32WindowCapture(const Win32WindowCapture&) = delete;
    Win32WindowCapture& operator=(const Win32WindowCapture&) = delete;
    bool locate(std::string* error = nullptr);
    bool bring_to_front(std::string* error = nullptr);
    bool is_foreground() const noexcept;
    bool capture(Frame& frame, std::string* error = nullptr);
    bool valid() const noexcept { return window_ != nullptr; }
    void* native_handle() const noexcept { return window_; }
private:
    std::wstring title_token_;
    void* window_{nullptr};
    void* screen_dc_{nullptr};
    void* memory_dc_{nullptr};
    void* bitmap_{nullptr};
    void* previous_bitmap_{nullptr};
    void* bits_{nullptr};
    int capture_width_{0};
    int capture_height_{0};
    [[maybe_unused]] std::uint64_t sequence_{0};
    void release_capture_resources() noexcept;
};

} // namespace topbot
