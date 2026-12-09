#include "topbot/module_runtime.hpp"
#include "topbot/module_api.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#endif

namespace topbot {
namespace {
std::uint64_t steady_ms() noexcept {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
}

struct NativeModuleRuntime::Impl {
    ModuleExecutionState last_state{ModuleExecutionState::Idle};
    std::uint64_t command_id{0};
    bool protocol_failed{false};
    std::string protocol_error;

#ifdef _WIN32
    HMODULE input_dll{nullptr};
    HMODULE movement_dll{nullptr};
    HMODULE reflex_dll{nullptr};
    HMODULE lifecycle_dll{nullptr};

    using InputVersionFn = std::uint32_t (*)();
    using InputCreateFn = TopbotInput* (*)(const TopbotInputConfig*);
    using InputDestroyFn = void (*)(TopbotInput*);
    using InputSubmitFn = std::int32_t (*)(TopbotInput*, std::uint64_t,
                                           const TopbotInputPulse*, std::uint32_t);
    using InputPollFn = std::int32_t (*)(TopbotInput*, TopbotInputEvent*);
    using InputCancelFn = std::int32_t (*)(TopbotInput*, std::uint64_t);
    using InputReleaseFn = void (*)(TopbotInput*);
    using MovementVersionFn = std::uint32_t (*)();
    using MovementCompileFn = std::int32_t (*)(const TopbotMovementIntent*,
                                               const TopbotMovementConfig*,
                                               TopbotInputPulse*, std::uint32_t,
                                               std::uint32_t*);
    using ReflexVersionFn = std::uint32_t (*)();
    using ReflexCreateFn = TopbotReflex* (*)();
    using ReflexDestroyFn = void (*)(TopbotReflex*);
    using ReflexBeginFn = std::int32_t (*)(TopbotReflex*, std::uint64_t,
                                           std::uint64_t, std::uint32_t, std::uint32_t);
    using ReflexConsumeFn = std::int32_t (*)(TopbotReflex*, const TopbotInputEvent*);
    using ReflexTickFn = std::uint32_t (*)(TopbotReflex*, std::uint64_t);
    using ReflexStateFn = std::uint32_t (*)(const TopbotReflex*);
    using LifecycleVersionFn = std::uint32_t (*)();
    using LifecycleCreateFn = TopbotLifecycle* (*)(std::uint32_t);
    using LifecycleDestroyFn = void (*)(TopbotLifecycle*);
    using LifecycleTransitionFn = std::int32_t (*)(TopbotLifecycle*, std::uint32_t);
    using LifecycleHeartbeatFn = void (*)(TopbotLifecycle*);
    using LifecycleStateFn = std::uint32_t (*)(TopbotLifecycle*);

    InputDestroyFn input_destroy{nullptr};
    InputSubmitFn input_submit{nullptr};
    InputPollFn input_poll{nullptr};
    InputCancelFn input_cancel{nullptr};
    InputReleaseFn input_release{nullptr};
    MovementCompileFn movement_compile{nullptr};
    ReflexDestroyFn reflex_destroy{nullptr};
    ReflexBeginFn reflex_begin{nullptr};
    ReflexConsumeFn reflex_consume{nullptr};
    ReflexTickFn reflex_tick{nullptr};
    ReflexStateFn reflex_state{nullptr};
    LifecycleDestroyFn lifecycle_destroy{nullptr};
    LifecycleTransitionFn lifecycle_transition{nullptr};
    LifecycleHeartbeatFn lifecycle_heartbeat{nullptr};
    LifecycleStateFn lifecycle_state{nullptr};

    TopbotInput* input{nullptr};
    TopbotReflex* reflex{nullptr};
    TopbotLifecycle* lifecycle{nullptr};

    template <typename T>
    bool symbol(HMODULE module, const char* name, T& output, std::string* error) {
        output = reinterpret_cast<T>(GetProcAddress(module, name));
        if (output) return true;
        if (error) *error = std::string("Missing module export: ") + name;
        return false;
    }

    void unload() noexcept {
        if (input && input_release) input_release(input);
        if (lifecycle && lifecycle_state && lifecycle_transition) {
            const auto state_now = lifecycle_state(lifecycle);
            if (state_now != TOPBOT_LIFECYCLE_STOPPING &&
                state_now != TOPBOT_LIFECYCLE_STOPPED) {
                (void)lifecycle_transition(lifecycle, TOPBOT_LIFECYCLE_BEGIN_SHUTDOWN);
            }
            if (lifecycle_state(lifecycle) == TOPBOT_LIFECYCLE_STOPPING)
                (void)lifecycle_transition(lifecycle, TOPBOT_LIFECYCLE_FINISH_SHUTDOWN);
        }
        if (reflex && reflex_destroy) reflex_destroy(reflex);
        reflex = nullptr;
        if (input && input_destroy) input_destroy(input);
        input = nullptr;
        if (lifecycle && lifecycle_destroy) lifecycle_destroy(lifecycle);
        lifecycle = nullptr;
        if (lifecycle_dll) FreeLibrary(lifecycle_dll);
        if (reflex_dll) FreeLibrary(reflex_dll);
        if (movement_dll) FreeLibrary(movement_dll);
        if (input_dll) FreeLibrary(input_dll);
        lifecycle_dll = reflex_dll = movement_dll = input_dll = nullptr;
        last_state = ModuleExecutionState::Idle;
        command_id = 0;
    }
#else
    void unload() noexcept {
        last_state = ModuleExecutionState::Idle;
        command_id = 0;
    }
#endif
};

NativeModuleRuntime::NativeModuleRuntime() : impl_(std::make_unique<Impl>()) {}
NativeModuleRuntime::~NativeModuleRuntime() {
    if (impl_) {
#ifdef _WIN32
        impl_->unload();
#else
        impl_->unload();
#endif
    }
}

bool NativeModuleRuntime::load(void* target_window, std::string* error) {
#ifdef _WIN32
    impl_->unload();
    std::wstring path(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, path.data(),
                                             static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size()) {
        if (error) *error = "Cannot resolve executable directory for native modules.";
        return false;
    }
    path.resize(length);
    const auto directory = std::filesystem::path(path).parent_path();
    const auto input_path = directory / L"TopBot.Input.dll";
    const auto movement_path = directory / L"TopBot.Movement.dll";
    const auto reflex_path = directory / L"TopBot.Reflex.dll";
    const auto lifecycle_path = directory / L"TopBot.Lifecycle.dll";

    impl_->input_dll = LoadLibraryW(input_path.c_str());
    if (!impl_->input_dll) {
        if (error) *error = "Cannot load TopBot.Input.dll from the executable directory.";
        impl_->unload();
        return false;
    }
    impl_->movement_dll = LoadLibraryW(movement_path.c_str());
    if (!impl_->movement_dll) {
        if (error) *error = "Cannot load TopBot.Movement.dll from the executable directory.";
        impl_->unload();
        return false;
    }
    impl_->reflex_dll = LoadLibraryW(reflex_path.c_str());
    if (!impl_->reflex_dll) {
        if (error) *error = "Cannot load TopBot.Reflex.dll from the executable directory.";
        impl_->unload();
        return false;
    }
    impl_->lifecycle_dll = LoadLibraryW(lifecycle_path.c_str());
    if (!impl_->lifecycle_dll) {
        if (error) *error = "Cannot load TopBot.Lifecycle.dll from the executable directory.";
        impl_->unload();
        return false;
    }

    Impl::InputVersionFn input_version{};
    Impl::InputCreateFn input_create{};
    Impl::MovementVersionFn movement_version{};
    Impl::ReflexVersionFn reflex_version{};
    Impl::ReflexCreateFn reflex_create{};
    Impl::LifecycleVersionFn lifecycle_version{};
    Impl::LifecycleCreateFn lifecycle_create{};
    if (!impl_->symbol(impl_->input_dll, "topbot_input_abi_version", input_version, error) ||
        !impl_->symbol(impl_->input_dll, "topbot_input_create", input_create, error) ||
        !impl_->symbol(impl_->input_dll, "topbot_input_destroy", impl_->input_destroy, error) ||
        !impl_->symbol(impl_->input_dll, "topbot_input_submit", impl_->input_submit, error) ||
        !impl_->symbol(impl_->input_dll, "topbot_input_poll_event", impl_->input_poll, error) ||
        !impl_->symbol(impl_->input_dll, "topbot_input_cancel", impl_->input_cancel, error) ||
        !impl_->symbol(impl_->input_dll, "topbot_input_release_all", impl_->input_release, error) ||
        !impl_->symbol(impl_->movement_dll, "topbot_movement_abi_version", movement_version, error) ||
        !impl_->symbol(impl_->movement_dll, "topbot_movement_compile", impl_->movement_compile, error) ||
        !impl_->symbol(impl_->reflex_dll, "topbot_reflex_abi_version", reflex_version, error) ||
        !impl_->symbol(impl_->reflex_dll, "topbot_reflex_create", reflex_create, error) ||
        !impl_->symbol(impl_->reflex_dll, "topbot_reflex_destroy", impl_->reflex_destroy, error) ||
        !impl_->symbol(impl_->reflex_dll, "topbot_reflex_begin", impl_->reflex_begin, error) ||
        !impl_->symbol(impl_->reflex_dll, "topbot_reflex_consume_input_event", impl_->reflex_consume, error) ||
        !impl_->symbol(impl_->reflex_dll, "topbot_reflex_tick", impl_->reflex_tick, error) ||
        !impl_->symbol(impl_->reflex_dll, "topbot_reflex_state", impl_->reflex_state, error) ||
        !impl_->symbol(impl_->lifecycle_dll, "topbot_lifecycle_abi_version", lifecycle_version, error) ||
        !impl_->symbol(impl_->lifecycle_dll, "topbot_lifecycle_create", lifecycle_create, error) ||
        !impl_->symbol(impl_->lifecycle_dll, "topbot_lifecycle_destroy", impl_->lifecycle_destroy, error) ||
        !impl_->symbol(impl_->lifecycle_dll, "topbot_lifecycle_transition", impl_->lifecycle_transition, error) ||
        !impl_->symbol(impl_->lifecycle_dll, "topbot_lifecycle_heartbeat", impl_->lifecycle_heartbeat, error) ||
        !impl_->symbol(impl_->lifecycle_dll, "topbot_lifecycle_state", impl_->lifecycle_state, error)) {
        impl_->unload();
        return false;
    }
    if (input_version() != TOPBOT_MODULE_ABI_VERSION ||
        movement_version() != TOPBOT_MODULE_ABI_VERSION ||
        reflex_version() != TOPBOT_MODULE_ABI_VERSION ||
        lifecycle_version() != TOPBOT_MODULE_ABI_VERSION) {
        if (error) *error = "Native module ABI version mismatch.";
        impl_->unload();
        return false;
    }

    TopbotInputConfig config{};
    config.struct_size = sizeof(config);
    config.target_window = reinterpret_cast<std::uintptr_t>(target_window);
    config.require_foreground = 1;
    impl_->input = input_create(&config);
    impl_->reflex = reflex_create();
    impl_->lifecycle = lifecycle_create(1200);
    if (!impl_->input || !impl_->reflex || !impl_->lifecycle) {
        if (error) *error = "A native module failed to create its runtime instance.";
        impl_->unload();
        return false;
    }
    if (impl_->lifecycle_transition(impl_->lifecycle, TOPBOT_LIFECYCLE_MODULES_READY) != 0) {
        if (error) *error = "Lifecycle.dll rejected the ModulesReady transition.";
        impl_->unload();
        return false;
    }
    impl_->last_state = ModuleExecutionState::Idle;
    return true;
#else
    (void)target_window;
    if (error) *error = "Native DLL loading is available only in the Windows runtime.";
    return false;
#endif
}

bool NativeModuleRuntime::submit_placement(const Plan& plan, std::uint64_t command_id,
                                           const ModuleTiming& timing, std::string* error) {
#ifdef _WIN32
    if (!loaded() || command_id == 0 || plan.based_on_version == 0) {
        if (error) *error = "Native modules are not initialized or the plan identity is invalid.";
        return false;
    }
    if (impl_->last_state == ModuleExecutionState::WaitingAccept ||
        impl_->last_state == ModuleExecutionState::Running) {
        if (error) *error = "The previous native input sequence is still active.";
        return false;
    }
    if (plan.placement.route.size() > 128) {
        if (error) *error = "The movement route exceeds the module contract limit.";
        return false;
    }

    std::array<std::uint32_t, 128> route{};
    for (std::size_t i = 0; i < plan.placement.route.size(); ++i) {
        const auto action = plan.placement.route[i];
        if (action > Action::RotateCCW) {
            if (error) *error = "The plan contains an action that is not a movement primitive.";
            return false;
        }
        route[i] = static_cast<std::uint32_t>(action);
    }

    TopbotMovementIntent intent{};
    intent.struct_size = sizeof(intent);
    intent.piece_type = static_cast<std::uint32_t>(plan.action_piece);
    intent.use_hold = plan.use_hold ? 1u : 0u;
    intent.append_hard_drop = plan.predicted_transition.tspin_kind == 0 ? 1u : 0u;
    intent.route_count = static_cast<std::uint32_t>(plan.placement.route.size());
    intent.route_actions = route.data();

    TopbotMovementConfig config{};
    config.struct_size = sizeof(config);
    config.default_hold_ms = timing.default_hold_ms;
    config.hold_key_ms = timing.hold_key_ms;
    config.i_rotation_hold_ms = timing.i_rotation_hold_ms;
    config.hard_drop_hold_ms = timing.hard_drop_hold_ms;
    config.inter_action_gap_ms = timing.inter_action_gap_ms;
    config.rotation_gap_ms = timing.rotation_gap_ms;
    config.post_rotation_settle_ms = timing.post_rotation_settle_ms;
    config.post_drop_settle_ms = timing.post_drop_settle_ms;

    std::array<TopbotInputPulse, 256> pulses{};
    std::uint32_t pulse_count = 0;
    const auto compile_result = impl_->movement_compile(
        &intent, &config, pulses.data(), static_cast<std::uint32_t>(pulses.size()), &pulse_count);
    if (compile_result != 0 || pulse_count == 0 || pulse_count > pulses.size()) {
        if (error) *error = "Movement.dll rejected or failed to compile the placement route.";
        return false;
    }

    std::uint64_t estimate_ms = 500;
    for (std::uint32_t i = 0; i < pulse_count; ++i)
        estimate_ms += pulses[i].hold_ms + pulses[i].gap_after_ms;
    if (estimate_ms > 9000) {
        if (error) *error = "The compiled action sequence exceeds the Reflex timeout budget.";
        return false;
    }
    const auto timeout_ms = static_cast<std::uint32_t>(estimate_ms + 500);
    const auto submit_result = impl_->input_submit(
        impl_->input, command_id, pulses.data(), pulse_count);
    if (submit_result != 0) {
        if (error) *error = "Input.dll rejected the action batch (code " +
                            std::to_string(submit_result) + ").";
        return false;
    }
    const auto reflex_result = impl_->reflex_begin(
        impl_->reflex, command_id, plan.based_on_version, pulse_count, timeout_ms);
    if (reflex_result != 0) {
        (void)impl_->input_cancel(impl_->input, command_id);
        if (error) *error = "Reflex.dll rejected the execution lifecycle (code " +
                            std::to_string(reflex_result) + ").";
        return false;
    }
    impl_->command_id = command_id;
    impl_->last_state = ModuleExecutionState::WaitingAccept;
    impl_->protocol_failed = false;
    impl_->protocol_error.clear();
    return true;
#else
    (void)plan; (void)command_id; (void)timing;
    if (error) *error = "Native DLL execution requires Windows.";
    return false;
#endif
}

bool NativeModuleRuntime::submit_action(Action action, Piece piece,
                                           std::uint64_t command_id,
                                           std::uint64_t state_version,
                                           const ModuleTiming& timing,
                                           std::string* error) {
#ifdef _WIN32
    if (!loaded() || command_id == 0 || state_version == 0) {
        if (error) *error = "Native modules are not initialized or the action identity is invalid.";
        return false;
    }
    if (impl_->last_state == ModuleExecutionState::WaitingAccept ||
        impl_->last_state == ModuleExecutionState::Running) {
        if (error) *error = "The previous native input action is still active.";
        return false;
    }

    std::array<std::uint32_t, 1> route{};
    TopbotMovementIntent intent{};
    intent.struct_size = sizeof(intent);
    intent.piece_type = static_cast<std::uint32_t>(piece);
    if (action == Action::Hold) {
        intent.use_hold = 1u;
    } else if (action == Action::HardDrop) {
        intent.append_hard_drop = 1u;
    } else if (action <= Action::RotateCCW) {
        route[0] = static_cast<std::uint32_t>(action);
        intent.route_count = 1u;
        intent.route_actions = route.data();
    } else {
        if (error) *error = "Unsupported calibrated movement action.";
        return false;
    }

    TopbotMovementConfig config{};
    config.struct_size = sizeof(config);
    config.default_hold_ms = timing.default_hold_ms;
    config.hold_key_ms = timing.hold_key_ms;
    config.i_rotation_hold_ms = timing.i_rotation_hold_ms;
    config.hard_drop_hold_ms = timing.hard_drop_hold_ms;
    config.inter_action_gap_ms = timing.inter_action_gap_ms;
    config.rotation_gap_ms = timing.rotation_gap_ms;
    config.post_rotation_settle_ms = timing.post_rotation_settle_ms;
    config.post_drop_settle_ms = timing.post_drop_settle_ms;

    std::array<TopbotInputPulse, 4> pulses{};
    std::uint32_t pulse_count = 0;
    const auto compiled = impl_->movement_compile(
        &intent, &config, pulses.data(), static_cast<std::uint32_t>(pulses.size()), &pulse_count);
    if (compiled != 0 || pulse_count != 1u) {
        if (error) *error = "Movement.dll failed to compile exactly one calibrated action pulse.";
        return false;
    }

    const std::uint32_t action_budget =
        pulses[0].hold_ms + pulses[0].gap_after_ms + 900u;
    const auto submitted = impl_->input_submit(impl_->input, command_id, pulses.data(), 1u);
    if (submitted != 0) {
        if (error) *error = "Input.dll rejected the calibrated action (code " +
                            std::to_string(submitted) + ").";
        return false;
    }
    const auto reflex = impl_->reflex_begin(
        impl_->reflex, command_id, state_version, 1u, action_budget);
    if (reflex != 0) {
        (void)impl_->input_cancel(impl_->input, command_id);
        if (error) *error = "Reflex.dll rejected the calibrated action (code " +
                            std::to_string(reflex) + ").";
        return false;
    }
    impl_->command_id = command_id;
    impl_->last_state = ModuleExecutionState::WaitingAccept;
    impl_->protocol_failed = false;
    impl_->protocol_error.clear();
    return true;
#else
    (void)action; (void)piece; (void)command_id; (void)state_version; (void)timing;
    if (error) *error = "Native DLL execution requires Windows.";
    return false;
#endif
}


bool NativeModuleRuntime::submit_actions(const std::vector<Action>& actions,
                                         Piece piece,
                                         std::uint64_t command_id,
                                         std::uint64_t state_version,
                                         const ModuleTiming& timing,
                                         std::string* error) {
#ifdef _WIN32
    if (!loaded() || command_id == 0 || state_version == 0) {
        if (error) *error = "Native modules are not initialized or the action-batch identity is invalid.";
        return false;
    }
    if (actions.empty() || actions.size() > 16u) {
        if (error) *error = "A calibrated action batch must contain between 1 and 16 movement actions.";
        return false;
    }
    if (impl_->last_state == ModuleExecutionState::WaitingAccept ||
        impl_->last_state == ModuleExecutionState::Running) {
        if (error) *error = "The previous native input sequence is still active.";
        return false;
    }

    std::array<std::uint32_t, 16> route{};
    for (std::size_t i = 0; i < actions.size(); ++i) {
        if (actions[i] > Action::RotateCCW) {
            if (error) *error = "Calibrated action batches may contain movement/rotation primitives only.";
            return false;
        }
        route[i] = static_cast<std::uint32_t>(actions[i]);
    }

    TopbotMovementIntent intent{};
    intent.struct_size = sizeof(intent);
    intent.piece_type = static_cast<std::uint32_t>(piece);
    intent.route_count = static_cast<std::uint32_t>(actions.size());
    intent.route_actions = route.data();

    TopbotMovementConfig config{};
    config.struct_size = sizeof(config);
    config.default_hold_ms = timing.default_hold_ms;
    config.hold_key_ms = timing.hold_key_ms;
    config.i_rotation_hold_ms = timing.i_rotation_hold_ms;
    config.hard_drop_hold_ms = timing.hard_drop_hold_ms;
    config.inter_action_gap_ms = timing.inter_action_gap_ms;
    config.rotation_gap_ms = timing.rotation_gap_ms;
    config.post_rotation_settle_ms = timing.post_rotation_settle_ms;
    config.post_drop_settle_ms = timing.post_drop_settle_ms;

    std::array<TopbotInputPulse, 32> pulses{};
    std::uint32_t pulse_count = 0;
    const auto compiled = impl_->movement_compile(
        &intent, &config, pulses.data(), static_cast<std::uint32_t>(pulses.size()), &pulse_count);
    if (compiled != 0 || pulse_count != actions.size()) {
        if (error) *error = "Movement.dll failed to compile the calibrated action batch.";
        return false;
    }

    std::uint64_t estimate_ms = 0;
    for (std::uint32_t i = 0; i < pulse_count; ++i)
        estimate_ms += pulses[i].hold_ms + pulses[i].gap_after_ms;
    if (estimate_ms > 4000u) {
        if (error) *error = "The bounded action batch exceeds its execution budget.";
        return false;
    }
    const auto timeout_ms = static_cast<std::uint32_t>(estimate_ms + 900u);
    const auto submitted = impl_->input_submit(
        impl_->input, command_id, pulses.data(), pulse_count);
    if (submitted != 0) {
        if (error) *error = "Input.dll rejected the calibrated action batch (code " +
                            std::to_string(submitted) + ").";
        return false;
    }
    const auto reflex = impl_->reflex_begin(
        impl_->reflex, command_id, state_version, pulse_count, timeout_ms);
    if (reflex != 0) {
        (void)impl_->input_cancel(impl_->input, command_id);
        if (error) *error = "Reflex.dll rejected the calibrated action batch (code " +
                            std::to_string(reflex) + ").";
        return false;
    }
    impl_->command_id = command_id;
    impl_->last_state = ModuleExecutionState::WaitingAccept;
    impl_->protocol_failed = false;
    impl_->protocol_error.clear();
    return true;
#else
    (void)actions; (void)piece; (void)command_id; (void)state_version; (void)timing;
    if (error) *error = "Native DLL action batches require Windows.";
    return false;
#endif
}

ModulePollResult NativeModuleRuntime::poll() {
    ModulePollResult result;
#ifdef _WIN32
    if (!loaded()) {
        result.state = ModuleExecutionState::Failed;
        result.error = "Native modules are not loaded.";
        return result;
    }
    TopbotInputEvent event{};
    event.struct_size = sizeof(event);
    for (;;) {
        const auto polled = impl_->input_poll(impl_->input, &event);
        if (polled <= 0) break;
        ++result.events_processed;
        result.last_event_type = event.type;
        result.last_pulse_index = event.pulse_index;
        result.platform_error = event.platform_error;
        if (event.command_id != impl_->command_id) continue;
        if (impl_->reflex_consume(impl_->reflex, &event) != 0) {
            impl_->protocol_failed = true;
            impl_->protocol_error = "Reflex.dll rejected an out-of-order input event.";
            (void)impl_->input_cancel(impl_->input, impl_->command_id);
            break;
        }
    }
    const auto raw_state = impl_->reflex_tick(impl_->reflex, steady_ms());
    result.state = static_cast<ModuleExecutionState>(raw_state);
    if (impl_->protocol_failed) {
        result.state = ModuleExecutionState::Failed;
        result.error = impl_->protocol_error;
    } else if (result.state == ModuleExecutionState::TimedOut) {
        (void)impl_->input_cancel(impl_->input, impl_->command_id);
        result.error = "Reflex deadline expired; input cancellation requested.";
    } else if (result.state == ModuleExecutionState::Failed) {
        result.error = "Input.dll reported a failed keyboard event.";
    } else if (result.state == ModuleExecutionState::Cancelled) {
        result.error = "Input sequence was cancelled.";
    }
    impl_->last_state = result.state;
#else
    result.state = ModuleExecutionState::Failed;
    result.error = "Native DLL execution requires Windows.";
#endif
    return result;
}

void NativeModuleRuntime::cancel() noexcept {
#ifdef _WIN32
    if (impl_ && impl_->input && impl_->command_id)
        (void)impl_->input_cancel(impl_->input, impl_->command_id);
#endif
}

void NativeModuleRuntime::release_all() noexcept {
#ifdef _WIN32
    if (impl_ && impl_->input) impl_->input_release(impl_->input);
#endif
}

void NativeModuleRuntime::heartbeat() noexcept {
#ifdef _WIN32
    if (impl_ && impl_->lifecycle) impl_->lifecycle_heartbeat(impl_->lifecycle);
#endif
}

bool NativeModuleRuntime::lifecycle_signal(LifecycleSignal signal, std::string* error) noexcept {
#ifdef _WIN32
    if (!impl_ || !impl_->lifecycle) {
        if (error) *error = "Lifecycle.dll is not initialized.";
        return false;
    }
    std::uint32_t event = TOPBOT_LIFECYCLE_REQUIRE_RECOVERY;
    switch (signal) {
    case LifecycleSignal::Start: event = TOPBOT_LIFECYCLE_START; break;
    case LifecycleSignal::Pause: event = TOPBOT_LIFECYCLE_PAUSE; break;
    case LifecycleSignal::RecoveryRequired: event = TOPBOT_LIFECYCLE_REQUIRE_RECOVERY; break;
    case LifecycleSignal::BeginShutdown: event = TOPBOT_LIFECYCLE_BEGIN_SHUTDOWN; break;
    case LifecycleSignal::FinishShutdown: event = TOPBOT_LIFECYCLE_FINISH_SHUTDOWN; break;
    }
    const auto result = impl_->lifecycle_transition(impl_->lifecycle, event);
    if (result != 0 && error) *error = "Lifecycle.dll rejected state transition (code " +
                                       std::to_string(result) + ").";
    return result == 0;
#else
    (void)signal;
    if (error) *error = "Lifecycle DLL requires Windows.";
    return false;
#endif
}

bool NativeModuleRuntime::lifecycle_recovery_required() const noexcept {
#ifdef _WIN32
    return impl_ && impl_->lifecycle &&
        impl_->lifecycle_state(impl_->lifecycle) == TOPBOT_LIFECYCLE_RECOVERY_REQUIRED;
#else
    return true;
#endif
}

bool NativeModuleRuntime::loaded() const noexcept {
#ifdef _WIN32
    return impl_ && impl_->input && impl_->reflex && impl_->input_dll &&
           impl_->movement_dll && impl_->reflex_dll && impl_->lifecycle_dll && impl_->lifecycle;
#else
    return false;
#endif
}

ModuleExecutionState NativeModuleRuntime::state() const noexcept {
    return impl_ ? impl_->last_state : ModuleExecutionState::Failed;
}

} // namespace topbot
