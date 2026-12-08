#include "topbot/module_api.h"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#endif

namespace {
using Clock = std::chrono::steady_clock;

uint64_t now_ms() noexcept {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        Clock::now().time_since_epoch()).count());
}

#ifdef _WIN32
WORD virtual_key(uint32_t key) noexcept {
    switch (key) {
    case TOPBOT_KEY_LEFT: return VK_LEFT;
    case TOPBOT_KEY_RIGHT: return VK_RIGHT;
    case TOPBOT_KEY_DOWN: return VK_DOWN;
    case TOPBOT_KEY_ROTATE_CW: return VK_UP;
    case TOPBOT_KEY_ROTATE_CCW: return 'Z';
    case TOPBOT_KEY_HARD_DROP: return VK_SPACE;
    case TOPBOT_KEY_HOLD: return 'C';
    default: return 0;
    }
}

bool emit(uint32_t key, bool key_up, const TopbotInputConfig& config,
          int32_t* platform_error) noexcept {
    const WORD vk = virtual_key(key);
    if (vk == 0) {
        if (platform_error) *platform_error = ERROR_INVALID_PARAMETER;
        return false;
    }
    if (!key_up && config.require_foreground) {
        const HWND target = reinterpret_cast<HWND>(config.target_window);
        if (!target || !IsWindow(target) || GetForegroundWindow() != target) {
            if (platform_error) *platform_error = ERROR_ACCESS_DENIED;
            return false;
        }
    }
    const UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC_EX);
    if (scan == 0) {
        if (platform_error) *platform_error = ERROR_NOT_SUPPORTED;
        return false;
    }
    INPUT event{};
    event.type = INPUT_KEYBOARD;
    event.ki.wVk = 0;
    event.ki.wScan = static_cast<WORD>(scan & 0xffu);
    event.ki.dwFlags = KEYEVENTF_SCANCODE |
        ((scan & 0xff00u) ? KEYEVENTF_EXTENDEDKEY : 0u) |
        (key_up ? KEYEVENTF_KEYUP : 0u);
    if (SendInput(1, &event, sizeof(INPUT)) != 1) {
        if (platform_error) *platform_error = static_cast<int32_t>(GetLastError());
        return false;
    }
    if (platform_error) *platform_error = 0;
    return true;
}
#else
bool emit(uint32_t, bool, const TopbotInputConfig&, int32_t* error) noexcept {
    if (error) *error = -1;
    return false;
}
#endif
} // namespace

struct TopbotInput {
    struct Job {
        uint64_t id{};
        std::vector<TopbotInputPulse> pulses;
    };

    TopbotInputConfig config{};
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<Job> jobs;
    std::deque<TopbotInputEvent> events;
    std::thread worker;
    bool stopping{false};
    bool busy{false};
    bool cancel_requested{false};
    uint64_t active_id{0};
    uint64_t started_ms{0};
    uint32_t pressed_key{UINT32_MAX};

    explicit TopbotInput(const TopbotInputConfig& value) : config(value),
        worker([this] { run(); }) {}

    ~TopbotInput() {
        {
            std::lock_guard<std::mutex> lock(mutex);
            stopping = true;
            cancel_requested = true;
        }
        cv.notify_all();
        if (worker.joinable()) worker.join();
    }

    void event(uint32_t type, uint64_t id, uint32_t pulse, int32_t error = 0) {
        std::lock_guard<std::mutex> lock(mutex);
        TopbotInputEvent e{};
        e.struct_size = sizeof(e);
        e.type = type;
        e.command_id = id;
        e.pulse_index = pulse;
        e.platform_error = error;
        e.elapsed_ms = started_ms ? now_ms() - started_ms : 0;
        events.push_back(e);
    }

    bool cancelled() {
        std::lock_guard<std::mutex> lock(mutex);
        return stopping || cancel_requested;
    }

    bool delay(uint32_t milliseconds) {
        std::unique_lock<std::mutex> lock(mutex);
        return !cv.wait_for(lock, std::chrono::milliseconds(milliseconds),
                            [this] { return stopping || cancel_requested; });
    }

    bool release_pressed(uint64_t id, uint32_t index, int32_t* error_out = nullptr) {
        uint32_t key = UINT32_MAX;
        {
            std::lock_guard<std::mutex> lock(mutex);
            key = pressed_key;
            pressed_key = UINT32_MAX;
        }
        if (key == UINT32_MAX) return true;
        int32_t error = 0;
        const bool ok = emit(key, true, config, &error);
        event(TOPBOT_INPUT_KEY_UP_SENT, id, index, ok ? 0 : error);
        if (error_out) *error_out = error;
        return ok;
    }

    void finish(uint32_t type, uint64_t id, uint32_t index, int32_t error = 0) {
        if (!release_pressed(id, index) && type == TOPBOT_INPUT_SEQUENCE_COMPLETED) {
            type = TOPBOT_INPUT_FAILED;
            error = -2;
        }
        event(type, id, index, error);
        std::lock_guard<std::mutex> lock(mutex);
        busy = false;
        cancel_requested = false;
        active_id = 0;
        started_ms = 0;
    }

    void execute(const Job& job) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            started_ms = now_ms();
            active_id = job.id;
        }
        event(TOPBOT_INPUT_STARTED, job.id, 0);

        for (uint32_t i = 0; i < job.pulses.size(); ++i) {
            if (cancelled()) {
                finish(TOPBOT_INPUT_CANCELLED, job.id, i);
                return;
            }
            const auto& pulse = job.pulses[i];
            int32_t error = 0;
            if (!emit(pulse.key, false, config, &error)) {
                finish(TOPBOT_INPUT_FAILED, job.id, i, error);
                return;
            }
            {
                std::lock_guard<std::mutex> lock(mutex);
                pressed_key = pulse.key;
            }
            event(TOPBOT_INPUT_KEY_DOWN_SENT, job.id, i);
            if (!delay(pulse.hold_ms)) {
                finish(TOPBOT_INPUT_CANCELLED, job.id, i);
                return;
            }
            if (!release_pressed(job.id, i, &error)) {
                finish(TOPBOT_INPUT_FAILED, job.id, i, error);
                return;
            }
            if (!delay(pulse.gap_after_ms)) {
                finish(TOPBOT_INPUT_CANCELLED, job.id, i);
                return;
            }
        }
        finish(TOPBOT_INPUT_SEQUENCE_COMPLETED, job.id,
               static_cast<uint32_t>(job.pulses.size()));
    }

    void run() {
        for (;;) {
            Job job;
            {
                std::unique_lock<std::mutex> lock(mutex);
                cv.wait(lock, [this] { return stopping || !jobs.empty(); });
                if (stopping && jobs.empty()) break;
                job = std::move(jobs.front());
                jobs.pop_front();
            }
            execute(job);
        }
        release_pressed(0, 0);
    }
};

extern "C" {

TOPBOT_MODULE_API uint32_t topbot_input_abi_version(void) {
    return TOPBOT_MODULE_ABI_VERSION;
}

TOPBOT_MODULE_API TopbotInput* topbot_input_create(const TopbotInputConfig* config) {
    if (!config || config->struct_size < sizeof(TopbotInputConfig)) return nullptr;
    try { return new TopbotInput(*config); }
    catch (...) { return nullptr; }
}

TOPBOT_MODULE_API void topbot_input_destroy(TopbotInput* input) {
    delete input;
}

TOPBOT_MODULE_API int32_t topbot_input_submit(TopbotInput* input, uint64_t command_id,
                                               const TopbotInputPulse* pulses,
                                               uint32_t pulse_count) {
    if (!input || command_id == 0 || !pulses || pulse_count == 0 || pulse_count > 256)
        return 1;
    for (uint32_t i = 0; i < pulse_count; ++i) {
        if (pulses[i].key > TOPBOT_KEY_HOLD || pulses[i].hold_ms > 1000 ||
            pulses[i].gap_after_ms > 1000) return 1;
    }
    try {
        {
            std::lock_guard<std::mutex> lock(input->mutex);
            if (input->stopping || input->busy || !input->jobs.empty()) return 2;
            TopbotInput::Job job;
            job.id = command_id;
            job.pulses.assign(pulses, pulses + pulse_count);
            input->busy = true;
            input->cancel_requested = false;
            input->active_id = command_id;
            input->jobs.push_back(std::move(job));
            TopbotInputEvent e{};
            e.struct_size = sizeof(e);
            e.type = TOPBOT_INPUT_ACCEPTED;
            e.command_id = command_id;
            e.pulse_index = 0;
            input->events.push_back(e);
        }
        input->cv.notify_one();
        return 0;
    } catch (...) {
        return 3;
    }
}

TOPBOT_MODULE_API int32_t topbot_input_poll_event(TopbotInput* input,
                                                   TopbotInputEvent* event_out) {
    if (!input || !event_out || event_out->struct_size < sizeof(TopbotInputEvent)) return -1;
    std::lock_guard<std::mutex> lock(input->mutex);
    if (input->events.empty()) return 0;
    *event_out = input->events.front();
    input->events.pop_front();
    return 1;
}

TOPBOT_MODULE_API int32_t topbot_input_cancel(TopbotInput* input, uint64_t command_id) {
    if (!input || command_id == 0) return 1;
    {
        std::lock_guard<std::mutex> lock(input->mutex);
        if (!input->busy || input->active_id != command_id) return 2;
        input->cancel_requested = true;
    }
    input->cv.notify_all();
    return 0;
}

TOPBOT_MODULE_API void topbot_input_release_all(TopbotInput* input) {
    if (!input) return;
    {
        std::lock_guard<std::mutex> lock(input->mutex);
        if (input->busy) input->cancel_requested = true;
    }
    input->cv.notify_all();
}

} // extern "C"
