#include "topbot/live_runtime.hpp"

#include "topbot/diagnostics.hpp"
#include "topbot/planner.hpp"
#include "topbot/state_manager.hpp"
#include "topbot/vision.hpp"
#include "topbot/win32_capture.hpp"
#include "topbot/module_runtime.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <exception>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#endif

namespace topbot {
namespace {

using Clock = std::chrono::steady_clock;

SearchConfig make_search_config(const LiveConfig& config) {
    SearchConfig search;
    search.depth = std::max(1, config.search_depth);
    search.beam_width = std::max(1, config.beam_width);
    search.strategy = Strategy::Tetris;
    search.hold_enabled = config.allow_hold;
    search.use_top_evaluator = config.use_top_evaluator;
    search.require_direct_harddrop_for_root = true;
    return search;
}

std::optional<Piece> parse_hold(const std::optional<char>& value) {
    if (!value) return std::nullopt;
    return piece_from_char(*value);
}

std::string queue_text(const std::vector<Piece>& queue) {
    std::string result;
    for (const auto p : queue) result.push_back(to_char(p));
    return result.empty() ? "(unknown)" : result;
}

std::filesystem::path log_path() {
#ifdef _WIN32
    std::wstring buffer(32768, L'\0');
    const DWORD size = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (size > 0 && size < buffer.size()) {
        buffer.resize(size);
        return std::filesystem::path(buffer).parent_path() / L"topbot_live.log";
    }
#endif
    return std::filesystem::current_path() / "topbot_live.log";
}

GameState future_state_after(const GameState& before, const Plan& plan) {
    GameState after = before;
    after.board = plan.predicted_transition.board_after_clear;
    after.back_to_back = plan.predicted_transition.back_to_back;
    after.combo = plan.predicted_transition.combo;
    after.hold = plan.hold_after;
    if (plan.queue_after.empty()) {
        after.current_piece.reset();
        after.next_queue.clear();
    } else {
        after.current_piece = plan.queue_after.front();
        after.next_queue.assign(plan.queue_after.begin() + 1, plan.queue_after.end());
    }
    after.version = before.version + 1;
    return after;
}

std::string plan_description(const Plan& plan) {
    std::ostringstream out;
    out << (plan.use_hold ? "HOLD" : "KEEP") << " play=" << to_char(plan.action_piece)
        << " r=" << plan.placement.state.rotation
        << " x=" << plan.placement.state.x
        << " y=" << plan.placement.state.y
        << " score=" << plan.score << " route=";
    for (const auto action : plan.placement.route) out << to_string(action) << ' ';
    return out.str();
}

constexpr int kVkF8 = 0x77;
constexpr int kVkF9 = 0x78;
constexpr int kVkF10 = 0x79;

bool key_pressed_edge(int vk, bool& previous) {
#ifdef _WIN32
    const bool current = (GetAsyncKeyState(vk) & 0x8000) != 0;
    const bool edge = current && !previous;
    previous = current;
    return edge;
#else
    (void)vk;
    previous = false;
    return false;
#endif
}

void set_dpi_awareness() {
#ifdef _WIN32
    SetProcessDPIAware();
#endif
}

class PreviewScanner {
public:
    ~PreviewScanner() { stop(); }

    void start(const std::wstring& title_token) {
        if (active_.load()) return;
        if (worker_.joinable()) worker_.join();
        stop_requested_.store(false);
        active_.store(true);
        worker_ = std::thread([this, title_token] {
            try {
                Win32WindowCapture capture(title_token);
                std::string error;
                if (!capture.locate(&error)) { active_.store(false); return; }
                BoardRecognizer recognizer;
                while (!stop_requested_.load()) {
                    Frame frame;
                    if (capture.capture(frame, nullptr)) {
                        auto queue = recognizer.read_queue(frame);
                        if (!queue.empty()) {
                            std::lock_guard<std::mutex> lock(mutex_);
                            latest_queue_ = std::move(queue);
                            latest_sequence_ = frame.sequence;
                        }
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(80));
                }
            } catch (...) {
                // Preview acquisition is advisory. It must never terminate the Host or input modules.
            }
            active_.store(false);
        });
    }

    void stop() noexcept {
        stop_requested_.store(true);
        if (worker_.joinable()) worker_.join();
        active_.store(false);
    }

    bool take_latest(std::vector<Piece>& queue) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (latest_sequence_ == 0 || latest_sequence_ == consumed_sequence_) return false;
        consumed_sequence_ = latest_sequence_;
        queue = latest_queue_;
        return true;
    }

private:
    std::atomic<bool> stop_requested_{false};
    std::atomic<bool> active_{false};
    std::mutex mutex_;
    std::thread worker_;
    std::vector<Piece> latest_queue_;
    std::uint64_t latest_sequence_{0};
    std::uint64_t consumed_sequence_{0};
};

void print_snapshot(const Frame& frame, const BoardRecognizer& recognizer) {
    const auto board = recognizer.read_board(frame);
    const auto queue = recognizer.read_queue(frame);
    std::cout << "\n[Vision] frame=" << frame.sequence << " size="
              << frame.width << 'x' << frame.height << " board_cells="
              << board.occupied_count() << " next=" << queue_text(queue) << "\n"
              << board.render() << "\n";
}

void launch_preplan(std::future<std::optional<Plan>>& future,
                    const GameState& predicted_state,
                    const SearchConfig& config) {
    // A detached promise worker avoids std::async's future-destructor blocking
    // if a slow preplan must be abandoned in favour of a synchronous fallback.
    auto promise = std::make_shared<std::promise<std::optional<Plan>>>();
    future = promise->get_future();
    std::thread([promise, predicted_state, config]() {
        try {
            Planner planner(config);
            promise->set_value(planner.plan(predicted_state));
        } catch (...) {
            try { promise->set_exception(std::current_exception()); } catch (...) {}
        }
    }).detach();
}


} // namespace

int run_live_bot(const LiveConfig& config) {
    set_dpi_awareness();
    Win32WindowCapture capture(config.window_title_token);
    std::string error;
    if (!capture.locate(&error)) {
        std::cerr << error << "\n";
        return 2;
    }

    NativeModuleRuntime modules;
    if (!modules.load(capture.native_handle(), &error)) {
        std::cerr << "Native module initialization failed: " << error << "\n";
        return 3;
    }

    BoardRecognizer recognizer;
    PreviewScanner preview_scanner;
    DiagnosticLog diagnostics(log_path());
    const SearchConfig search_config = make_search_config(config);
    const Planner planner(search_config);
    ModuleTiming movement_timing{};
    movement_timing.default_hold_ms = static_cast<std::uint32_t>(std::clamp(config.key_hold_ms, 8, 80));
    movement_timing.hold_key_ms = static_cast<std::uint32_t>(std::clamp(config.hold_key_ms, 8, 100));
    movement_timing.i_rotation_hold_ms = static_cast<std::uint32_t>(std::clamp(config.i_rotation_key_ms, 12, 100));

    std::cout << "TO-P Bot native modular runtime 0.3\n"
              << "F9 start/pause | F8 manual vision dump | F10 exit\n"
              << "Modules: Input / Movement / Reflex (ABI v1)\n"
              << "Start from a fresh single-player game with an empty field. HOLD initial="
              << (config.initial_hold ? std::string(1, *config.initial_hold) : "empty") << "\n"
              << "The first piece is bootstrapped visually. Next preview is read asynchronously;\n"
              << "per-action movement and lock progression are model/event driven, not screenshot gated.\n"
              << "Log: topbot_live.log (next to the executable)\n";

    bool running = false;
    bool recovery_latched = false;
    bool previous_f9 = false, previous_f8 = false, previous_f10 = false;
    bool initialized = false;
    bool preplan_valid = false;
    std::optional<StateManager> manager;
    std::optional<Plan> pending_lock_plan;
    std::optional<GameState> pending_next_state;
    std::optional<PieceState> current_spawn_state;
    std::future<std::optional<Plan>> preplan_future;
    std::uint64_t next_command_id = 1;
    std::uint64_t pieces_played = 0;
    std::uint64_t lines_total = 0;
    std::int64_t predicted_game_points = 0;
    std::uint64_t last_preview_warning_version = 0;

    while (true) {
        modules.heartbeat();
        if (running && modules.lifecycle_recovery_required()) {
            modules.release_all();
            running = false;
            recovery_latched = true;
            preview_scanner.stop();
            const GameState snapshot = manager ? manager->state() : GameState{};
            diagnostics.event("lifecycle_watchdog_recovery", snapshot,
                "Host heartbeat expired; lifecycle supervisor cancelled further execution");
            std::cout << "Lifecycle watchdog tripped; input cancelled and recovery latched.\n";
        }

        // Drain native input events before handling hotkeys. The Host remains responsive
        // while the Input DLL owns the actual press/hold/release timing.
        if (pending_lock_plan) {
            const auto update = modules.poll();
            if (update.events_processed != 0) {
                diagnostics.event("input_events_drained", manager->state(),
                    "command_id=" + std::to_string(next_command_id - 1) +
                    " count=" + std::to_string(update.events_processed) +
                    " last_event=" + std::to_string(update.last_event_type) +
                    " pulse=" + std::to_string(update.last_pulse_index));
            }

            if (update.state == ModuleExecutionState::Completed) {
                if (!pending_next_state || !pending_lock_plan) {
                    diagnostics.event("reflex_state_invalid", manager->state(),
                                      "input completed without a pending placement");
                    modules.release_all();
                    running = false;
                    recovery_latched = true;
                    (void)modules.lifecycle_signal(LifecycleSignal::RecoveryRequired);
                } else if (!manager->commit_lock(*pending_lock_plan, &error)) {
                    diagnostics.event("predicted_commit_rejected", manager->state(), error);
                    std::cout << "Predicted lock commit rejected: " << error << "; paused.\n";
                    modules.release_all();
                    running = false;
                    recovery_latched = true;
                    (void)modules.lifecycle_signal(LifecycleSignal::RecoveryRequired);
                } else {
                    ++pieces_played;
                    const auto& transition = pending_lock_plan->predicted_transition;
                    lines_total += static_cast<std::uint64_t>(transition.lines_cleared);
                    predicted_game_points += transition.points;
                    const auto& committed = manager->state();
                    const bool model_handoff_matches =
                        committed.board == pending_next_state->board &&
                        committed.current_piece == pending_next_state->current_piece &&
                        committed.next_queue == pending_next_state->next_queue &&
                        committed.hold == pending_next_state->hold &&
                        committed.back_to_back == pending_next_state->back_to_back &&
                        committed.combo == pending_next_state->combo &&
                        committed.version == pending_next_state->version;
                    if (!model_handoff_matches) {
                        diagnostics.event("model_handoff_mismatch", committed,
                            "StateManager commit differs from the previously generated predicted next state");
                        std::cout << "Internal model handoff mismatch; stopping before the next piece.\n";
                        running = false;
                        recovery_latched = true;
                        (void)modules.lifecycle_signal(LifecycleSignal::RecoveryRequired);
                        modules.release_all();
                    }

                    std::ostringstream message;
                    message << plan_description(*pending_lock_plan)
                            << " lines=" << transition.lines_cleared
                            << " predicted_game_points=" << transition.points
                            << " predicted_total_game_points=" << predicted_game_points
                            << " lock_basis=input_sequence_completed";
                    diagnostics.event("predicted_lock_committed", committed, message.str());

                    std::cout << "Predicted lock v" << committed.version
                              << " piece=" << to_char(pending_lock_plan->action_piece)
                              << " lines=" << transition.lines_cleared
                              << " game_points+=" << transition.points
                              << " predicted_game_points=" << predicted_game_points
                              << " board_cells=" << committed.board.occupied_count()
                              << " HOLD=" << (committed.hold ? std::string(1, to_char(*committed.hold)) : "-")
                              << " total_lines=" << lines_total
                              << " (model prediction; not an external game-score read)\n";

                    if (committed.current_piece) {
                        current_spawn_state = PieceState{
                            *committed.current_piece, 0, kSpawnX, kSpawnY, false
                        };
                    } else {
                        current_spawn_state.reset();
                    }
                    pending_lock_plan.reset();
                    pending_next_state.reset();
                }
            } else if (update.state == ModuleExecutionState::Cancelled ||
                       update.state == ModuleExecutionState::Failed ||
                       update.state == ModuleExecutionState::TimedOut) {
                const std::string reason = update.error.empty()
                    ? "native reflex sequence did not complete" : update.error;
                diagnostics.event("reflex_execution_failed", manager->state(), reason);
                std::cout << "Reflex execution failed: " << reason
                          << "; state is uncertain, paused for a fresh game.\n";
                modules.release_all();
                running = false;
                recovery_latched = true;
                (void)modules.lifecycle_signal(LifecycleSignal::RecoveryRequired);
                preplan_valid = false;
            }
        }

        if (key_pressed_edge(kVkF10, previous_f10)) {
            std::cout << "Exit requested.\n";
            (void)modules.lifecycle_signal(LifecycleSignal::BeginShutdown);
            modules.release_all();
            preview_scanner.stop();
            (void)modules.lifecycle_signal(LifecycleSignal::FinishShutdown);
            return 0;
        }

        if (key_pressed_edge(kVkF8, previous_f8)) {
            Frame frame;
            if (capture.capture(frame, &error)) print_snapshot(frame, recognizer);
            else std::cout << "Manual vision capture failed: " << error << "\n";
        }

        if (key_pressed_edge(kVkF9, previous_f9)) {
            if (running) {
                if (pending_lock_plan) {
                    modules.release_all();
                    recovery_latched = true;
                    (void)modules.lifecycle_signal(LifecycleSignal::RecoveryRequired);
                    std::cout << "Pause requested during an active motor sequence; recovery is latched.\n";
                } else {
                    (void)modules.lifecycle_signal(LifecycleSignal::Pause);
                    std::cout << ">> PAUSED\n";
                }
                running = false;
                preview_scanner.stop();
                modules.release_all();
            } else if (recovery_latched) {
                std::cout << "Recovery is latched: this process will not continue from an uncertain state. "
                             "Exit with F10 and restart on a fresh single-player game.\n";
            } else if (!capture.bring_to_front(&error)) {
                std::cout << "Cannot start: " << error << "\n";
            } else {
                if (!modules.lifecycle_signal(LifecycleSignal::Start, &error)) {
                    std::cout << "Lifecycle start rejected: " << error << "\n";
                    continue;
                }
                running = true;
                preview_scanner.start(config.window_title_token);
                std::cout << ">> RUN\n";
            }
        }

        if (!running) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            continue;
        }

        if (!capture.is_foreground()) {
            std::cout << "Game window lost foreground; input cancelled and state recovery latched.\n";
            modules.release_all();
            running = false;
            recovery_latched = true;
            (void)modules.lifecycle_signal(LifecycleSignal::RecoveryRequired);
            preview_scanner.stop();
            continue;
        }

        // Queue preview is a low-frequency asynchronous feed only. It extends a trusted
        // queue prefix, but never moves the active piece, confirms a lock, or gates a keypress.
        if (initialized) {
            std::vector<Piece> preview;
            if (preview_scanner.take_latest(preview)) {
                std::string queue_error;
                if (!manager->refresh_next_queue(preview, &queue_error) &&
                    last_preview_warning_version != manager->state().version) {
                    diagnostics.event("preview_feed_not_accepted", manager->state(), queue_error);
                    last_preview_warning_version = manager->state().version;
                }
            }
        }

        if (!initialized) {
            Frame frame;
            if (!capture.capture(frame, &error)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(config.poll_interval_ms));
                continue;
            }
            const Board observed_board = recognizer.read_board(frame);
            const auto visible_queue = recognizer.read_queue(frame);
            const auto initial_piece = recognizer.identify_initial_piece_by_color(frame, observed_board);
            if (!initial_piece) {
                std::cout << "Waiting for a clearly visible first piece in the spawn area...\n";
                std::this_thread::sleep_for(std::chrono::milliseconds(30));
                continue;
            }
            const auto initial_spawn = recognizer.detect_trusted_spawn(
                frame, observed_board, Board{}, *initial_piece);
            if (!initial_spawn || visible_queue.empty()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                continue;
            }

            GameState initial;
            initial.board = Board{};
            initial.current_piece = *initial_piece;
            initial.next_queue = visible_queue;
            initial.hold = parse_hold(config.initial_hold);
            initial.version = 1;
            manager.emplace(std::move(initial));
            current_spawn_state = initial_spawn->state;
            initialized = true;
            preview_scanner.start(config.window_title_token);
            diagnostics.event("game_initialized", manager->state(),
                "bootstrap uses initial active-piece color and Next preview; subsequent progression is model/event driven");
            std::cout << "Initialized: current=" << to_char(*initial_piece)
                      << " Next=" << queue_text(visible_queue)
                      << " spawn_offset=" << (initial_spawn->state.y - kSpawnY) << "\n";
            continue;
        }

        // Only one motor command may own the input device at a time.
        if (pending_lock_plan) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            continue;
        }

        const auto& game_state = manager->state();
        if (!game_state.current_piece) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            continue;
        }

        std::optional<Plan> selected_plan;
        if (preplan_valid && preplan_future.valid()) {
            if (preplan_future.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
                try {
                    selected_plan = preplan_future.get();
                } catch (const std::exception& ex) {
                    diagnostics.event("preplan_exception", game_state, ex.what());
                    std::cout << "Background preplan failed: " << ex.what() << "\n";
                } catch (...) {
                    diagnostics.event("preplan_exception", game_state, "unknown background planning exception");
                }
                preplan_valid = false;
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
        }

        if (selected_plan && (selected_plan->based_on_version != game_state.version ||
                              selected_plan->root_spawn_piece != *game_state.current_piece)) {
            diagnostics.event("stale_preplan", game_state,
                              "preplan version or root piece mismatch; discarded");
            selected_plan.reset();
        }
        if (!selected_plan) selected_plan = planner.plan(game_state, current_spawn_state);
        if (!selected_plan) {
            diagnostics.event("no_plan", game_state,
                              "planner returned no legal placement; paused instead of issuing an unverified route");
            std::cout << "No legal placement for current state; paused.\n";
            running = false;
            recovery_latched = true;
            (void)modules.lifecycle_signal(LifecycleSignal::RecoveryRequired);
            preview_scanner.stop();
            continue;
        }

        Plan plan = *selected_plan;
        auto route_start_for = [&](const Plan& candidate) {
            if (!candidate.use_hold && current_spawn_state &&
                current_spawn_state->piece == candidate.action_piece)
                return *current_spawn_state;
            return PieceState{candidate.action_piece, 0, kSpawnX, kSpawnY, false};
        };
        auto verified_route = harddrop_route(
            game_state.board, plan.action_piece, route_start_for(plan), plan.placement);
        if (!verified_route) {
            selected_plan = planner.plan(game_state, current_spawn_state);
            if (selected_plan) {
                plan = *selected_plan;
                verified_route = harddrop_route(
                    game_state.board, plan.action_piece, route_start_for(plan), plan.placement);
            }
        }
        if (!verified_route) {
            diagnostics.event("unsupported_route", game_state,
                              "no rule-verified hard-drop route from the model spawn state; no input sent");
            std::cout << "No verified route from the model spawn state; paused.\n";
            running = false;
            recovery_latched = true;
            (void)modules.lifecycle_signal(LifecycleSignal::RecoveryRequired);
            preplan_valid = false;
            preview_scanner.stop();
            continue;
        }
        plan.placement.route = *verified_route;

        if (modules.lifecycle_recovery_required()) {
            modules.release_all();
            running = false;
            recovery_latched = true;
            preplan_valid = false;
            (void)modules.lifecycle_signal(LifecycleSignal::RecoveryRequired);
            preview_scanner.stop();
            diagnostics.event("lifecycle_watchdog_recovery", game_state,
                "watchdog expired during planning; no input batch was submitted");
            continue;
        }

        const GameState predicted_next = future_state_after(game_state, plan);
        if (!predicted_next.current_piece) {
            // Never execute the last known piece when the following current piece is unknown.
            // The asynchronous Next scanner must first extend the trusted queue.
            std::this_thread::sleep_for(std::chrono::milliseconds(12));
            continue;
        }

        std::cout << "Plan #" << (pieces_played + 1) << ": " << plan_description(plan) << "\n";
        if (plan.normal_score && plan.hold_score) {
            std::cout << "  HOLD planner_score normal=" << *plan.normal_score
                      << " swap=" << *plan.hold_score
                      << " threshold=" << plan.hold_min_diff
                      << " -> " << (plan.use_hold ? "use" : "keep") << "\n";
        }
        std::cout << "  predicted game points for this lock="
                  << plan.predicted_transition.points
                  << " lines=" << plan.predicted_transition.lines_cleared << "\n";

        // Start the next decision while the current input sequence runs asynchronously.
        preplan_valid = false;
        launch_preplan(preplan_future, predicted_next, search_config);
        preplan_valid = true;

        if (!modules.submit_placement(plan, next_command_id++, movement_timing, &error)) {
            diagnostics.event("input_batch_rejected", game_state, error);
            std::cout << "Input batch rejected: " << error << "; paused.\n";
            modules.release_all();
            running = false;
            recovery_latched = true;
            (void)modules.lifecycle_signal(LifecycleSignal::RecoveryRequired);
            preplan_valid = false;
            preview_scanner.stop();
            continue;
        }

        pending_lock_plan = plan;
        pending_next_state = predicted_next;
        current_spawn_state.reset();
        diagnostics.event("input_batch_submitted", game_state,
            plan_description(plan) + " state_version=" + std::to_string(plan.based_on_version));
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}


} // namespace topbot