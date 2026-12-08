#include "topbot/module_api.h"

#include <algorithm>
#include <cstdint>

extern "C" {

TOPBOT_MODULE_API uint32_t topbot_movement_abi_version(void) {
    return TOPBOT_MODULE_ABI_VERSION;
}

TOPBOT_MODULE_API int32_t topbot_movement_compile(
    const TopbotMovementIntent* intent,
    const TopbotMovementConfig* config,
    TopbotInputPulse* pulses_out,
    uint32_t pulse_capacity,
    uint32_t* pulse_count_out) {
    if (!intent || !config || !pulse_count_out ||
        intent->struct_size < sizeof(TopbotMovementIntent) ||
        config->struct_size < sizeof(TopbotMovementConfig) ||
        intent->piece_type > 6 || intent->route_count > 128 ||
        (intent->route_count && !intent->route_actions)) return 1;

    const uint32_t required = intent->route_count + (intent->use_hold ? 1u : 0u) +
                              (intent->append_hard_drop ? 1u : 0u);
    *pulse_count_out = required;
    if (!pulses_out || pulse_capacity < required) return 2;

    const uint32_t normal_hold = std::clamp(config->default_hold_ms, 8u, 80u);
    const uint32_t hold_hold = std::clamp(config->hold_key_ms, 8u, 100u);
    const uint32_t i_rotate = std::clamp(config->i_rotation_hold_ms, 12u, 100u);
    const uint32_t hard_drop = std::clamp(config->hard_drop_hold_ms, 8u, 80u);
    const uint32_t normal_gap = std::min(config->inter_action_gap_ms, 80u);
    const uint32_t rotate_gap = std::min(config->rotation_gap_ms, 100u);
    const uint32_t i_settle = std::min(config->post_rotation_settle_ms, 150u);
    const uint32_t drop_settle = std::min(config->post_drop_settle_ms, 250u);
    uint32_t cursor = 0;

    if (intent->use_hold) {
        pulses_out[cursor++] = TopbotInputPulse{
            TOPBOT_KEY_HOLD, hold_hold, normal_gap
        };
    }

    for (uint32_t i = 0; i < intent->route_count; ++i) {
        const uint32_t action = intent->route_actions[i];
        if (action > TOPBOT_KEY_ROTATE_CCW) return 1;
        const bool rotation = action == TOPBOT_KEY_ROTATE_CW ||
                              action == TOPBOT_KEY_ROTATE_CCW;
        const bool i_rotation = intent->piece_type == 0 && rotation;
        const uint32_t duration = i_rotation ? i_rotate : normal_hold;
        const uint32_t gap = rotation
            ? std::min(rotate_gap + (i_rotation ? i_settle : 0u), 200u)
            : normal_gap;
        pulses_out[cursor++] = TopbotInputPulse{action, duration, gap};
    }

    if (intent->append_hard_drop) {
        pulses_out[cursor++] = TopbotInputPulse{
            TOPBOT_KEY_HARD_DROP, hard_drop, drop_settle
        };
    }
    *pulse_count_out = cursor;
    return 0;
}

} // extern "C"
