#include "topbot/module_api.h"

#include <chrono>
#include <cstdint>
#include <new>

namespace {
uint64_t monotonic_ms() noexcept {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
}

struct TopbotReflex {
    uint32_t state{TOPBOT_REFLEX_IDLE};
    uint64_t command_id{0};
    uint64_t state_version{0};
    uint64_t deadline_ms{0};
    uint32_t expected_pulses{0};
    uint32_t down_count{0};
    uint32_t up_count{0};
    uint32_t current_index{0};
    bool key_is_down{false};
};

extern "C" {

TOPBOT_MODULE_API uint32_t topbot_reflex_abi_version(void) {
    return TOPBOT_MODULE_ABI_VERSION;
}

TOPBOT_MODULE_API TopbotReflex* topbot_reflex_create(void) {
    try { return new TopbotReflex{}; }
    catch (...) { return nullptr; }
}

TOPBOT_MODULE_API void topbot_reflex_destroy(TopbotReflex* reflex) {
    delete reflex;
}

TOPBOT_MODULE_API int32_t topbot_reflex_begin(TopbotReflex* reflex,
                                               uint64_t command_id,
                                               uint64_t state_version,
                                               uint32_t expected_pulses,
                                               uint32_t timeout_ms) {
    if (!reflex || command_id == 0 || state_version == 0 ||
        expected_pulses == 0 || expected_pulses > 256 ||
        timeout_ms < 20 || timeout_ms > 10000) return 1;
    if (reflex->state == TOPBOT_REFLEX_WAITING_ACCEPT ||
        reflex->state == TOPBOT_REFLEX_RUNNING) return 2;
    reflex->state = TOPBOT_REFLEX_WAITING_ACCEPT;
    reflex->command_id = command_id;
    reflex->state_version = state_version;
    reflex->deadline_ms = monotonic_ms() + timeout_ms;
    reflex->expected_pulses = expected_pulses;
    reflex->down_count = 0;
    reflex->up_count = 0;
    reflex->current_index = 0;
    reflex->key_is_down = false;
    return 0;
}

TOPBOT_MODULE_API int32_t topbot_reflex_consume_input_event(
    TopbotReflex* reflex, const TopbotInputEvent* event) {
    if (!reflex || !event || event->struct_size < sizeof(TopbotInputEvent) ||
        event->command_id != reflex->command_id) return 1;
    if (event->platform_error != 0) {
        reflex->state = TOPBOT_REFLEX_FAILED;
        reflex->key_is_down = false;
        return 0;
    }

    switch (event->type) {
    case TOPBOT_INPUT_ACCEPTED:
        if (reflex->state != TOPBOT_REFLEX_WAITING_ACCEPT) return 2;
        return 0;
    case TOPBOT_INPUT_STARTED:
        if (reflex->state != TOPBOT_REFLEX_WAITING_ACCEPT) return 2;
        reflex->state = TOPBOT_REFLEX_RUNNING;
        return 0;
    case TOPBOT_INPUT_KEY_DOWN_SENT:
        if (reflex->state != TOPBOT_REFLEX_RUNNING || reflex->key_is_down ||
            event->pulse_index != reflex->current_index ||
            reflex->down_count >= reflex->expected_pulses) return 2;
        reflex->key_is_down = true;
        ++reflex->down_count;
        return 0;
    case TOPBOT_INPUT_KEY_UP_SENT:
        if (reflex->state != TOPBOT_REFLEX_RUNNING || !reflex->key_is_down ||
            event->pulse_index != reflex->current_index) return 2;
        reflex->key_is_down = false;
        ++reflex->up_count;
        ++reflex->current_index;
        return 0;
    case TOPBOT_INPUT_SEQUENCE_COMPLETED:
        if (reflex->state != TOPBOT_REFLEX_RUNNING || reflex->key_is_down ||
            reflex->down_count != reflex->expected_pulses ||
            reflex->up_count != reflex->expected_pulses ||
            event->pulse_index != reflex->expected_pulses) return 2;
        reflex->state = TOPBOT_REFLEX_COMPLETED;
        return 0;
    case TOPBOT_INPUT_CANCELLED:
        if (reflex->state != TOPBOT_REFLEX_RUNNING &&
            reflex->state != TOPBOT_REFLEX_WAITING_ACCEPT) return 2;
        reflex->state = TOPBOT_REFLEX_CANCELLED;
        reflex->key_is_down = false;
        return 0;
    case TOPBOT_INPUT_FAILED:
        reflex->state = TOPBOT_REFLEX_FAILED;
        reflex->key_is_down = false;
        return 0;
    default:
        return 3;
    }
}

TOPBOT_MODULE_API uint32_t topbot_reflex_tick(TopbotReflex* reflex,
                                               uint64_t monotonic_now_ms) {
    if (!reflex) return TOPBOT_REFLEX_FAILED;
    if ((reflex->state == TOPBOT_REFLEX_WAITING_ACCEPT ||
         reflex->state == TOPBOT_REFLEX_RUNNING) &&
        reflex->deadline_ms != 0 && monotonic_now_ms >= reflex->deadline_ms) {
        reflex->state = TOPBOT_REFLEX_TIMED_OUT;
        reflex->key_is_down = false;
    }
    return reflex->state;
}

TOPBOT_MODULE_API uint32_t topbot_reflex_state(const TopbotReflex* reflex) {
    return reflex ? reflex->state : TOPBOT_REFLEX_FAILED;
}
TOPBOT_MODULE_API uint64_t topbot_reflex_state_version(const TopbotReflex* reflex) {
    return reflex ? reflex->state_version : 0;
}
TOPBOT_MODULE_API uint64_t topbot_reflex_command_id(const TopbotReflex* reflex) {
    return reflex ? reflex->command_id : 0;
}
} // extern "C"
