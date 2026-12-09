#pragma once

#include "topbot/types.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace topbot {

enum class ModuleExecutionState : std::uint32_t {
    Idle = 0,
    WaitingAccept = 1,
    Running = 2,
    Completed = 3,
    Cancelled = 4,
    Failed = 5,
    TimedOut = 6
};

struct ModuleTiming {
    std::uint32_t default_hold_ms{20};
    std::uint32_t hold_key_ms{22};
    std::uint32_t i_rotation_hold_ms{42};
    std::uint32_t hard_drop_hold_ms{18};
    std::uint32_t inter_action_gap_ms{8};
    std::uint32_t rotation_gap_ms{24};
    std::uint32_t post_rotation_settle_ms{35};
    std::uint32_t post_drop_settle_ms{90};
};

enum class LifecycleSignal : std::uint32_t {
    Start,
    Pause,
    RecoveryRequired,
    BeginShutdown,
    FinishShutdown
};

struct ModulePollResult {
    ModuleExecutionState state{ModuleExecutionState::Idle};
    std::uint32_t events_processed{0};
    std::uint32_t last_event_type{0};
    std::uint32_t last_pulse_index{0};
    std::int32_t platform_error{0};
    std::string error;
};

class NativeModuleRuntime {
public:
    NativeModuleRuntime();
    ~NativeModuleRuntime();
    NativeModuleRuntime(const NativeModuleRuntime&) = delete;
    NativeModuleRuntime& operator=(const NativeModuleRuntime&) = delete;

    bool load(void* target_window, std::string* error = nullptr);
    bool submit_placement(const Plan& plan, std::uint64_t command_id,
                          const ModuleTiming& timing = {},
                          std::string* error = nullptr);
    bool submit_action(Action action, Piece piece, std::uint64_t command_id,
                       std::uint64_t state_version, const ModuleTiming& timing = {},
                       std::string* error = nullptr);
    bool submit_actions(const std::vector<Action>& actions, Piece piece,
                        std::uint64_t command_id, std::uint64_t state_version,
                        const ModuleTiming& timing = {},
                        std::string* error = nullptr);
    ModulePollResult poll();
    void cancel() noexcept;
    void release_all() noexcept;
    void heartbeat() noexcept;
    bool lifecycle_signal(LifecycleSignal signal, std::string* error = nullptr) noexcept;
    bool lifecycle_recovery_required() const noexcept;
    bool loaded() const noexcept;
    ModuleExecutionState state() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace topbot
