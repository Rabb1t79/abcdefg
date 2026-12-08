#include "topbot/module_api.h"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <new>
#include <thread>

namespace {
using Clock = std::chrono::steady_clock;
std::uint64_t monotonic_ms() noexcept {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        Clock::now().time_since_epoch()).count());
}
}

struct TopbotLifecycle {
    std::mutex mutex;
    std::condition_variable cv;
    std::thread watchdog;
    uint32_t state{TOPBOT_LIFECYCLE_COLD};
    uint32_t heartbeat_timeout_ms{1000};
    uint64_t generation{0};
    uint64_t heartbeat_count{0};
    uint64_t transition_count{0};
    uint64_t last_heartbeat_ms{0};
    bool stopping{false};

    explicit TopbotLifecycle(uint32_t timeout) : heartbeat_timeout_ms(timeout) {
        last_heartbeat_ms = monotonic_ms();
        watchdog = std::thread([this] { watch(); });
    }

    ~TopbotLifecycle() {
        {
            std::lock_guard<std::mutex> lock(mutex);
            stopping = true;
        }
        cv.notify_all();
        if (watchdog.joinable()) watchdog.join();
    }

    void watch() {
        std::unique_lock<std::mutex> lock(mutex);
        while (!stopping) {
            cv.wait_for(lock, std::chrono::milliseconds(40));
            if (stopping) break;
            if (state == TOPBOT_LIFECYCLE_RUNNING &&
                monotonic_ms() - last_heartbeat_ms > heartbeat_timeout_ms) {
                state = TOPBOT_LIFECYCLE_RECOVERY_REQUIRED;
                ++transition_count;
            }
        }
    }
};

extern "C" {

TOPBOT_MODULE_API uint32_t topbot_lifecycle_abi_version(void) {
    return TOPBOT_MODULE_ABI_VERSION;
}

TOPBOT_MODULE_API TopbotLifecycle* topbot_lifecycle_create(uint32_t heartbeat_timeout_ms) {
    if (heartbeat_timeout_ms < 200 || heartbeat_timeout_ms > 10000) return nullptr;
    try { return new TopbotLifecycle(heartbeat_timeout_ms); }
    catch (...) { return nullptr; }
}

TOPBOT_MODULE_API void topbot_lifecycle_destroy(TopbotLifecycle* lifecycle) {
    delete lifecycle;
}

TOPBOT_MODULE_API int32_t topbot_lifecycle_transition(TopbotLifecycle* lifecycle,
                                                       uint32_t event) {
    if (!lifecycle) return 1;
    {
        std::lock_guard<std::mutex> lock(lifecycle->mutex);
        switch (event) {
        case TOPBOT_LIFECYCLE_MODULES_READY:
            if (lifecycle->state != TOPBOT_LIFECYCLE_COLD) return 2;
            lifecycle->state = TOPBOT_LIFECYCLE_READY;
            break;
        case TOPBOT_LIFECYCLE_START:
            if (lifecycle->state != TOPBOT_LIFECYCLE_READY &&
                lifecycle->state != TOPBOT_LIFECYCLE_PAUSED) return 2;
            lifecycle->state = TOPBOT_LIFECYCLE_RUNNING;
            ++lifecycle->generation;
            lifecycle->last_heartbeat_ms = monotonic_ms();
            break;
        case TOPBOT_LIFECYCLE_PAUSE:
            if (lifecycle->state != TOPBOT_LIFECYCLE_RUNNING) return 2;
            lifecycle->state = TOPBOT_LIFECYCLE_PAUSED;
            break;
        case TOPBOT_LIFECYCLE_REQUIRE_RECOVERY:
            if (lifecycle->state == TOPBOT_LIFECYCLE_STOPPING ||
                lifecycle->state == TOPBOT_LIFECYCLE_STOPPED) return 2;
            lifecycle->state = TOPBOT_LIFECYCLE_RECOVERY_REQUIRED;
            break;
        case TOPBOT_LIFECYCLE_BEGIN_SHUTDOWN:
            if (lifecycle->state == TOPBOT_LIFECYCLE_STOPPED) return 2;
            lifecycle->state = TOPBOT_LIFECYCLE_STOPPING;
            break;
        case TOPBOT_LIFECYCLE_FINISH_SHUTDOWN:
            if (lifecycle->state != TOPBOT_LIFECYCLE_STOPPING) return 2;
            lifecycle->state = TOPBOT_LIFECYCLE_STOPPED;
            lifecycle->stopping = true;
            break;
        default:
            return 3;
        }
        ++lifecycle->transition_count;
    }
    lifecycle->cv.notify_all();
    return 0;
}

TOPBOT_MODULE_API void topbot_lifecycle_heartbeat(TopbotLifecycle* lifecycle) {
    if (!lifecycle) return;
    std::lock_guard<std::mutex> lock(lifecycle->mutex);
    if (lifecycle->state == TOPBOT_LIFECYCLE_RUNNING) {
        lifecycle->last_heartbeat_ms = monotonic_ms();
        ++lifecycle->heartbeat_count;
    }
}

TOPBOT_MODULE_API uint32_t topbot_lifecycle_state(TopbotLifecycle* lifecycle) {
    if (!lifecycle) return TOPBOT_LIFECYCLE_RECOVERY_REQUIRED;
    std::lock_guard<std::mutex> lock(lifecycle->mutex);
    return lifecycle->state;
}

TOPBOT_MODULE_API int32_t topbot_lifecycle_snapshot(
    TopbotLifecycle* lifecycle, TopbotLifecycleSnapshot* snapshot_out) {
    if (!lifecycle || !snapshot_out ||
        snapshot_out->struct_size < sizeof(TopbotLifecycleSnapshot)) return 1;
    std::lock_guard<std::mutex> lock(lifecycle->mutex);
    snapshot_out->state = lifecycle->state;
    snapshot_out->generation = lifecycle->generation;
    snapshot_out->heartbeat_count = lifecycle->heartbeat_count;
    snapshot_out->transition_count = lifecycle->transition_count;
    return 0;
}

} // extern "C"
