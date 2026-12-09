#include "topbot/live_runtime.hpp"

#include "topbot/diagnostics.hpp"
#include "topbot/board.hpp"
#include "topbot/planner.hpp"
#include "topbot/state_manager.hpp"
#include "topbot/vision.hpp"
#include "topbot/win32_capture.hpp"
#include "topbot/module_runtime.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <utility>
#include <deque>
#include <filesystem>
#include <fstream>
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



class AsyncCalibrationTrace {
public:
    explicit AsyncCalibrationTrace(const std::filesystem::path& path)
        : worker_([this, path] {
            std::ofstream out(path, std::ios::out | std::ios::app);
            for (;;) {
                std::string line;
                {
                    std::unique_lock<std::mutex> lock(mutex_);
                    cv_.wait(lock, [this] { return stopping_ || !lines_.empty(); });
                    if (lines_.empty() && stopping_) break;
                    line = std::move(lines_.front());
                    lines_.pop_front();
                }
                if (out) {
                    out << line << '\n';
                    out.flush();
                }
            }
        }) {}

    ~AsyncCalibrationTrace() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
        }
        cv_.notify_one();
        if (worker_.joinable()) worker_.join();
    }

    void write(std::string line) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            lines_.push_back(std::move(line));
        }
        cv_.notify_one();
    }

private:
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<std::string> lines_;
    bool stopping_{false};
    std::thread worker_;
};

Board settled_board_without_active(const Board& observed, const PieceState& active) {
    Board settled = observed;
    for (const auto local : shape(active.piece, active.rotation)) {
        const int x = active.x + local.x;
        const int y = active.y + local.y;
        if (x >= 0 && x < kBoardWidth && y >= kHiddenRows && y < kBoardHeight)
            settled.rows[static_cast<std::size_t>(y)] &=
                static_cast<std::uint16_t>(~(1u << x));
    }
    return settled;
}

std::string calibration_record(std::uint64_t step, Action action,
                               const char* result, const PieceState* state,
                               std::int64_t elapsed_us, const Board& board) {
    std::ostringstream out;
    out << "[Verify] step=" << step
        << " action=" << to_string(action)
        << " result=" << result
        << " elapsed_us=" << elapsed_us
        << " budget_us=10000";
    if (state) {
        out << " active=" << to_char(state->piece)
            << " x=" << state->x << " y=" << state->y
            << " r=" << state->rotation;
    }
    out << "\n" << board.render();
    return out.str();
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
    auto calibration_path = log_path();
    calibration_path.replace_filename("topbot_live_calibration.log");
    AsyncCalibrationTrace calibration_trace(calibration_path);

    const SearchConfig search_config = make_search_config(config);
    const Planner planner(search_config);
    ModuleTiming base_timing{};
    base_timing.default_hold_ms = static_cast<std::uint32_t>(std::clamp(config.key_hold_ms, 8, 80));
    base_timing.hold_key_ms = static_cast<std::uint32_t>(std::clamp(config.hold_key_ms, 8, 100));
    base_timing.i_rotation_hold_ms = static_cast<std::uint32_t>(std::clamp(config.i_rotation_key_ms, 12, 100));
    base_timing.inter_action_gap_ms = 6;
    base_timing.rotation_gap_ms = 6;
    base_timing.post_rotation_settle_ms = 8;
    base_timing.post_drop_settle_ms = 90;

    std::cout << "TO-P Bot calibrated closed-loop runtime 0.4\n"
              << "F9 start/pause | F8 manual vision dump | F10 exit\n"
              << "Control: one key action -> fresh board sample -> active-piece localization -> replan\n"
              << "Verification budget: 10ms per accepted sample (capture + recognition + decision)\n"
              << "Calibration log: topbot_live_calibration.log\n"
              << "GPU note: board matching uses CPU bitboards; the current GDI capture path does not use the RTX 3070.\n"
              << "Start from a fresh single-player game with an empty field. HOLD initial="
              << (config.initial_hold ? std::string(1, *config.initial_hold) : "empty") << "\n"
              << "Main log: topbot_live.log\n";

    bool running = false;
    bool recovery_latched = false;
    bool previous_f9 = false, previous_f8 = false, previous_f10 = false;
    bool initialized = false;
    bool hold_used_for_piece = false;
    bool input_inflight = false;
    bool verification_pending = false;
    bool verification_overrun_latched = false;
    std::optional<StateManager> manager;
    std::optional<Plan> active_plan;
    std::optional<GameState> expected_after_lock;
    std::optional<PieceState> active_piece_state;
    std::optional<Action> pending_action;
    std::optional<PieceState> pending_before_state;
    std::optional<std::vector<Action>> verified_route_after_sample;
    bool verified_route_ready = false;
    std::uint64_t next_command_id = 1;
    std::uint64_t pieces_played = 0;
    std::uint64_t lines_total = 0;
    std::int64_t predicted_game_points = 0;
    std::uint64_t verification_step = 0;
    std::uint64_t last_preview_warning_version = 0;
    int no_motion_samples = 0;
    Action last_verified_action = Action::Left;
    std::uint32_t horizontal_tap_ms = base_timing.default_hold_ms;
    std::uint32_t rotation_tap_ms = std::max<std::uint32_t>(20, base_timing.default_hold_ms);
    std::uint32_t hold_tap_ms = base_timing.hold_key_ms;
    std::uint32_t hard_drop_tap_ms = base_timing.hard_drop_hold_ms;
    Frame frame_buffer; // reusable RGB buffer; avoids a 1.4MB allocation per verification

    auto signal_recovery = [&](const std::string& reason) {
        modules.release_all();
        running = false;
        recovery_latched = true;
        preview_scanner.stop();
        if (manager) diagnostics.event("calibration_recovery_required", manager->state(), reason);
        (void)modules.lifecycle_signal(LifecycleSignal::RecoveryRequired);
        std::cout << reason << "\n";
    };

    auto submit_one_action = [&](Action action) -> bool {
        if (!manager || !active_plan || !active_piece_state) return false;
        ModuleTiming timing = base_timing;
        if (action == Action::Left || action == Action::Right)
            timing.default_hold_ms = horizontal_tap_ms;
        else if (action == Action::RotateCW || action == Action::RotateCCW) {
            timing.default_hold_ms = rotation_tap_ms;
            timing.i_rotation_hold_ms = rotation_tap_ms;
        } else if (action == Action::Hold) {
            timing.hold_key_ms = hold_tap_ms;
        } else if (action == Action::HardDrop) {
            timing.hard_drop_hold_ms = hard_drop_tap_ms;
        }

        const auto command_id = next_command_id++;
        if (!modules.submit_action(action, active_plan->action_piece, command_id,
                                   manager->state().version, timing, &error)) {
            diagnostics.event("calibrated_action_rejected", manager->state(),
                              "action=" + to_string(action) + " error=" + error);
            return false;
        }
        pending_action = action;
        pending_before_state = active_piece_state;
        input_inflight = true;
        verification_pending = false;
        verified_route_ready = false;
        verified_route_after_sample.reset();
        no_motion_samples = 0;
        return true;
    };

    while (true) {
        modules.heartbeat();

        if (running && modules.lifecycle_recovery_required()) {
            signal_recovery("Lifecycle watchdog expired; no further movement will be sent.");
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
                if (input_inflight || verification_pending || active_plan) {
                    signal_recovery("Pause requested during a calibrated piece cycle; the current piece state is uncertain.");
                } else {
                    (void)modules.lifecycle_signal(LifecycleSignal::Pause);
                    running = false;
                    preview_scanner.stop();
                    modules.release_all();
                    std::cout << ">> PAUSED\n";
                }
            } else if (recovery_latched) {
                std::cout << "Recovery is latched. Exit with F10 and start a fresh game before restarting.\n";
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
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }
        if (!capture.is_foreground()) {
            signal_recovery("Game window lost foreground; the calibrated controller will not send more input.");
            continue;
        }

        if (initialized && manager) {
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
            Frame& frame = frame_buffer;
            const auto capture_begin = Clock::now();
            if (!capture.capture(frame, &error)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(config.poll_interval_ms));
                continue;
            }
            const Board observed_board = recognizer.read_board(frame);
            const auto visible_queue = recognizer.read_queue(frame);
            const auto initial_piece = recognizer.identify_initial_piece_by_color(frame, observed_board);
            if (!initial_piece) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }
            const auto initial_spawn = recognizer.detect_trusted_spawn(
                frame, observed_board, Board{}, *initial_piece);
            if (!initial_spawn || visible_queue.empty()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }

            GameState initial;
            initial.board = Board{};
            initial.current_piece = *initial_piece;
            initial.next_queue = visible_queue;
            initial.hold = parse_hold(config.initial_hold);
            initial.version = 1;
            manager.emplace(std::move(initial));
            active_piece_state = initial_spawn->state;
            initialized = true;
            preview_scanner.start(config.window_title_token);
            const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
                Clock::now() - capture_begin).count();
            calibration_trace.write("[Init] piece=" + std::string(1, to_char(*initial_piece)) +
                " next=" + queue_text(visible_queue) + " capture_recognition_us=" +
                std::to_string(elapsed) + "\n" + observed_board.render());
            diagnostics.event("game_initialized", manager->state(),
                "closed-loop controller bootstrapped from active-piece color and Next preview");
            std::cout << "Initialized: current=" << to_char(*initial_piece)
                      << " Next=" << queue_text(visible_queue)
                      << " spawn_x=" << initial_spawn->state.x
                      << " spawn_y=" << initial_spawn->state.y << "\n";
            continue;
        }

        if (input_inflight) {
            const auto update = modules.poll();
            if (update.state == ModuleExecutionState::Completed) {
                input_inflight = false;
                verification_pending = true;
            } else if (update.state == ModuleExecutionState::Cancelled ||
                       update.state == ModuleExecutionState::Failed ||
                       update.state == ModuleExecutionState::TimedOut) {
                signal_recovery("Calibrated input failed: " + update.error);
                continue;
            }
            if (input_inflight) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
        }

        if (verification_pending && pending_action && active_plan && manager) {
            const auto check_begin = Clock::now();
            Frame& frame = frame_buffer;
            if (!capture.capture(frame, &error)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }

            const Board observed_board = recognizer.read_board(frame);
            std::optional<PieceState> detected;
            Board actual_settled{};
            BoardDifference lock_difference{};
            const bool is_drop = *pending_action == Action::HardDrop;

            if (is_drop) {
                if (expected_after_lock && expected_after_lock->current_piece) {
                    detected = recognizer.detect_active_piece(
                        frame, observed_board, expected_after_lock->board,
                        *expected_after_lock->current_piece,
                        PieceState{*expected_after_lock->current_piece, 0, kSpawnX, kSpawnY, false});
                    if (detected) {
                        actual_settled = settled_board_without_active(observed_board, *detected);
                        lock_difference = compare_boards(expected_after_lock->board, actual_settled);
                    }
                }
            } else {
                detected = recognizer.detect_active_piece(
                    frame, observed_board, manager->state().board,
                    active_plan->action_piece, active_piece_state);
            }

            const auto elapsed_us = std::chrono::duration_cast<std::chrono::microseconds>(
                Clock::now() - check_begin).count();
            ++verification_step;

            // A sample that exceeds 10ms is not accepted as a control observation.
            // The controller holds position and takes another sample; it never
            // compensates using a stale or over-budget position estimate.
            if (elapsed_us > 10000) {
                calibration_trace.write(calibration_record(
                    verification_step, *pending_action, "budget_overrun_recheck",
                    detected ? &*detected : nullptr, elapsed_us, observed_board));
                std::this_thread::sleep_for(std::chrono::milliseconds(4));
                continue;
            }

            if (!detected) {
                calibration_trace.write(calibration_record(
                    verification_step, *pending_action, "active_piece_not_localized",
                    nullptr, elapsed_us, observed_board));
                std::this_thread::sleep_for(std::chrono::milliseconds(4));
                continue;
            }

            if (is_drop) {
                if (!expected_after_lock || !manager->commit_lock_observed(
                        *active_plan, actual_settled, &error)) {
                    calibration_trace.write(calibration_record(
                        verification_step, *pending_action, "observed_lock_commit_rejected",
                        &*detected, elapsed_us, observed_board));
                    signal_recovery("The next piece was recognized, but the observed lock could not be committed: " + error);
                    continue;
                }

                ++pieces_played;
                const auto transition = active_plan->predicted_transition;
                lines_total += static_cast<std::uint64_t>(transition.lines_cleared);
                predicted_game_points += transition.points;
                active_piece_state = *detected;
                active_piece_state->last_action_rotation = false;
                const auto& committed = manager->state();

                std::ostringstream result;
                result << "lock_visual_confirmed"
                       << " board_match=" << (lock_difference.equal() ? 1 : 0)
                       << " missing=" << lock_difference.missing_cells
                       << " added=" << lock_difference.added_cells
                       << " predicted_lines=" << transition.lines_cleared
                       << " predicted_points=" << transition.points;
                calibration_trace.write(calibration_record(
                    verification_step, *pending_action, result.str().c_str(),
                    &*active_piece_state, elapsed_us, observed_board));
                diagnostics.event(lock_difference.equal() ? "lock_visual_confirmed" : "lock_visual_reconciled",
                    committed,
                    "next active piece detected; adopted actual settled board; expected_missing=" +
                    std::to_string(lock_difference.missing_cells) +
                    " expected_added=" + std::to_string(lock_difference.added_cells));
                std::cout << "Lock verified #" << pieces_played
                          << " next=" << to_char(*committed.current_piece)
                          << " board_cells=" << committed.board.occupied_count()
                          << " predicted_points=" << predicted_game_points
                          << " visual_diff=" << lock_difference.missing_cells << "/"
                          << lock_difference.added_cells
                          << " total_lines=" << lines_total << "\n";

                active_plan.reset();
                expected_after_lock.reset();
                pending_action.reset();
                pending_before_state.reset();
                verification_pending = false;
                hold_used_for_piece = false;
                no_motion_samples = 0;
                continue;
            }

            const Action completed_action = *pending_action;
            last_verified_action = completed_action;
            const PieceState before = pending_before_state.value_or(*detected);
            detected->last_action_rotation =
                completed_action == Action::RotateCW || completed_action == Action::RotateCCW;

            // Gravity may advance y between input and capture. Decide whether
            // the requested primitive took effect using its own coordinate:
            // x for horizontal movement, rotation for rotation.
            const bool no_effect =
                ((completed_action == Action::Left || completed_action == Action::Right) &&
                 detected->x == before.x) ||
                ((completed_action == Action::RotateCW || completed_action == Action::RotateCCW) &&
                 detected->rotation == before.rotation);
            if (no_effect && completed_action != Action::Hold) {
                ++no_motion_samples;
                if (no_motion_samples < 2) {
                    calibration_trace.write(calibration_record(
                        verification_step, completed_action, "awaiting_second_stationary_sample",
                        &*detected, elapsed_us, observed_board));
                    // Wait for a new display refresh before concluding that a tap did nothing.
                    // This wait is not part of the bounded CPU-side verification sample.
                    std::this_thread::sleep_for(std::chrono::milliseconds(16));
                    continue;
                }
                if (completed_action == Action::Left || completed_action == Action::Right)
                    horizontal_tap_ms = std::min<std::uint32_t>(36u, horizontal_tap_ms + 2u);
                else if (completed_action == Action::RotateCW || completed_action == Action::RotateCCW)
                    rotation_tap_ms = std::min<std::uint32_t>(48u, rotation_tap_ms + 2u);
            } else {
                no_motion_samples = 0;
                if (completed_action == Action::Left || completed_action == Action::Right) {
                    const int dx = detected->x - before.x;
                    const int expected_dx = completed_action == Action::Left ? -1 : 1;
                    if (dx != expected_dx) {
                        if (std::abs(dx) > 1)
                            horizontal_tap_ms = std::max<std::uint32_t>(10u, horizontal_tap_ms - 2u);
                        else
                            horizontal_tap_ms = std::min<std::uint32_t>(36u, horizontal_tap_ms + 2u);
                    }
                } else if (completed_action == Action::RotateCW || completed_action == Action::RotateCCW) {
                    rotation_tap_ms = std::max<std::uint32_t>(12u, rotation_tap_ms);
                }
            }

            active_piece_state = *detected;

            // Include route correction in the same measured verification cycle.
            const auto route_begin = Clock::now();
            verified_route_after_sample = harddrop_route(
                manager->state().board, active_plan->action_piece,
                *active_piece_state, active_plan->placement);
            const auto route_us = std::chrono::duration_cast<std::chrono::microseconds>(
                Clock::now() - route_begin).count();
            const auto total_verify_us = std::chrono::duration_cast<std::chrono::microseconds>(
                Clock::now() - check_begin).count();
            if (total_verify_us > 10000) {
                calibration_trace.write(calibration_record(
                    verification_step, completed_action, "budget_overrun_route_replan",
                    &*active_piece_state, total_verify_us, observed_board));
                verified_route_after_sample.reset();
                verified_route_ready = false;
                verification_overrun_latched = true;
                pending_action.reset();
                pending_before_state.reset();
                verification_pending = false;
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                continue;
            }
            verified_route_ready = true;

            const char* result = completed_action == Action::Hold ? "hold_switch_verified" :
                (no_effect ? "stationary_calibrated" : "position_verified");
            calibration_trace.write(calibration_record(
                verification_step, completed_action, result,
                &*active_piece_state, total_verify_us, observed_board));
            calibration_trace.write("[VerifyTiming] step=" + std::to_string(verification_step) +
                " route_us=" + std::to_string(route_us) +
                " total_us=" + std::to_string(total_verify_us));
            calibration_trace.write("[Calibration] action=" + to_string(completed_action) +
                " actual_x=" + std::to_string(active_piece_state->x) +
                " actual_y=" + std::to_string(active_piece_state->y) +
                " actual_rotation=" + std::to_string(active_piece_state->rotation) +
                " horizontal_tap_ms=" + std::to_string(horizontal_tap_ms) +
                " rotation_tap_ms=" + std::to_string(rotation_tap_ms));

            pending_action.reset();
            pending_before_state.reset();
            verification_pending = false;
            continue;
        }

        if (input_inflight || verification_pending) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }

        // If the position sample plus route search exceeded 10ms, do not send
        // a correction from that over-budget result. Take a fresh sample and
        // retry the complete bounded calculation until one fits the budget.
        if (verification_overrun_latched && manager && active_plan &&
            active_piece_state && manager->state().current_piece) {
            const auto retry_begin = Clock::now();
            Frame& frame = frame_buffer;
            if (capture.capture(frame, &error)) {
                const Board observed = recognizer.read_board(frame);
                const auto located = recognizer.detect_active_piece(
                    frame, observed, manager->state().board,
                    active_plan->action_piece, active_piece_state);
                if (located) {
                    active_piece_state = *located;
                    const auto route = harddrop_route(
                        manager->state().board, active_plan->action_piece,
                        *active_piece_state, active_plan->placement);
                    const auto retry_us = std::chrono::duration_cast<std::chrono::microseconds>(
                        Clock::now() - retry_begin).count();
                    ++verification_step;
                    if (retry_us <= 10000) {
                        verified_route_after_sample = route;
                        verified_route_ready = true;
                        verification_overrun_latched = false;
                        calibration_trace.write(calibration_record(
                            verification_step, last_verified_action, "recheck_route_accepted",
                            &*active_piece_state, retry_us, observed));
                    } else {
                        calibration_trace.write(calibration_record(
                            verification_step, last_verified_action, "recheck_over_budget",
                            &*active_piece_state, retry_us, observed));
                    }
                } else {
                    const auto retry_us = std::chrono::duration_cast<std::chrono::microseconds>(
                        Clock::now() - retry_begin).count();
                    calibration_trace.write(calibration_record(
                        ++verification_step, last_verified_action, "recheck_piece_not_localized",
                        nullptr, retry_us, observed));
                }
            }
            if (verification_overrun_latched)
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            continue;
        }

        if (!manager || !active_piece_state || !manager->state().current_piece) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }

        if (!active_plan) {
            auto selected = planner.plan(manager->state(), active_piece_state);
            if (!selected) {
                diagnostics.event("calibration_no_plan", manager->state(),
                                  "planner returned no legal placement from the localized active piece");
                std::this_thread::sleep_for(std::chrono::milliseconds(4));
                continue;
            }

            Plan plan = *selected;
            GameState expected = future_state_after(manager->state(), plan);
            if (!expected.current_piece) {
                // Wait for the asynchronous Next scanner to reveal enough queue
                // entries; do not drop the last piece with no known successor.
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                continue;
            }

            if (hold_used_for_piece && plan.use_hold) {
                SearchConfig no_hold_config = search_config;
                no_hold_config.hold_enabled = false;
                const Planner no_hold_planner(no_hold_config);
                selected = no_hold_planner.plan(manager->state(), active_piece_state);
                if (!selected) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(3));
                    continue;
                }
                plan = *selected;
                expected = future_state_after(manager->state(), plan);
                if (!expected.current_piece) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    continue;
                }
            }

            active_plan = plan;
            expected_after_lock = expected;
            diagnostics.event("calibration_plan_selected", manager->state(), plan_description(plan));

            if (plan.use_hold) {
                // Latch before submission. No retry path can issue a second HOLD
                // for this piece; wait for color-based confirmation instead.
                hold_used_for_piece = true;
                if (!submit_one_action(Action::Hold)) {
                    signal_recovery("HOLD input was rejected; it will not be blindly repeated.");
                }
                continue;
            }
            std::cout << "Plan #" << (pieces_played + 1) << ": "
                      << plan_description(plan) << "\n";
        }

        // Recalculate from the observed piece coordinates after every primitive.
        // A short/long horizontal pulse therefore cannot poison the next command.
        std::optional<std::vector<Action>> route;
        if (verified_route_ready) {
            route = std::move(verified_route_after_sample);
            verified_route_after_sample.reset();
            verified_route_ready = false;
        } else {
            route = harddrop_route(
                manager->state().board, active_plan->action_piece,
                *active_piece_state, active_plan->placement);
        }
        if (!route) {
            diagnostics.event("calibration_route_unreachable", manager->state(),
                "no verified route from the latest observed position; selecting a new reachable target");
            active_plan.reset();
            expected_after_lock.reset();
            verified_route_ready = false;
            verified_route_after_sample.reset();
            continue;
        }

        const Action next_action = route->empty() ? Action::HardDrop : route->front();
        if (next_action == Action::HardDrop && !expected_after_lock) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            continue;
        }
        if (!submit_one_action(next_action)) {
            signal_recovery("A calibrated movement command was rejected: " + error);
            continue;
        }
    }
}


} // namespace topbot