#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
#  if defined(TOPBOT_MODULE_BUILD)
#    define TOPBOT_MODULE_API __declspec(dllexport)
#  else
#    define TOPBOT_MODULE_API
#  endif
#else
#  define TOPBOT_MODULE_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define TOPBOT_MODULE_ABI_VERSION 1u

typedef struct TopbotInput TopbotInput;

typedef enum TopbotKeyCode {
    TOPBOT_KEY_LEFT = 0,
    TOPBOT_KEY_RIGHT = 1,
    TOPBOT_KEY_DOWN = 2,
    TOPBOT_KEY_ROTATE_CW = 3,
    TOPBOT_KEY_ROTATE_CCW = 4,
    TOPBOT_KEY_HARD_DROP = 5,
    TOPBOT_KEY_HOLD = 6
} TopbotKeyCode;

typedef struct TopbotInputPulse {
    uint32_t key;
    uint32_t hold_ms;
    uint32_t gap_after_ms;
} TopbotInputPulse;

typedef struct TopbotInputConfig {
    uint32_t struct_size;
    uintptr_t target_window;
    uint32_t require_foreground;
    uint32_t reserved;
} TopbotInputConfig;

typedef enum TopbotInputEventType {
    TOPBOT_INPUT_ACCEPTED = 1,
    TOPBOT_INPUT_STARTED = 2,
    TOPBOT_INPUT_KEY_DOWN_SENT = 3,
    TOPBOT_INPUT_KEY_UP_SENT = 4,
    TOPBOT_INPUT_SEQUENCE_COMPLETED = 5,
    TOPBOT_INPUT_CANCELLED = 6,
    TOPBOT_INPUT_FAILED = 7
} TopbotInputEventType;

typedef struct TopbotInputEvent {
    uint32_t struct_size;
    uint32_t type;
    uint64_t command_id;
    uint32_t pulse_index;
    int32_t platform_error;
    uint64_t elapsed_ms;
} TopbotInputEvent;

/* Input.dll owns the only keyboard injection path. One batch at a time. */
TOPBOT_MODULE_API uint32_t topbot_input_abi_version(void);
TOPBOT_MODULE_API TopbotInput* topbot_input_create(const TopbotInputConfig* config);
TOPBOT_MODULE_API void topbot_input_destroy(TopbotInput* input);
TOPBOT_MODULE_API int32_t topbot_input_submit(TopbotInput* input, uint64_t command_id,
                                               const TopbotInputPulse* pulses,
                                               uint32_t pulse_count);
TOPBOT_MODULE_API int32_t topbot_input_poll_event(TopbotInput* input,
                                                   TopbotInputEvent* event_out);
TOPBOT_MODULE_API int32_t topbot_input_cancel(TopbotInput* input, uint64_t command_id);
TOPBOT_MODULE_API void topbot_input_release_all(TopbotInput* input);

typedef struct TopbotMovementIntent {
    uint32_t struct_size;
    uint32_t piece_type; /* I, J, L, O, S, T, Z = 0..6 */
    uint32_t use_hold;
    uint32_t append_hard_drop;
    uint32_t route_count;
    const uint32_t* route_actions; /* LEFT, RIGHT, DOWN, ROTATE_CW, ROTATE_CCW = 0..4 */
} TopbotMovementIntent;

typedef struct TopbotMovementConfig {
    uint32_t struct_size;
    uint32_t default_hold_ms;
    uint32_t hold_key_ms;
    uint32_t i_rotation_hold_ms;
    uint32_t hard_drop_hold_ms;
    uint32_t inter_action_gap_ms;
    uint32_t rotation_gap_ms;
    uint32_t post_rotation_settle_ms;
    uint32_t post_drop_settle_ms;
} TopbotMovementConfig;

/* Movement.dll converts a validated piece route to timed input pulses. */
TOPBOT_MODULE_API uint32_t topbot_movement_abi_version(void);
TOPBOT_MODULE_API int32_t topbot_movement_compile(
    const TopbotMovementIntent* intent,
    const TopbotMovementConfig* config,
    TopbotInputPulse* pulses_out,
    uint32_t pulse_capacity,
    uint32_t* pulse_count_out);

typedef struct TopbotReflex TopbotReflex;

typedef enum TopbotReflexState {
    TOPBOT_REFLEX_IDLE = 0,
    TOPBOT_REFLEX_WAITING_ACCEPT = 1,
    TOPBOT_REFLEX_RUNNING = 2,
    TOPBOT_REFLEX_COMPLETED = 3,
    TOPBOT_REFLEX_CANCELLED = 4,
    TOPBOT_REFLEX_FAILED = 5,
    TOPBOT_REFLEX_TIMED_OUT = 6
} TopbotReflexState;

/* Reflex.dll validates the asynchronous execution lifecycle, not game success. */
TOPBOT_MODULE_API uint32_t topbot_reflex_abi_version(void);
TOPBOT_MODULE_API TopbotReflex* topbot_reflex_create(void);
TOPBOT_MODULE_API void topbot_reflex_destroy(TopbotReflex* reflex);
TOPBOT_MODULE_API int32_t topbot_reflex_begin(TopbotReflex* reflex,
                                               uint64_t command_id,
                                               uint64_t state_version,
                                               uint32_t expected_pulses,
                                               uint32_t timeout_ms);
TOPBOT_MODULE_API int32_t topbot_reflex_consume_input_event(
    TopbotReflex* reflex, const TopbotInputEvent* event);
TOPBOT_MODULE_API uint32_t topbot_reflex_tick(TopbotReflex* reflex,
                                               uint64_t monotonic_now_ms);
TOPBOT_MODULE_API uint32_t topbot_reflex_state(const TopbotReflex* reflex);
TOPBOT_MODULE_API uint64_t topbot_reflex_state_version(const TopbotReflex* reflex);
TOPBOT_MODULE_API uint64_t topbot_reflex_command_id(const TopbotReflex* reflex);


typedef struct TopbotLifecycle TopbotLifecycle;

typedef enum TopbotLifecycleState {
    TOPBOT_LIFECYCLE_COLD = 0,
    TOPBOT_LIFECYCLE_READY = 1,
    TOPBOT_LIFECYCLE_RUNNING = 2,
    TOPBOT_LIFECYCLE_PAUSED = 3,
    TOPBOT_LIFECYCLE_RECOVERY_REQUIRED = 4,
    TOPBOT_LIFECYCLE_STOPPING = 5,
    TOPBOT_LIFECYCLE_STOPPED = 6
} TopbotLifecycleState;

typedef enum TopbotLifecycleEvent {
    TOPBOT_LIFECYCLE_MODULES_READY = 1,
    TOPBOT_LIFECYCLE_START = 2,
    TOPBOT_LIFECYCLE_PAUSE = 3,
    TOPBOT_LIFECYCLE_REQUIRE_RECOVERY = 4,
    TOPBOT_LIFECYCLE_BEGIN_SHUTDOWN = 5,
    TOPBOT_LIFECYCLE_FINISH_SHUTDOWN = 6
} TopbotLifecycleEvent;

typedef struct TopbotLifecycleSnapshot {
    uint32_t struct_size;
    uint32_t state;
    uint64_t generation;
    uint64_t heartbeat_count;
    uint64_t transition_count;
} TopbotLifecycleSnapshot;

/* Lifecycle.dll is the Heart: session transitions and main-loop watchdog. */
TOPBOT_MODULE_API uint32_t topbot_lifecycle_abi_version(void);
TOPBOT_MODULE_API TopbotLifecycle* topbot_lifecycle_create(uint32_t heartbeat_timeout_ms);
TOPBOT_MODULE_API void topbot_lifecycle_destroy(TopbotLifecycle* lifecycle);
TOPBOT_MODULE_API int32_t topbot_lifecycle_transition(TopbotLifecycle* lifecycle,
                                                      uint32_t event);
TOPBOT_MODULE_API void topbot_lifecycle_heartbeat(TopbotLifecycle* lifecycle);
TOPBOT_MODULE_API uint32_t topbot_lifecycle_state(TopbotLifecycle* lifecycle);
TOPBOT_MODULE_API int32_t topbot_lifecycle_snapshot(TopbotLifecycle* lifecycle,
                                                     TopbotLifecycleSnapshot* snapshot_out);


/* Calibration.dll: independent pixel-to-board verification.
 * check() returns 1=verified, 0=recognized but mismatched, 2=not yet
 * localizable (caller may wait for another frame), -1=API/input error.
 */
typedef struct TopbotCalibration TopbotCalibration;

typedef struct TopbotCalibrationFrame {
    uint32_t struct_size;
    const uint8_t* pixels;
    uint64_t pixel_bytes;
    uint32_t width;
    uint32_t height;
    uint32_t channels;
    uint32_t bgra32;
    uint64_t sequence;
} TopbotCalibrationFrame;

typedef struct TopbotCalibrationRequest {
    uint32_t struct_size;
    uint32_t expected_piece;
    uint32_t expected_action;
    uint32_t expected_state_valid;
    uint32_t expected_last_action_rotation;
    int32_t expected_x;
    int32_t expected_y;
    int32_t expected_rotation;
    uint32_t resolve_lock;
    uint32_t fallback_valid;
    uint32_t fallback_piece;
    int32_t fallback_x;
    int32_t fallback_y;
    int32_t fallback_rotation;
    int32_t fallback_target_y;
    uint32_t fallback_last_action_rotation;
    uint16_t settled_rows[22];
    uint16_t fallback_settled_rows[22];
} TopbotCalibrationRequest;

typedef struct TopbotCalibrationResult {
    uint32_t struct_size;
    uint32_t status;
    uint32_t lock_found;
    uint32_t active_valid;
    uint32_t fallback_match;
    uint32_t board_match;
    uint32_t active_piece;
    uint32_t active_last_action_rotation;
    int32_t active_x;
    int32_t active_y;
    int32_t active_rotation;
    int32_t missing_cells;
    int32_t added_cells;
    uint64_t frame_sequence;
    uint16_t observed_rows[22];
    uint16_t actual_settled_rows[22];
} TopbotCalibrationResult;

TOPBOT_MODULE_API uint32_t topbot_calibration_abi_version(void);
TOPBOT_MODULE_API TopbotCalibration* topbot_calibration_create(void);
TOPBOT_MODULE_API void topbot_calibration_destroy(TopbotCalibration* calibration);
TOPBOT_MODULE_API int32_t topbot_calibration_check(
    TopbotCalibration* calibration,
    const TopbotCalibrationFrame* frame,
    const TopbotCalibrationRequest* request,
    TopbotCalibrationResult* result_out);

#ifdef __cplusplus
}
#endif
