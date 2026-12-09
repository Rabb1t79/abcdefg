#include "topbot/win32_capture.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <algorithm>
#include <chrono>
#include <cwctype>
#include <utility>
#include <vector>

namespace topbot {
namespace {

std::wstring lower_copy(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return value;
}

struct FindContext {
    std::wstring token;
    HWND found{};
};

BOOL CALLBACK enum_windows_proc(HWND hwnd, LPARAM param) {
    auto* context = reinterpret_cast<FindContext*>(param);
    if (!context || !IsWindowVisible(hwnd)) return TRUE;
    const int length = GetWindowTextLengthW(hwnd);
    if (length <= 0) return TRUE;
    std::wstring title(static_cast<std::size_t>(length) + 1u, L'\0');
    const int copied = GetWindowTextW(hwnd, title.data(), length + 1);
    if (copied <= 0) return TRUE;
    title.resize(static_cast<std::size_t>(copied));
    if (lower_copy(title).find(context->token) != std::wstring::npos) {
        context->found = hwnd;
        return FALSE;
    }
    return TRUE;
}

std::uint64_t steady_ms() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

} // namespace

Win32WindowCapture::Win32WindowCapture(std::wstring title_token)
    : title_token_(lower_copy(std::move(title_token))) {}

Win32WindowCapture::~Win32WindowCapture() {
    release_capture_resources();
}

void Win32WindowCapture::release_capture_resources() noexcept {
    if (memory_dc_ && previous_bitmap_)
        SelectObject(static_cast<HDC>(memory_dc_), static_cast<HGDIOBJ>(previous_bitmap_));
    if (bitmap_) DeleteObject(static_cast<HBITMAP>(bitmap_));
    if (memory_dc_) DeleteDC(static_cast<HDC>(memory_dc_));
    if (screen_dc_) ReleaseDC(nullptr, static_cast<HDC>(screen_dc_));
    screen_dc_ = nullptr;
    memory_dc_ = nullptr;
    bitmap_ = nullptr;
    previous_bitmap_ = nullptr;
    bits_ = nullptr;
    capture_width_ = 0;
    capture_height_ = 0;
}

bool Win32WindowCapture::locate(std::string* error) {
    FindContext context{title_token_, nullptr};
    EnumWindows(enum_windows_proc, reinterpret_cast<LPARAM>(&context));
    window_ = context.found;
    if (!window_ && error) *error = "No visible window title contains 'tetris'. Open the TO-P game first.";
    return window_ != nullptr;
}

bool Win32WindowCapture::bring_to_front(std::string* error) {
    if (!window_ || !IsWindow(static_cast<HWND>(window_))) {
        if (error) *error = "Game window handle is invalid.";
        return false;
    }
    if (IsIconic(static_cast<HWND>(window_))) ShowWindow(static_cast<HWND>(window_), SW_RESTORE);
    SetForegroundWindow(static_cast<HWND>(window_));
    if (!is_foreground()) {
        if (error) *error = "Windows refused foreground activation. Click the TO-P game window once, then retry.";
        return false;
    }
    return true;
}

bool Win32WindowCapture::is_foreground() const noexcept {
    return window_ && GetForegroundWindow() == static_cast<HWND>(window_);
}

bool Win32WindowCapture::capture(Frame& frame, std::string* error) {
    if (!window_ || !IsWindow(static_cast<HWND>(window_))) {
        if (error) *error = "Game window is not available.";
        return false;
    }
    const HWND hwnd = static_cast<HWND>(window_);
    if (IsIconic(hwnd)) {
        if (error) *error = "Game window is minimized.";
        return false;
    }
    RECT client{};
    POINT origin{0, 0};
    if (!GetClientRect(hwnd, &client) || !ClientToScreen(hwnd, &origin)) {
        if (error) *error = "GetClientRect/ClientToScreen failed.";
        return false;
    }
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    if (width < 80 || height < 160 || origin.x < -32000 || origin.y < -32000) {
        if (error) *error = "Game client area has an invalid size or minimized coordinates.";
        return false;
    }

    // Keep the GDI DC and top-down DIB alive across frames to reduce
    // per-verification allocation latency and jitter.
    if (!screen_dc_) {
        screen_dc_ = GetDC(nullptr);
        if (!screen_dc_) {
            if (error) *error = "GetDC(screen) failed.";
            return false;
        }
    }
    if (!memory_dc_) {
        memory_dc_ = CreateCompatibleDC(static_cast<HDC>(screen_dc_));
        if (!memory_dc_) {
            if (error) *error = "CreateCompatibleDC failed.";
            return false;
        }
    }
    if (!bitmap_ || capture_width_ != width || capture_height_ != height) {
        if (bitmap_) {
            if (previous_bitmap_)
                SelectObject(static_cast<HDC>(memory_dc_), static_cast<HGDIOBJ>(previous_bitmap_));
            DeleteObject(static_cast<HBITMAP>(bitmap_));
            bitmap_ = nullptr;
            previous_bitmap_ = nullptr;
            bits_ = nullptr;
        }
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* dib_bits = nullptr;
        const HBITMAP dib = CreateDIBSection(static_cast<HDC>(screen_dc_), &info,
                                              DIB_RGB_COLORS, &dib_bits, nullptr, 0);
        if (!dib || !dib_bits) {
            if (dib) DeleteObject(dib);
            if (error) *error = "CreateDIBSection failed.";
            return false;
        }
        const HGDIOBJ old = SelectObject(static_cast<HDC>(memory_dc_), dib);
        if (!old || old == HGDI_ERROR) {
            DeleteObject(dib);
            if (error) *error = "SelectObject(DIB) failed.";
            return false;
        }
        bitmap_ = dib;
        previous_bitmap_ = old;
        bits_ = dib_bits;
        capture_width_ = width;
        capture_height_ = height;
    }

    if (!BitBlt(static_cast<HDC>(memory_dc_), 0, 0, width, height,
                static_cast<HDC>(screen_dc_), origin.x, origin.y, SRCCOPY | CAPTUREBLT)) {
        if (error) *error = "BitBlt screen capture failed. Keep the game visible and in front.";
        return false;
    }

    const auto* bgra = static_cast<const std::uint8_t*>(bits_);
    frame.width = width;
    frame.height = height;
    frame.pixels.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3u);
    const std::size_t pixel_count = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    for (std::size_t i = 0, j = 0; i < pixel_count; ++i, j += 4u) {
        frame.pixels[i * 3u] = bgra[j + 2u];
        frame.pixels[i * 3u + 1u] = bgra[j + 1u];
        frame.pixels[i * 3u + 2u] = bgra[j];
    }
    frame.sequence = ++sequence_;
    frame.captured_at_ms = steady_ms();

    return true;
}

} // namespace topbot
#else
namespace topbot {
Win32WindowCapture::Win32WindowCapture(std::wstring title_token) : title_token_(std::move(title_token)) {}
Win32WindowCapture::~Win32WindowCapture() = default;
void Win32WindowCapture::release_capture_resources() noexcept {}
bool Win32WindowCapture::locate(std::string* error) { if (error) *error = "Win32 capture is only available on Windows."; return false; }
bool Win32WindowCapture::bring_to_front(std::string* error) { if (error) *error = "Win32 capture is only available on Windows."; return false; }
bool Win32WindowCapture::is_foreground() const noexcept { return false; }
bool Win32WindowCapture::capture(Frame&, std::string* error) { if (error) *error = "Win32 capture is only available on Windows."; return false; }
}
#endif
