#include "topbot/live_runtime.hpp"

#include "topbot/diagnostics.hpp"
#include "topbot/board.hpp"
#include "topbot/rules.hpp"
#include "topbot/planner.hpp"
#include "topbot/state_manager.hpp"
#include "topbot/vision.hpp"
#include "topbot/win32_capture.hpp"
#include "topbot/module_runtime.hpp"
#include "topbot/async_lanes.hpp"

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
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <streambuf>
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
    // Live play should not burn a useful current piece for a negligible
    // evaluator difference. The planner adds a further penalty when HOLD
    // would sacrifice an immediate line clear.
    search.hold_min_diff = std::max(
        500, strategy_settings(search.strategy).hold_min_diff);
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

void print_snapshot(const Frame& frame, const BoardRecognizer& recognizer) {
    const auto board = recognizer.read_board(frame);
    const auto queue = recognizer.read_queue(frame);
    std::cout << "\n[Vision] frame=" << frame.sequence << " size="
              << frame.width << 'x' << frame.height << " board_cells="
              << board.occupied_count() << " next=" << queue_text(queue) << "\n"
              << board.render() << "\n";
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

class ControlLogStreambuf final : public std::streambuf {
public:
    explicit ControlLogStreambuf(LiveControl& control) : control_(control) {}

protected:
    int_type overflow(int_type ch) override {
        if (traits_type::eq_int_type(ch, traits_type::eof())) {
            flush_pending();
            return traits_type::not_eof(ch);
        }
        {
            std::lock_guard<std::mutex> lock(local_mutex_);
            pending_.push_back(traits_type::to_char_type(ch));
            if (traits_type::to_char_type(ch) == '\n')
                flush_locked();
        }
        return ch;
    }

    std::streamsize xsputn(const char* text, std::streamsize count) override {
        std::lock_guard<std::mutex> lock(local_mutex_);
        for (std::streamsize i = 0; i < count; ++i) {
            pending_.push_back(text[i]);
            if (text[i] == '\n')
                flush_locked();
        }
        return count;
    }

    int sync() override {
        flush_pending();
        return 0;
    }

private:
    void flush_pending() {
        std::lock_guard<std::mutex> lock(local_mutex_);
        flush_locked();
    }

    void flush_locked() {
        if (pending_.empty()) return;
        std::lock_guard<std::mutex> lock(control_.log_mutex);
        control_.log_lines.push_back(std::move(pending_));
        while (control_.log_lines.size() > 1200)
            control_.log_lines.pop_front();
        pending_.clear();
    }

    LiveControl& control_;
    std::mutex local_mutex_;
    std::string pending_;
};

class ScopedControlLogRedirect {
public:
    explicit ScopedControlLogRedirect(LiveControl& control)
        : buffer_(control), old_out_(std::cout.rdbuf(&buffer_)),
          old_err_(std::cerr.rdbuf(&buffer_)) {}
    ~ScopedControlLogRedirect() {
        std::cout.flush();
        std::cerr.flush();
        std::cout.rdbuf(old_out_);
        std::cerr.rdbuf(old_err_);
    }
    ScopedControlLogRedirect(const ScopedControlLogRedirect&) = delete;
    ScopedControlLogRedirect& operator=(const ScopedControlLogRedirect&) = delete;
private:
    ControlLogStreambuf buffer_;
    std::streambuf* old_out_{};
    std::streambuf* old_err_{};
};


int run_live_bot(const LiveConfig& config) {
    using namespace runtime;
    std::unique_ptr<ScopedControlLogRedirect> control_log;
    if (config.control) control_log = std::make_unique<ScopedControlLogRedirect>(*config.control);
    const auto publish_status = [&config](LiveStatus status) {
        if (config.control) config.control->status.store(status);
    };
    publish_status(LiveStatus::Starting);
    set_dpi_awareness();

    Win32WindowCapture bootstrap_capture(config.window_title_token);
    std::string error;
    if (!bootstrap_capture.locate(&error)) {
        publish_status(LiveStatus::Failed);
        std::cerr << error << "\n";
        return 2;
    }

    NativeModuleRuntime modules;
    if (!modules.load(bootstrap_capture.native_handle(), &error)) {
        publish_status(LiveStatus::Failed);
        std::cerr << "Native module initialization failed: " << error << "\n";
        return 3;
    }
    publish_status(LiveStatus::Paused);

    BoardRecognizer recognizer;
    LaneCoordinator coordinator;
    AsyncVisionLane vision_lane(config.window_title_token);
    AsyncPlannerLane planner_lane(coordinator, 2);
    DiagnosticLog diagnostics(log_path());
    auto calibration_path = log_path();
    calibration_path.replace_filename("topbot_live_calibration.log");
    AsyncCalibrationTrace calibration_trace(calibration_path);

    const SearchConfig search_config = make_search_config(config);
    ModuleTiming base_timing{};
    // Keep every key-down long enough to be sampled by a typical 60Hz game loop.
    // The speed slider may shorten pulses, but never below the safety floors in apply_speed.
    base_timing.default_hold_ms = static_cast<std::uint32_t>(
        std::clamp(config.key_hold_ms, 20, 80));
    base_timing.hold_key_ms = static_cast<std::uint32_t>(
        std::clamp(config.hold_key_ms, 22, 100));
    base_timing.i_rotation_hold_ms = static_cast<std::uint32_t>(
        std::clamp(config.i_rotation_key_ms, 30, 100));
    base_timing.hard_drop_hold_ms = 22;
    base_timing.inter_action_gap_ms = 4;
    base_timing.rotation_gap_ms = 5;
    base_timing.post_rotation_settle_ms = 8;
    base_timing.post_drop_settle_ms = 25;

    std::cout << "TO-P Bot asynchronous multi-lane runtime 0.5\n"
              << "F9 start/pause | F8 manual vision dump | F10 exit\n"
              << "Lanes: Input worker | continuous Vision worker | 2 Planner workers | async logger\n"
              << "Coordinator: correction freezes planner logical time; vision keeps observing; all lanes resync by epoch.\n"
              << "Vision timing: GDI capture latency is measured separately; slow but fresh frames remain valid.\n"
              << "Calibration log: topbot_live_calibration.log\n"
              << "Capture/recognition uses the i7-9700 CPU path. The GDI backend does not use the RTX 3070.\n"
              << "Start from a fresh single-player game with an empty field. HOLD initial="
              << (config.initial_hold ? std::string(1, *config.initial_hold) : "empty") << "\n"
              << "Main log: topbot_live.log\n";

    bool running = false;
    bool recovery_latched = false;
    bool previous_f9 = false, previous_f8 = false, previous_f10 = false;
    bool initialized = false;
    bool hold_used_for_piece = false;
    bool force_no_hold_for_current = false;
    bool input_inflight = false;
    bool verification_pending = false;
    bool route_waiting = false;
    bool route_ready = false;
    bool correction_pending = false;
    bool pause_at_piece_boundary = false;

    std::optional<StateManager> manager;
    std::optional<Plan> active_plan;
    std::optional<GameState> expected_after_lock;
    std::optional<PieceState> active_piece_state;
    std::optional<Action> pending_action;
    std::optional<PieceState> pending_before_state;
    std::vector<Action> pending_actions;
    std::optional<PieceState> pending_expected_state;
    std::optional<Board> pending_lock_board_candidate;
    std::uint32_t pending_lock_stable_frames = 0;
    std::optional<std::vector<Action>> route_after_observation;

    std::uint64_t next_command_id = 1;
    std::uint64_t next_vision_request_id = 1;
    std::uint64_t active_vision_request_id = 0;
    std::uint64_t vision_after_sequence = 0;
    std::uint64_t last_vision_sequence = 0;
    std::uint64_t current_plan_job_id = 0;
    std::uint64_t current_plan_job_epoch = 0;
    std::uint64_t preplan_job_id = 0;
    std::uint64_t preplan_expected_version = 0;
    std::vector<Piece> preplan_queue_snapshot;
    bool preplan_valid = false;
    std::uint64_t pieces_played = 0;
    std::uint64_t lines_total = 0;
    std::int64_t predicted_game_points = 0;
    std::uint64_t verification_step = 0;
    std::uint64_t last_preview_warning_version = 0;
    std::uint64_t wait_samples = 0;
    std::uint64_t planner_wait_started_ms = 0;
    std::uint64_t last_wait_report_ms = 0;
    std::uint32_t horizontal_tap_ms = base_timing.default_hold_ms;
    std::uint32_t rotation_tap_ms = base_timing.default_hold_ms;
    std::uint32_t i_rotation_tap_ms = base_timing.i_rotation_hold_ms;
    std::uint32_t hold_tap_ms = base_timing.hold_key_ms;
    std::uint32_t hard_drop_tap_ms = base_timing.hard_drop_hold_ms;
    Clock::time_point pending_started{};
    Clock::time_point action_cycle_started{};
    std::optional<Action> action_cycle_action;
    std::uint32_t action_cycle_attempts = 0;
    Clock::time_point last_wait_report{};
    Clock::time_point last_slow_vision_report = Clock::now() - std::chrono::seconds(1);

    auto discard_preplan = [&] {
        if (preplan_job_id) planner_lane.discard(preplan_job_id);
        preplan_job_id = 0;
        preplan_expected_version = 0;
        preplan_queue_snapshot.clear();
        preplan_valid = false;
    };

    auto launch_preplan = [&] {
        if (!active_plan || !expected_after_lock ||
            !expected_after_lock->current_piece ||
            coordinator.correcting())
            return;
        discard_preplan();
        const Piece next_piece = *expected_after_lock->current_piece;
        const PieceState spawn{next_piece, 0, kSpawnX, kSpawnY, false};
        preplan_expected_version = expected_after_lock->version;
        preplan_queue_snapshot = expected_after_lock->next_queue;
        planner_wait_started_ms = coordinator.logical_elapsed_ms();
        preplan_job_id = planner_lane.submit(
            *expected_after_lock, spawn, search_config, coordinator.epoch());
        preplan_valid = preplan_job_id != 0;
        if (preplan_valid) {
            calibration_trace.write("[PlannerLane] submitted next-piece preplan job=" +
                std::to_string(preplan_job_id) +
                " version=" + std::to_string(preplan_expected_version) +
                " epoch=" + std::to_string(coordinator.epoch()));
            std::cout << "[PlannerLane] preplanning next="
                      << to_char(next_piece) << " in parallel; job="
                      << preplan_job_id << "\n";
        }
    };

    auto enter_correction = [&](const std::string& reason) {
        const bool was_correcting = coordinator.correcting();
        const auto epoch = coordinator.enter_correction(reason);
        correction_pending = true;
        discard_preplan();
        current_plan_job_id = 0;
        if (!was_correcting) {
            calibration_trace.write("[Coordinator] FREEZE epoch=" +
                std::to_string(epoch) + " reason=" + reason);
            std::cout << "[Coordinator] FREEZE epoch=" << epoch
                      << " reason=" << reason
                      << " | planner timers paused; vision remains live.\n";
        }
    };

    auto synchronize_after_correction = [&] {
        if (!correction_pending) return;
        const auto epoch = coordinator.synchronize_after_correction();
        correction_pending = false;
        calibration_trace.write("[Coordinator] SYNC epoch=" + std::to_string(epoch) +
            " logical_ms=" + std::to_string(coordinator.logical_elapsed_ms()));
        std::cout << "[Coordinator] SYNC epoch=" << epoch
                  << " logical_ms=" << coordinator.logical_elapsed_ms()
                  << " | all lanes resumed from the corrected state.\n";
        launch_preplan();
    };

    // A paused controller cannot assume that the game itself was paused.
    // Rebuild the settled board and active-piece state from fresh frames before
    // allowing any new input. The preview queue detects pieces advanced while idle.
    auto rescan_paused_state = [&]() -> bool {
        if (!manager || !manager->state().current_piece) {
            std::cout << "[Rescan] no retained game state; start a fresh game first.\n";
            return false;
        }

        const GameState previous = manager->state();
        const auto& old_queue = previous.next_queue;
        std::optional<Board> stable_settled;
        std::optional<Piece> stable_piece;
        std::optional<PieceState> stable_active;
        std::vector<Piece> stable_queue;
        std::size_t stable_advance = 0;
        bool stable_new_game = false;
        int stable_frames = 0;

        for (int attempt = 0; attempt < 14 && stable_frames < 3; ++attempt) {
            Frame frame;
            if (!bootstrap_capture.capture(frame, &error)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(18));
                continue;
            }

            const Board observed = recognizer.read_board(frame);
            const auto visible_queue = recognizer.read_queue(frame);
            if (visible_queue.empty()) {
                stable_frames = 0;
                std::this_thread::sleep_for(std::chrono::milliseconds(18));
                continue;
            }

            std::optional<Piece> current_piece;
            Board known_settled{};
            std::size_t queue_advance = 0;
            bool new_game = false;

            // Find the longest leading overlap between the live preview and
            // the queue retained at the last verified piece boundary.
            std::size_t best_matches = 0;
            std::size_t best_offset = 0;
            bool ambiguous = false;
            for (std::size_t offset = 0; offset < old_queue.size(); ++offset) {
                std::size_t matches = 0;
                while (matches < visible_queue.size() &&
                       offset + matches < old_queue.size() &&
                       visible_queue[matches] == old_queue[offset + matches]) {
                    ++matches;
                }
                if (matches > best_matches) {
                    best_matches = matches;
                    best_offset = offset;
                    ambiguous = false;
                } else if (matches >= 2 && matches == best_matches) {
                    ambiguous = true;
                }
            }

            if (best_matches >= 2 && !ambiguous) {
                queue_advance = best_offset;
                current_piece = best_offset == 0
                    ? previous.current_piece
                    : std::optional<Piece>(old_queue[best_offset - 1]);
                known_settled = best_offset == 0 ? previous.board : Board{};
            } else if (observed.occupied_count() <= 4) {
                // The old queue no longer overlaps and only the falling piece
                // is visible: treat this as a newly started empty-field game.
                current_piece = recognizer.identify_initial_piece_by_color(frame, observed);
                if (!current_piece) {
                    stable_frames = 0;
                    std::this_thread::sleep_for(std::chrono::milliseconds(18));
                    continue;
                }
                known_settled = Board{};
                new_game = true;
            } else {
                stable_frames = 0;
                std::this_thread::sleep_for(std::chrono::milliseconds(18));
                continue;
            }

            if (!current_piece) {
                stable_frames = 0;
                std::this_thread::sleep_for(std::chrono::milliseconds(18));
                continue;
            }

            std::optional<PieceState> hint;
            if (queue_advance == 0 && !new_game &&
                active_piece_state && active_piece_state->piece == *current_piece)
                hint = active_piece_state;

            const auto active = recognizer.detect_active_piece(
                frame, observed, known_settled, *current_piece, hint);
            if (!active) {
                stable_frames = 0;
                std::this_thread::sleep_for(std::chrono::milliseconds(18));
                continue;
            }

            Board actual_settled = observed;
            bool shape_visible = false;
            for (const auto local : shape(active->piece, active->rotation)) {
                const int x = active->x + local.x;
                const int y = active->y + local.y;
                if (x < 0 || x >= kBoardWidth || y < kHiddenRows || y >= kBoardHeight)
                    continue;
                if (observed.occupied(x, y)) {
                    actual_settled.rows[static_cast<std::size_t>(y)] &=
                        static_cast<std::uint16_t>(~(1u << x));
                    shape_visible = true;
                }
            }
            if (!shape_visible) {
                stable_frames = 0;
                std::this_thread::sleep_for(std::chrono::milliseconds(18));
                continue;
            }

            const bool same_candidate =
                stable_settled && *stable_settled == actual_settled &&
                stable_piece && *stable_piece == *current_piece &&
                stable_queue == visible_queue &&
                stable_advance == queue_advance &&
                stable_new_game == new_game;
            if (same_candidate) {
                ++stable_frames;
            } else {
                stable_settled = actual_settled;
                stable_piece = *current_piece;
                stable_queue = visible_queue;
                stable_advance = queue_advance;
                stable_new_game = new_game;
                stable_frames = 1;
            }
            stable_active = *active;
            std::this_thread::sleep_for(std::chrono::milliseconds(18));
        }

        if (stable_frames < 3 || !stable_settled || !stable_piece || !stable_active) {
            std::cout << "[Rescan] could not obtain 3 consistent board observations; "
                      << "controller remains paused and no input was sent.\n";
            return false;
        }

        GameState rebuilt = previous;
        rebuilt.board = *stable_settled;
        rebuilt.current_piece = *stable_piece;
        rebuilt.next_queue = stable_queue;
        if (stable_new_game || stable_advance > 0) {
            rebuilt.back_to_back = false;
            rebuilt.combo = -1;
            lines_total = 0;
            predicted_game_points = 0;
            if (stable_new_game) {
                rebuilt.hold.reset();
                pieces_played = 0;
            } else {
                pieces_played += stable_advance;
            }
        }
        rebuilt.version = previous.version + 1;
        manager.emplace(std::move(rebuilt));

        active_piece_state = *stable_active;
        active_piece_state->last_action_rotation = false;
        active_plan.reset();
        expected_after_lock.reset();
        pending_action.reset();
        pending_before_state.reset();
        pending_actions.clear();
        pending_expected_state.reset();
        pending_lock_board_candidate.reset();
        pending_lock_stable_frames = 0;
        route_after_observation.reset();
        input_inflight = false;
        verification_pending = false;
        route_waiting = false;
        route_ready = false;
        pause_at_piece_boundary = false;
        hold_used_for_piece = false;
        force_no_hold_for_current = false;
        if (current_plan_job_id) planner_lane.discard(current_plan_job_id);
        current_plan_job_id = 0;
        discard_preplan();
        active_vision_request_id = 0;
        last_vision_sequence = vision_lane.latest_sequence();

        if (!correction_pending)
            enter_correction("pause/resume full-board rescan");
        synchronize_after_correction();

        diagnostics.event("pause_resume_board_rescanned", manager->state(),
            "fresh board, current piece and preview queue accepted after three stable observations");
        calibration_trace.write("[Rescan] accepted current=" +
            std::string(1, to_char(*stable_piece)) +
            " next=" + queue_text(stable_queue) +
            " board_cells=" + std::to_string(stable_settled->occupied_count()) +
            " queue_advance=" + std::to_string(stable_advance) +
            (stable_new_game ? " new_game=1" : " new_game=0"));
        std::cout << "[Rescan] accepted current=" << to_char(*stable_piece)
                  << " next=" << queue_text(stable_queue)
                  << " board_cells=" << stable_settled->occupied_count()
                  << " queue_advance=" << stable_advance
                  << (stable_new_game ? " new_game=1" : " new_game=0")
                  << "; planner state rebuilt.\n";
        return true;
    };

    auto resume_runtime = [&]() -> bool {
        if (!bootstrap_capture.bring_to_front(&error)) {
            std::cout << "Cannot start: " << error << "\n";
            return false;
        }
        if (initialized) {
            publish_status(LiveStatus::Scanning);
            if (!rescan_paused_state()) {
                publish_status(LiveStatus::Paused);
                return false;
            }
        }
        if (!modules.lifecycle_signal(LifecycleSignal::Start, &error)) {
            std::cout << "Lifecycle start rejected: " << error << "\n";
            publish_status(LiveStatus::Paused);
            return false;
        }
        running = true;
        publish_status(LiveStatus::Running);
        std::cout << ">> RUN\n";
        return true;
    };

    auto signal_recovery = [&](const std::string& reason) {
        modules.release_all();
        running = false;
        recovery_latched = true;
        publish_status(LiveStatus::Recovering);
        enter_correction("recovery latch: " + reason);
        if (manager)
            diagnostics.event("calibration_recovery_required", manager->state(), reason);
        (void)modules.lifecycle_signal(LifecycleSignal::RecoveryRequired);
        std::cout << reason << "\n";
    };

    auto predict_action_state = [&](const Board& board, PieceState before,
                                   Action action) -> std::optional<PieceState> {
        PieceState next = before;
        switch (action) {
        case Action::Left:
            if (fits(board, before.piece, before.rotation, before.x - 1, before.y)) --next.x;
            return next;
        case Action::Right:
            if (fits(board, before.piece, before.rotation, before.x + 1, before.y)) ++next.x;
            return next;
        case Action::Down:
            if (fits(board, before.piece, before.rotation, before.x, before.y + 1)) ++next.y;
            return next;
        case Action::RotateCW:
        case Action::RotateCCW: {
            if (before.piece == Piece::O) return next;
            const int to = (before.rotation + (action == Action::RotateCW ? 1 : 3)) % 4;
            for (const auto kick : rotation_kicks(before.piece, before.rotation, to)) {
                const int nx = before.x + kick.x, ny = before.y + kick.y;
                if (fits(board, before.piece, to, nx, ny)) {
                    next.rotation = to; next.x = nx; next.y = ny;
                    next.last_action_rotation = true;
                    return next;
                }
            }
            return next;
        }
        case Action::Hold:
        case Action::HardDrop:
            return std::nullopt;
        }
        return std::nullopt;
    };

    auto request_active_observation = [&](bool for_action) -> bool {
        if (!manager || !active_plan || !active_piece_state) return false;
        VisionRequest request;
        request.request_id = next_vision_request_id++;
        request.epoch = coordinator.epoch();
        request.after_sequence = vision_lane.latest_sequence();
        request.expected_piece = active_plan->action_piece;
        request.settled_board = manager->state().board;
        request.hint = active_piece_state;
        request.last_action_rotation = active_piece_state->last_action_rotation;
        request.rotation_attempt = for_action && std::any_of(
            pending_actions.begin(), pending_actions.end(), [](Action action) {
                return action == Action::RotateCW || action == Action::RotateCCW;
            });
        request.target = active_plan->placement;
        if (!for_action && action_cycle_action && active_piece_state) {
            // Read-only confirmation after a mismatch; no key is sent.
            request.expected_state = active_piece_state;
        }
        if (for_action && pending_action) {
            request.expected_action = *pending_action;
            if (*pending_action == Action::Hold) {
                request.expected_state = PieceState{active_plan->action_piece, 0, kSpawnX, kSpawnY, false};
            } else if (*pending_action != Action::HardDrop && pending_before_state) {
                request.expected_state = pending_expected_state
                    ? pending_expected_state
                    : predict_action_state(manager->state().board,
                                           *pending_before_state, *pending_action);
            }
        }
        if (for_action && pending_action == Action::Hold) {
            request.hint = PieceState{active_plan->action_piece, 0, kSpawnX, kSpawnY, false};
            if (manager->state().current_piece) {
                request.fallback_piece = *manager->state().current_piece;
                request.fallback_hint = pending_before_state;
                request.fallback_settled_board = manager->state().board;
            }
        }
        if (for_action && pending_action == Action::HardDrop) {
            if (!expected_after_lock || !expected_after_lock->current_piece)
                return false;
            request.expected_piece = *expected_after_lock->current_piece;
            request.settled_board = expected_after_lock->board;
            request.hint = PieceState{request.expected_piece, 0, kSpawnX, kSpawnY, false};
            request.last_action_rotation = false;
            request.rotation_attempt = false;
            request.target.reset();
            request.resolve_lock = true;
            request.expected_action = Action::HardDrop;
            request.expected_state.reset();
            if (manager->state().current_piece) {
                request.fallback_piece = *manager->state().current_piece;
                request.fallback_hint = pending_before_state;
                request.fallback_target_y = active_plan->placement.state.y;
                request.fallback_settled_board = manager->state().board;
            }
        }

        active_vision_request_id = request.request_id;
        vision_after_sequence = request.after_sequence;
        last_vision_sequence = request.after_sequence;
        wait_samples = 0;
        // Start the visual deadline only after the input module has completed
        // and this fresh-frame request is actually queued. Key hold/release
        // time must not consume the visual calibration frame budget.
        pending_started = Clock::now();
        if (for_action && action_cycle_action && action_cycle_attempts == 1u)
            action_cycle_started = pending_started;
        last_wait_report = Clock::now();
        last_wait_report_ms = coordinator.logical_elapsed_ms();
        vision_lane.request(request);
        if (for_action) {
            verification_pending = true;
            route_waiting = false;
        } else {
            route_waiting = true;
        }
        return true;
    };


    auto apply_speed = [&](ModuleTiming timing) {
        const int speed = config.control
            ? std::clamp(config.control->speed_percent.load(), 75, 250) : 100;
        const auto scale = [speed](std::uint32_t value, std::uint32_t minimum,
                                   std::uint32_t maximum) {
            const auto scaled = static_cast<std::uint32_t>(
                (static_cast<std::uint64_t>(value) * 100u +
                 static_cast<std::uint64_t>(speed / 2)) /
                static_cast<std::uint64_t>(speed));
            return std::clamp(scaled, minimum, maximum);
        };
        timing.default_hold_ms = scale(timing.default_hold_ms, 20u, 80u);
        timing.hold_key_ms = scale(timing.hold_key_ms, 22u, 100u);
        timing.i_rotation_hold_ms = scale(timing.i_rotation_hold_ms, 30u, 100u);
        timing.hard_drop_hold_ms = scale(timing.hard_drop_hold_ms, 20u, 80u);
        timing.inter_action_gap_ms = scale(timing.inter_action_gap_ms, 3u, 80u);
        timing.rotation_gap_ms = scale(timing.rotation_gap_ms, 4u, 100u);
        timing.post_rotation_settle_ms = scale(timing.post_rotation_settle_ms, 4u, 150u);
        timing.post_drop_settle_ms = scale(timing.post_drop_settle_ms, 15u, 250u);
        return timing;
    };

    const ModuleTiming effective_timing = apply_speed(base_timing);
    std::cout << "[InputTiming] speed="
              << (config.control ? config.control->speed_percent.load() : 100)
              << "% normal_press=" << effective_timing.default_hold_ms
              << "ms action_gap=" << effective_timing.inter_action_gap_ms
              << "ms rotation_gap=" << effective_timing.rotation_gap_ms
              << "ms hold_press=" << effective_timing.hold_key_ms
              << "ms hard_drop_press=" << effective_timing.hard_drop_hold_ms
              << "ms; same-direction horizontal taps are grouped in bounded chunks before visual confirmation.\n";

    auto submit_one_action = [&](Action action) -> bool {
        if (!manager || !active_plan || !active_piece_state) return false;
        ModuleTiming timing = base_timing;
        if (action == Action::Left || action == Action::Right) {
            timing.default_hold_ms = horizontal_tap_ms;
        } else if (action == Action::RotateCW || action == Action::RotateCCW) {
            timing.default_hold_ms = rotation_tap_ms;
            timing.i_rotation_hold_ms = i_rotation_tap_ms;
        } else if (action == Action::Hold) {
            timing.hold_key_ms = hold_tap_ms;
        } else if (action == Action::HardDrop) {
            timing.hard_drop_hold_ms = hard_drop_tap_ms;
        }
        timing = apply_speed(timing);

        if (!action_cycle_action) {
            action_cycle_started = Clock::now();
            action_cycle_attempts = 0;
        }
        if (action_cycle_attempts >= 10u) {
            error = "Ten-frame correction budget exhausted for this action cycle.";
            return false;
        }

        const auto command_id = next_command_id++;
        if (!modules.submit_action(action, active_plan->action_piece, command_id,
                                   manager->state().version, timing, &error)) {
            diagnostics.event("calibrated_action_rejected", manager->state(),
                "action=" + to_string(action) + " error=" + error);
            return false;
        }

        action_cycle_action = action;
        ++action_cycle_attempts;
        pending_action = action;
        pending_actions.assign(1u, action);
        pending_before_state = active_piece_state;
        pending_expected_state.reset();
        if (action == Action::Left || action == Action::Right ||
            action == Action::Down || action == Action::RotateCW ||
            action == Action::RotateCCW) {
            pending_expected_state = predict_action_state(
                manager->state().board, *active_piece_state, action);
        }
        pending_lock_board_candidate.reset();
        pending_lock_stable_frames = 0;
        input_inflight = true;
        verification_pending = false;
        route_waiting = false;
        route_ready = false;
        route_after_observation.reset();
        std::cout << "[InputLane] cmd=" << command_id
                  << " action=" << to_string(action)
                  << " from=(" << active_piece_state->x << "," << active_piece_state->y
                  << ",r" << active_piece_state->rotation << ")\n";
        return true;
    };



    auto submit_horizontal_batch = [&](const std::vector<Action>& actions) -> bool {
        if (!manager || !active_plan || !active_piece_state ||
            actions.empty() || actions.size() > 4u)
            return false;
        const Action direction = actions.front();
        if (direction != Action::Left && direction != Action::Right)
            return false;
        if (!std::all_of(actions.begin(), actions.end(),
            [direction](Action action) { return action == direction; })) {
            error = "A horizontal calibration batch must use one direction only.";
            return false;
        }

        PieceState expected = *active_piece_state;
        for (const Action action : actions) {
            const auto next = predict_action_state(manager->state().board, expected, action);
            if (!next || next->x == expected.x) {
                error = "The planned horizontal batch crosses a blocked cell.";
                return false;
            }
            expected = *next;
        }

        ModuleTiming timing = base_timing;
        timing.default_hold_ms = horizontal_tap_ms;
        timing = apply_speed(timing);

        if (!action_cycle_action) {
            action_cycle_started = Clock::now();
            action_cycle_attempts = 0;
        }
        if (action_cycle_attempts >= 10u) {
            error = "Ten calibrated horizontal chunks exhausted for this correction cycle.";
            return false;
        }

        const auto command_id = next_command_id++;
        if (!modules.submit_actions(actions, active_plan->action_piece, command_id,
                                    manager->state().version, timing, &error)) {
            diagnostics.event("calibrated_action_batch_rejected", manager->state(),
                "count=" + std::to_string(actions.size()) + " error=" + error);
            return false;
        }

        action_cycle_action = direction;
        ++action_cycle_attempts;
        pending_action = direction;
        pending_actions = actions;
        pending_before_state = active_piece_state;
        pending_expected_state = expected;
        pending_lock_board_candidate.reset();
        pending_lock_stable_frames = 0;
        input_inflight = true;
        verification_pending = false;
        route_waiting = false;
        route_ready = false;
        route_after_observation.reset();

        std::cout << "[InputLane] cmd=" << command_id
                  << " action=" << to_string(direction)
                  << "x" << actions.size()
                  << " from=(" << active_piece_state->x << ","
                  << active_piece_state->y << ",r"
                  << active_piece_state->rotation << ")"
                  << " expected_x=" << expected.x << "\n";
        return true;
    };

    auto submit_current_plan_job = [&] {
        if (!manager || !active_piece_state || !manager->state().current_piece ||
            coordinator.correcting())
            return;
        SearchConfig cfg = search_config;
        if (hold_used_for_piece || force_no_hold_for_current)
            cfg.hold_enabled = false;
        current_plan_job_epoch = coordinator.epoch();
        current_plan_job_id = planner_lane.submit(
            manager->state(), active_piece_state, cfg, current_plan_job_epoch);
        planner_wait_started_ms = coordinator.logical_elapsed_ms();
        if (current_plan_job_id)
            std::cout << "[PlannerLane] submitted current-state job="
                      << current_plan_job_id << " epoch=" << current_plan_job_epoch << "\n";
    };


    auto finalize_lock = [&](const VisionResult& observation) -> bool {
        if (!expected_after_lock || !manager || !active_plan ||
            !manager->commit_lock_observed(
                *active_plan, observation.actual_settled, &error)) {
            const PieceState* active = observation.active ? &*observation.active : nullptr;
            calibration_trace.write(calibration_record(
                verification_step, Action::HardDrop,
                "observed_lock_commit_rejected", active,
                observation.total_us, observation.observed_board));
            signal_recovery("Visual lock was found but model handoff failed: " + error);
            return false;
        }

        const auto lock_difference = compare_boards(
            expected_after_lock->board, observation.actual_settled);
        ++pieces_played;
        const auto transition = active_plan->predicted_transition;
        lines_total += static_cast<std::uint64_t>(transition.lines_cleared);
        predicted_game_points += transition.points;

        if (observation.active) {
            active_piece_state = *observation.active;
            active_piece_state->last_action_rotation = false;
        } else if (manager->state().current_piece) {
            // The settled board can prove a lock before the next piece becomes
            // visible during a clear animation. Use a spawn hint only; the next
            // route still requires fresh visual localization before input.
            active_piece_state = PieceState{
                *manager->state().current_piece, 0, kSpawnX, kSpawnY, false};
        } else {
            active_piece_state.reset();
        }

        std::ostringstream result;
        result << "lock_visual_confirmed"
               << " board_match=" << (lock_difference.equal() ? 1 : 0)
               << " missing=" << lock_difference.missing_cells
               << " added=" << lock_difference.added_cells
               << " predicted_lines=" << transition.lines_cleared
               << " predicted_points=" << transition.points
               << " next_spawn_visible=" << (observation.active ? 1 : 0);
        calibration_trace.write(calibration_record(
            verification_step, Action::HardDrop, result.str().c_str(),
            active_piece_state ? &*active_piece_state : nullptr,
            observation.total_us, observation.observed_board));
        calibration_trace.write("[VerifyTiming] capture_us=" +
            std::to_string(observation.capture_us) +
            " recognition_us=" + std::to_string(observation.recognition_us) +
            " total_us=" + std::to_string(observation.total_us));
        diagnostics.event(lock_difference.equal()
            ? "lock_visual_confirmed" : "lock_visual_reconciled",
            manager->state(),
            "actual settled board adopted; diff missing=" +
            std::to_string(lock_difference.missing_cells) +
            " added=" + std::to_string(lock_difference.added_cells));
        std::cout << "Lock verified #" << pieces_played
                  << " next="
                  << (manager->state().current_piece
                      ? std::string(1, to_char(*manager->state().current_piece))
                      : std::string("(none)"))
                  << " board_cells=" << manager->state().board.occupied_count()
                  << " predicted_points=" << predicted_game_points
                  << " visual_diff=" << lock_difference.missing_cells << "/"
                  << lock_difference.added_cells
                  << " total_lines=" << lines_total
                  << " verify_us=" << observation.total_us
                  << (observation.active ? "" : " waiting_for_spawn")
                  << "\n";

        const bool board_matched = lock_difference.equal();
        active_plan.reset();
        expected_after_lock.reset();
        pending_action.reset();
        pending_actions.clear();
        pending_before_state.reset();
        pending_expected_state.reset();
        verification_pending = false;
        action_cycle_action.reset();
        action_cycle_attempts = 0;
        pending_lock_board_candidate.reset();
        pending_lock_stable_frames = 0;
        route_waiting = false;
        route_ready = false;
        route_after_observation.reset();
        hold_used_for_piece = false;
        force_no_hold_for_current = false;
        current_plan_job_id = 0;

        if (!board_matched && !correction_pending)
            enter_correction("settled board differed from prediction; actual board adopted");
        if (correction_pending)
            synchronize_after_correction();

        if (pause_at_piece_boundary) {
            pause_at_piece_boundary = false;
            (void)modules.lifecycle_signal(LifecycleSignal::Pause);
            modules.release_all();
            running = false;
            publish_status(LiveStatus::Paused);
            std::cout << "Pause completed at a visually confirmed lock boundary. State is retained.\n";
        }
        return true;
    };

    auto shutdown_runtime = [&] {
        // Stop the physical keyboard stream before joining background workers.
        modules.cancel();
        modules.release_all();
        (void)modules.lifecycle_signal(LifecycleSignal::BeginShutdown);
        coordinator.stop();
        planner_lane.stop();
        vision_lane.stop();
        (void)modules.lifecycle_signal(LifecycleSignal::FinishShutdown);
        running = false;
        publish_status(LiveStatus::Stopped);
    };

    while (true) {
        modules.heartbeat();

        if (running && modules.lifecycle_recovery_required())
            signal_recovery("Lifecycle watchdog expired; no further movement will be sent.");


        if (config.control) {
            const auto command = static_cast<LiveCommand>(
                config.control->command.exchange(static_cast<int>(LiveCommand::None)));
            if (command == LiveCommand::StopRuntime) {
                std::cout << "Runtime stop requested from control panel; GUI process remains alive.\n";
                shutdown_runtime();
                return 0;
            } else if (command == LiveCommand::VisionDump) {
                Frame frame;
                if (bootstrap_capture.capture(frame, &error))
                    print_snapshot(frame, recognizer);
                else
                    std::cout << "Manual vision capture failed: " << error << "\n";
            } else if (command == LiveCommand::EmergencyStop) {
                modules.cancel();
                signal_recovery("Emergency stop requested; current piece state is uncertain.");
            } else if (command == LiveCommand::Toggle) {
                if (running) {
                    if (input_inflight || verification_pending || route_waiting || active_plan) {
                        pause_at_piece_boundary = true;
                        publish_status(LiveStatus::PausePending);
                        std::cout << "Pause queued: finishing the current piece, then pausing at a verified lock boundary.\n";
                    } else {
                        (void)modules.lifecycle_signal(LifecycleSignal::Pause);
                        running = false;
                        modules.release_all();
                        publish_status(LiveStatus::Paused);
                        std::cout << ">> PAUSED\n";
                    }
                } else if (recovery_latched) {
                    std::cout << "Recovery is latched. Exit and start a fresh game before restarting.\n";
                } else {
                    (void)resume_runtime();
                }
            }
        }

        if (!config.control && key_pressed_edge(kVkF10, previous_f10)) {
            std::cout << "Exit requested.\n";
            shutdown_runtime();
            return 0;
        }

        if (!config.control && key_pressed_edge(kVkF8, previous_f8)) {
            Frame frame;
            if (bootstrap_capture.capture(frame, &error))
                print_snapshot(frame, recognizer);
            else
                std::cout << "Manual vision capture failed: " << error << "\n";
        }

        if (!config.control && key_pressed_edge(kVkF9, previous_f9)) {
            if (running) {
                if (input_inflight || verification_pending || route_waiting || active_plan) {
                    signal_recovery("Pause requested during a piece cycle; input/vision state is being latched for safety.");
                } else {
                    (void)modules.lifecycle_signal(LifecycleSignal::Pause);
                    running = false;
                    modules.release_all();
                    publish_status(LiveStatus::Paused);
                    std::cout << ">> PAUSED\n";
                }
            } else if (recovery_latched) {
                std::cout << "Recovery is latched. Exit with F10 and start a fresh game before restarting.\n";
            } else {
                (void)resume_runtime();
            }
        }

        if (!running) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }

        if (!bootstrap_capture.is_foreground()) {
            signal_recovery("Game window lost foreground; the controller will not send more input.");
            continue;
        }

        // The sensor lane captures continuously and refreshes Next independently.
        // Queue mutations are applied only at piece boundaries, never mid-plan.
        if (initialized && manager && !active_plan && !coordinator.correcting()) {
            std::vector<Piece> preview;
            if (vision_lane.take_queue(preview)) {
                const auto previous_queue = manager->state().next_queue;
                std::string queue_error;
                if (!manager->refresh_next_queue(preview, &queue_error)) {
                    if (last_preview_warning_version != manager->state().version) {
                        diagnostics.event("preview_feed_not_accepted", manager->state(), queue_error);
                        last_preview_warning_version = manager->state().version;
                    }
                } else if (manager->state().next_queue != previous_queue) {
                    // A genuinely longer trusted prefix invalidates only the
                    // pending plan; unchanged queue samples do not restart it.
                    if (current_plan_job_id)
                        planner_lane.discard(current_plan_job_id);
                    current_plan_job_id = 0;
                }
            }
        }

        if (!initialized) {
            Frame frame;
            const auto capture_begin = Clock::now();
            if (!bootstrap_capture.capture(frame, &error)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(config.poll_interval_ms));
                continue;
            }
            const Board observed_board = recognizer.read_board(frame);
            const auto visible_queue = recognizer.read_queue(frame);
            const auto initial_piece = recognizer.identify_initial_piece_by_color(frame, observed_board);
            if (!initial_piece) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                continue;
            }
            const auto initial_spawn = recognizer.detect_trusted_spawn(
                frame, observed_board, Board{}, *initial_piece);
            if (!initial_spawn || visible_queue.empty()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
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

            if (!vision_lane.start(&error)) {
                publish_status(LiveStatus::Failed);
                std::cerr << "Vision lane failed to start: " << error << "\n";
                return 4;
            }
            const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
                Clock::now() - capture_begin).count();
            calibration_trace.write("[Init] piece=" + std::string(1, to_char(*initial_piece)) +
                " next=" + queue_text(visible_queue) + " bootstrap_us=" +
                std::to_string(elapsed) + "\n" + observed_board.render());
            diagnostics.event("game_initialized", manager->state(),
                "bootstrapped; async vision, planner and input lanes are now active");
            std::cout << "Initialized: current=" << to_char(*initial_piece)
                      << " Next=" << queue_text(visible_queue)
                      << " spawn_x=" << initial_spawn->state.x
                      << " spawn_y=" << initial_spawn->state.y << "\n";
            std::cout << "[Lanes] Input=1 Vision=1 Planner=2 Logger=1 | coordinator epoch="
                      << coordinator.epoch() << "\n";
            continue;
        }

        // Input is always polled independently of visual recognition and planning.
        if (input_inflight) {
            const auto update = modules.poll();
            if (update.events_processed > 0) {
                std::cout << "[InputLane] batch progress events=" << update.events_processed
                          << " last_event_type=" << update.last_event_type
                          << " pulse_index=" << update.last_pulse_index << "\n";
            }
            if (update.state == ModuleExecutionState::Completed) {
                input_inflight = false;
                std::cout << "[InputLane] batch completed; requesting visual lock verification.\n";
                if (!request_active_observation(true)) {
                    signal_recovery("Cannot create a fresh visual verification request for the completed input.");
                    continue;
                }
            } else if (update.state == ModuleExecutionState::Cancelled ||
                       update.state == ModuleExecutionState::Failed ||
                       update.state == ModuleExecutionState::TimedOut) {
                signal_recovery("Input lane failed: " + update.error);
                continue;
            }
        }

        // Vision results are consumed asynchronously. The sensor worker never waits
        // for the Host; it continues capturing while the planner/input lanes run.
        if (verification_pending || route_waiting) {
            const auto request_age_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                Clock::now() - pending_started).count();
            // The sample count remains the hard safety limit. Wall time is only
            // a watchdog for a stalled capture lane, so allow scheduling/capture
            // jitter instead of assuming every fresh frame arrives in 17ms.
            const std::uint64_t calibration_frame_budget =
                route_waiting ? 60u :
                (verification_pending && pending_action == Action::Hold ? 60u :
                 (verification_pending && pending_action == Action::HardDrop ? 180u :
                  (verification_pending && active_plan &&
                   active_plan->action_piece == Piece::I ? 24u : 10u)));
            constexpr std::uint64_t kWatchdogMsPerFrame = 25u;
            const std::int64_t calibration_timeout_ms =
                static_cast<std::int64_t>(calibration_frame_budget * kWatchdogMsPerFrame);
            if (request_age_ms >= calibration_timeout_ms) {
                const std::string stage = verification_pending && pending_action
                    ? to_string(*pending_action) : std::string("route-localization");
                const std::string capture_error = vision_lane.last_capture_error();
                calibration_trace.write("[Coordinator] visual request timeout stage=" + stage +
                    " elapsed_ms=" + std::to_string(request_age_ms) +
                    " samples=" + std::to_string(wait_samples) + "/" +
                    std::to_string(calibration_frame_budget) +
                    (capture_error.empty() ? "" : " capture_error=" + capture_error));
                signal_recovery(std::to_string(calibration_frame_budget) +
                    "-frame calibration watchdog expired after " +
                    std::to_string(request_age_ms) + "ms at stage " + stage +
                    " samples=" + std::to_string(wait_samples) +
                    "; no unverified next action will be sent.");
                continue;
            }
            VisionResult observation;
            if (!vision_lane.take_result(active_vision_request_id,
                                         last_vision_sequence, observation)) {
                const auto now = Clock::now();
                const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(
                    now - pending_started).count();
                if (now - last_wait_report >= std::chrono::milliseconds(250)) {
                    const std::string lane_state = verification_pending && pending_action
                        ? to_string(*pending_action) : std::string("route-localization");
                    const std::string capture_error = vision_lane.last_capture_error();
                    std::cout << "[VisionLane] waiting action=" << lane_state
                              << " elapsed_ms=" << waited
                              << " samples=" << wait_samples
                              << (capture_error.empty() ? "" : " capture_error=" + capture_error)
                              << "\n";
                    calibration_trace.write("[VisionLane] waiting action=" + lane_state +
                        " elapsed_ms=" + std::to_string(waited) +
                        " samples=" + std::to_string(wait_samples) +
                        (capture_error.empty() ? "" : " capture_error=" + capture_error));
                    last_wait_report = now;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            } else {
                last_vision_sequence = observation.sequence;
                ++wait_samples;
                ++verification_step;
                calibration_trace.write("[CalibrationDLL] status=" +
                    std::to_string(observation.calibration_status) +
                    " lock_found=" + std::to_string(observation.lock_found ? 1 : 0) +
                    " board_match=" + std::to_string(observation.board_match ? 1 : 0) +
                    " missing=" + std::to_string(observation.missing_cells) +
                    " added=" + std::to_string(observation.added_cells) +
                    " frame=" + std::to_string(observation.sequence));

                // Surface sparse calibration checkpoints in the GUI log so
                // users can distinguish "not spawned yet" from a real mismatch.
                if (observation.calibration_status != 2 || wait_samples == 1u ||
                    wait_samples % 10u == 0u) {
                    std::cout << "[CalibrationDLL] action="
                              << (pending_action ? to_string(*pending_action) : "RESCAN")
                              << " status=" << observation.calibration_status
                              << " frame=" << wait_samples << "/" << calibration_frame_budget
                              << " active="
                              << (observation.active
                                  ? std::string(1, to_char(observation.active->piece))
                                  : std::string("none"))
                              << " lock=" << (observation.lock_found ? 1 : 0)
                              << " board_match=" << (observation.board_match ? 1 : 0)
                              << " diff=" << observation.missing_cells << "/"
                              << observation.added_cells << "\\n";
                }

                // Capture latency is not a validity test. GDI BitBlt can take
                // 10-15ms on a 800x600 desktop capture even though recognition is
                // only a few hundred microseconds. The frame is fresh (sequence
                // checked above), so keep and evaluate it instead of freezing lanes.
                const auto vision_compute_us = observation.recognition_us + observation.route_us;
                if ((observation.capture_us > 10000 || vision_compute_us > 10000) &&
                    Clock::now() - last_slow_vision_report >= std::chrono::seconds(1)) {
                    calibration_trace.write("[VisionTiming] slow_sample_accepted capture_us=" +
                        std::to_string(observation.capture_us) +
                        " compute_us=" + std::to_string(vision_compute_us) +
                        " recognition_us=" + std::to_string(observation.recognition_us) +
                        " route_us=" + std::to_string(observation.route_us) +
                        " total_us=" + std::to_string(observation.total_us));
                    std::cout << "[VisionTiming] slow sample accepted capture="
                              << observation.capture_us << "us compute="
                              << vision_compute_us << "us total="
                              << observation.total_us << "us; frame retained.\n";
                    last_slow_vision_report = Clock::now();
                }

                if (!observation.active &&
                    verification_pending && pending_action == Action::HardDrop &&
                    observation.lock_found && observation.board_match) {
                    if (!finalize_lock(observation)) continue;
                    continue;
                }

                if (!observation.active) {
                    const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(
                        Clock::now() - pending_started).count();
                    if (Clock::now() - last_wait_report >= std::chrono::milliseconds(250)) {
                        std::cout << "[VisionLane] active piece not localized; elapsed_ms="
                                  << waited << " sample_us=" << observation.total_us
                                  << " board_cells=" << observation.observed_board.occupied_count()
                                  << " frame=" << observation.sequence << "\n";
                        calibration_trace.write(calibration_record(
                            verification_step,
                            pending_action.value_or(Action::Left),
                            "active_piece_not_localized",
                            nullptr, observation.total_us, observation.observed_board));
                        last_wait_report = Clock::now();
                    }
                    if (!observation.error.empty()) {
                        signal_recovery("Calibration.dll error: " + observation.error);
                        continue;
                    }
                    if (wait_samples >= calibration_frame_budget ||
                        waited >= calibration_timeout_ms) {
                        signal_recovery("Active piece remained unlocalized after " +
                            std::to_string(calibration_frame_budget) + " calibration frames.");
                        continue;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                } else if (verification_pending && pending_action == Action::Hold &&
                           observation.fallback_match) {
                    active_piece_state = *observation.active;
                    hold_used_for_piece = true;
                    force_no_hold_for_current = true;
                    active_plan.reset();
                    expected_after_lock.reset();
                    pending_action.reset();
                    pending_actions.clear();
                    pending_before_state.reset();
                    pending_expected_state.reset();
                    verification_pending = false;
                    route_ready = false;
                    route_after_observation.reset();
                    current_plan_job_id = 0;
                    action_cycle_action.reset();
                    action_cycle_attempts = 0;
                    if (!correction_pending)
                        enter_correction("HOLD did not switch the active piece; retain current piece and disable HOLD for it");
                    synchronize_after_correction();
                    std::cout << "[HOLD] original piece "
                              << to_char(active_piece_state->piece)
                              << " is still active; HOLD will not be repeated this piece.\n";

                } else if (verification_pending && pending_action == Action::HardDrop &&
                           !observation.lock_found) {
                    if (!observation.active || !active_plan ||
                        observation.active->piece != active_plan->action_piece) {
                        signal_recovery("Hard-drop result is ambiguous; refusing unsafe retry.");
                        continue;
                    }
                    active_piece_state = *observation.active;
                    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                        Clock::now() - pending_started).count();
                    if (elapsed >= calibration_timeout_ms || action_cycle_attempts >= 10u) {
                        signal_recovery("Hard-drop did not lock within the 180-frame calibration budget.");
                        continue;
                    }
                    std::cout << "[CalibrationDLL] status=0 old_piece_still_active; safe retry="
                              << action_cycle_attempts << "\n";
                    pending_action.reset();
                    pending_actions.clear();
                    pending_expected_state.reset();
                    pending_before_state = active_piece_state;
                    verification_pending = false;
                    if (!submit_one_action(Action::HardDrop))
                        signal_recovery("Calibration retry rejected hard-drop: " + error);
                    continue;
                } else if (verification_pending && pending_action == Action::HardDrop) {
                    // A mismatched post-lock field may be a line-clear animation
                    // frame. Adopt it only after four consecutive captures show
                    // the same settled board.
                    if (!observation.board_match) {
                        if (pending_lock_board_candidate &&
                            *pending_lock_board_candidate == observation.actual_settled) {
                            ++pending_lock_stable_frames;
                        } else {
                            pending_lock_board_candidate = observation.actual_settled;
                            pending_lock_stable_frames = 1;
                        }
                        if (pending_lock_stable_frames < 4u) {
                            calibration_trace.write("[LockCandidate] waiting_for_stable_board frames=" +
                                std::to_string(pending_lock_stable_frames) + "/4");
                            continue;
                        }
                    }
                    if (!finalize_lock(observation)) continue;
                    continue;
                } else if (route_waiting) {
                    if (action_cycle_action && !observation.board_match) {
                        signal_recovery("Calibration.dll could not reconcile the settled board during correction.");
                        continue;
                    }
                    active_piece_state = *observation.active;
                    if (action_cycle_action && observation.calibration_status != 1 &&
                        observation.route_computed && observation.route &&
                        observation.route->empty()) {
                        route_after_observation = std::move(observation.route);
                        route_ready = false;
                        route_waiting = false;
                        if (!request_active_observation(false))
                            signal_recovery("Could not queue the read-only confirmation after correction.");
                        continue;
                    }
                    if (action_cycle_action && observation.calibration_status == 1) {
                        action_cycle_action.reset();
                        action_cycle_attempts = 0;
                    }
                    if (!observation.route_computed) {
                        if (!active_plan) {
                            route_waiting = false;
                            current_plan_job_id = 0;
                            if (correction_pending) synchronize_after_correction();
                            std::cout << "[VisionLane] refreshed active position=("
                                      << active_piece_state->x << "," << active_piece_state->y
                                      << ",r" << active_piece_state->rotation
                                      << "); planner will re-evaluate.\n";
                        } else {
                            std::cout << "[VisionLane] position found but route was not computed; requesting a fresh sample.\n";
                        }
                    } else if (!observation.route) {
                        std::cout << "[Replan] observed position cannot reach previous target; choosing a new target.\n";
                        calibration_trace.write(calibration_record(
                            verification_step, Action::Left, "route_unreachable_from_observed_position",
                            &*active_piece_state, observation.total_us, observation.observed_board));
                        active_plan.reset();
                        expected_after_lock.reset();
                        route_waiting = false;
                        route_ready = false;
                        route_after_observation.reset();
                        current_plan_job_id = 0;
                        action_cycle_action.reset();
                        action_cycle_attempts = 0;
                        enter_correction("current target unreachable from observed position");
                        synchronize_after_correction();
                    } else {
                        route_after_observation = std::move(observation.route);
                        route_ready = true;
                        route_waiting = false;
                        if (correction_pending) synchronize_after_correction();
                        std::cout << "[VisionLane] route ready at actual=("
                                  << active_piece_state->x << "," << active_piece_state->y
                                  << ",r" << active_piece_state->rotation
                                  << ") route_steps=" << route_after_observation->size()
                                  << " verify_us=" << observation.total_us << "\n";
                    }
                } else if (verification_pending && pending_action && active_plan && manager) {
                    if (!observation.board_match) {
                        signal_recovery("Calibration.dll detected settled-board mismatch during a non-lock action.");
                        continue;
                    }
                    const Action completed_action = *pending_action;
                    const PieceState before = pending_before_state.value_or(*observation.active);
                    const PieceState after = *observation.active;
                    active_piece_state = after;
                    const bool batch_has_rotation = std::any_of(
                        pending_actions.begin(), pending_actions.end(), [](Action action) {
                            return action == Action::RotateCW || action == Action::RotateCCW;
                        });
                    active_piece_state->last_action_rotation = batch_has_rotation
                        ? after.last_action_rotation : false;

                    bool no_effect = false;
                    bool horizontal_deviation = false;
                    bool rotation_deviation = false;
                    const bool horizontal_batch = !pending_actions.empty() &&
                        std::all_of(pending_actions.begin(), pending_actions.end(),
                            [completed_action](Action action) {
                                return action == completed_action &&
                                    (action == Action::Left || action == Action::Right);
                            });
                    if (horizontal_batch) {
                        const int dx = after.x - before.x;
                        const int direction = completed_action == Action::Left ? -1 : 1;
                        const int expected_dx = direction *
                            static_cast<int>(pending_actions.size());
                        no_effect = dx == 0;
                        horizontal_deviation = dx != expected_dx;
                        if (no_effect) {
                            horizontal_tap_ms = std::min<std::uint32_t>(52u, horizontal_tap_ms + 4u);
                        } else if (horizontal_deviation) {
                            const bool partial_forward = dx * direction > 0 &&
                                std::abs(dx) < static_cast<int>(pending_actions.size());
                            horizontal_tap_ms = partial_forward
                                ? std::min<std::uint32_t>(52u, horizontal_tap_ms + 2u)
                                : std::max<std::uint32_t>(10u, horizontal_tap_ms - 4u);
                        }
                    } else if (completed_action == Action::RotateCW ||
                               completed_action == Action::RotateCCW) {
                        no_effect = after.rotation == before.rotation;
                        const int expected_rotation = (before.rotation +
                            (completed_action == Action::RotateCW ? 1 : 3)) % 4;
                        rotation_deviation = !no_effect &&
                            after.rotation != expected_rotation;
                        if (no_effect || rotation_deviation) {
                            if (active_plan->action_piece == Piece::I) {
                                i_rotation_tap_ms = no_effect
                                    ? std::min<std::uint32_t>(70u, i_rotation_tap_ms + 4u)
                                    : std::max<std::uint32_t>(12u, i_rotation_tap_ms - 4u);
                            } else {
                                rotation_tap_ms = no_effect
                                    ? std::min<std::uint32_t>(60u, rotation_tap_ms + 4u)
                                    : std::max<std::uint32_t>(10u, rotation_tap_ms - 4u);
                            }
                        }
                    }

                    if (no_effect || horizontal_deviation || rotation_deviation) {
                        const std::string reason = no_effect
                            ? "input pulse/batch had no positional effect; recalibrate pulse duration"
                            : (horizontal_deviation
                                ? "horizontal pulse batch moved an unexpected number of cells; replan from observed x"
                                : "rotation pulse advanced to an unexpected orientation; recalibrate rotation duration");
                        enter_correction(reason);
                        std::cout << "[Correct] action=" << to_string(completed_action)
                                  << " count=" << pending_actions.size()
                                  << " no_effect=" << (no_effect ? 1 : 0)
                                  << " horizontal_deviation=" << (horizontal_deviation ? 1 : 0)
                                  << " rotation_deviation=" << (rotation_deviation ? 1 : 0)
                                  << " actual=(" << after.x << "," << after.y
                                  << ",r" << after.rotation << ")"
                                  << " tap_lr=" << horizontal_tap_ms
                                  << "ms tap_rot=" << rotation_tap_ms
                                  << "ms tap_Irot=" << i_rotation_tap_ms << "ms\n";
                    } else if (correction_pending) {
                        synchronize_after_correction();
                    }

                    if (!observation.route_computed) {
                        route_ready = false;
                        route_after_observation.reset();
                        std::cout << "[VisionLane] active piece localized; awaiting corrective route.\n";
                    } else if (!observation.route) {
                        route_ready = false;
                        route_after_observation.reset();
                        std::cout << "[Replan] route is no longer reachable from actual position.\n";
                        active_plan.reset();
                        expected_after_lock.reset();
                        pending_action.reset();
                        pending_actions.clear();
                        pending_before_state.reset();
                        pending_expected_state.reset();
                        verification_pending = false;
                        route_waiting = false;
                        current_plan_job_id = 0;
                        enter_correction("route became unreachable after an observed movement");
                        synchronize_after_correction();
                        continue;
                    } else {
                        route_after_observation = std::move(observation.route);
                        route_ready = true;
                    }

                    calibration_trace.write(calibration_record(
                        verification_step, completed_action,
                        no_effect ? "no_effect_corrected_from_actual_state" :
                        (horizontal_deviation ? "horizontal_deviation_corrected_from_actual_state" :
                         (completed_action == Action::Hold ? "hold_switch_verified" : "action_verified")),
                        &*active_piece_state, observation.total_us, observation.observed_board));
                    calibration_trace.write("[VerifyTiming] capture_us=" +
                        std::to_string(observation.capture_us) +
                        " recognition_us=" + std::to_string(observation.recognition_us) +
                        " route_us=" + std::to_string(observation.route_us) +
                        " total_us=" + std::to_string(observation.total_us));
                    std::cout << "[Verified] step=" << verification_step
                              << " action=" << to_string(completed_action)
                              << " actual=(" << active_piece_state->x << ","
                              << active_piece_state->y << ",r"
                              << active_piece_state->rotation << ")"
                              << " sample_us=" << observation.total_us
                              << " route_us=" << observation.route_us
                              << " route_steps="
                              << (route_after_observation ? route_after_observation->size() : 0u)
                              << " epoch=" << coordinator.epoch() << "\n";

                    pending_action.reset();
                    pending_actions.clear();
                    pending_before_state.reset();
                    pending_expected_state.reset();
                    verification_pending = false;
                    if (observation.calibration_status == 1) {
                        action_cycle_action.reset();
                        action_cycle_attempts = 0;
                    } else if (route_after_observation &&
                               route_after_observation->empty()) {
                        route_ready = false;
                        if (!request_active_observation(false)) {
                            signal_recovery("Could not queue the read-only confirmation after a mismatched action.");
                            continue;
                        }
                    }
                    if (completed_action == Action::Hold)
                        hold_used_for_piece = true;
                }
            }
        }

        if (input_inflight || verification_pending || route_waiting) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }

        if (!manager || !active_piece_state || !manager->state().current_piece) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            continue;
        }

        if (!active_plan) {
            if (preplan_valid &&
                preplan_expected_version == manager->state().version &&
                preplan_queue_snapshot != manager->state().next_queue)
                discard_preplan();

            PlannerJobResult plan_result;
            bool have_result = false;

            if (preplan_valid &&
                preplan_expected_version == manager->state().version) {
                if (planner_lane.take_result(preplan_job_id, plan_result)) {
                    have_result = true;
                    preplan_valid = false;
                    preplan_job_id = 0;
                    preplan_expected_version = 0;
                    std::cout << "[PlannerLane] next-piece preplan completed.\n";
                } else {
                    const auto logical_now = coordinator.logical_elapsed_ms();
                    if (logical_now - planner_wait_started_ms >= 500 &&
                        logical_now - last_wait_report_ms >= 500) {
                        std::cout << "[PlannerLane] next-piece plan still running in background; "
                                  << "input/vision lanes remain independent.\n";
                        last_wait_report_ms = logical_now;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    continue;
                }
            } else {
                if (preplan_valid) discard_preplan();
                if (current_plan_job_id == 0 ||
                    current_plan_job_epoch != coordinator.epoch()) {
                    if (current_plan_job_id) planner_lane.discard(current_plan_job_id);
                    current_plan_job_id = 0;
                    submit_current_plan_job();
                }
                if (current_plan_job_id &&
                    planner_lane.take_result(current_plan_job_id, plan_result)) {
                    have_result = true;
                    current_plan_job_id = 0;
                } else {
                    const auto logical_now = coordinator.logical_elapsed_ms();
                    if (planner_wait_started_ms != 0 &&
                        logical_now - planner_wait_started_ms >= 500 &&
                        logical_now - last_wait_report_ms >= 500) {
                        std::cout << "[PlannerLane] planning current piece asynchronously; "
                                  << "vision capture continues.\n";
                        last_wait_report_ms = logical_now;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    continue;
                }
            }

            if (!have_result) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            if (!plan_result.error.empty()) {
                std::cout << "[PlannerLane] error: " << plan_result.error << "\n";
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                continue;
            }
            if (!plan_result.plan) {
                diagnostics.event("calibration_no_plan", manager->state(),
                    "async planner returned no legal placement from localized position");
                std::cout << "[PlannerLane] no legal target from current position; requesting fresh vision.\n";
                route_waiting = true;
                VisionRequest request;
                request.request_id = next_vision_request_id++;
                request.epoch = coordinator.epoch();
                request.after_sequence = vision_lane.latest_sequence();
                request.expected_piece = *manager->state().current_piece;
                request.settled_board = manager->state().board;
                request.hint = active_piece_state;
                request.last_action_rotation = active_piece_state
                    ? active_piece_state->last_action_rotation : false;
                active_vision_request_id = request.request_id;
                vision_after_sequence = request.after_sequence;
                last_vision_sequence = request.after_sequence;
                pending_started = Clock::now();
                last_wait_report = pending_started;
                wait_samples = 0;
                vision_lane.request(request);
                continue;
            }

            Plan plan = *plan_result.plan;
            if (plan.based_on_version != manager->state().version) {
                current_plan_job_id = 0;
                continue;
            }
            if (plan.use_hold && (hold_used_for_piece || force_no_hold_for_current)) {
                current_plan_job_id = 0;
                continue;
            }

            GameState expected = future_state_after(manager->state(), plan);
            if (!expected.current_piece) {
                // Do not hard-drop a final piece when the visible Next queue is incomplete.
                std::this_thread::sleep_for(std::chrono::milliseconds(3));
                continue;
            }

            active_plan = plan;
            expected_after_lock = expected;
            diagnostics.event("async_plan_selected", manager->state(), plan_description(plan));
            std::cout << "Plan #" << (pieces_played + 1) << ": "
                      << plan_description(plan) << "\n";

            // Launch the following piece's plan while this piece is still being
            // moved and visually verified. This is the key overlapping lane.
            launch_preplan();

            if (plan.use_hold) {
                hold_used_for_piece = true;
                if (!submit_one_action(Action::Hold)) {
                    signal_recovery("HOLD input was rejected; no blind retry will be issued.");
                }
                continue;
            }

            // The initial route is also computed by the Vision lane from a
            // fresh frame. Planning and visual localization therefore overlap;
            // the Host never sends from a stale spawn coordinate.
            if (!request_active_observation(false)) {
                signal_recovery("Could not queue the asynchronous route/localization request.");
            }
            continue;
        }

        if (!active_plan || !route_ready || !route_after_observation) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }

        const Action next_action = route_after_observation->empty()
            ? Action::HardDrop : route_after_observation->front();
        std::vector<Action> horizontal_chunk;
        if (config.batch_execution &&
            (next_action == Action::Left || next_action == Action::Right)) {
            const Action direction = next_action;
            for (const Action candidate : *route_after_observation) {
                if (candidate != direction || horizontal_chunk.size() >= 4u) break;
                horizontal_chunk.push_back(candidate);
            }
        }
        route_ready = false;
        route_after_observation.reset();
        if (next_action == Action::HardDrop && !expected_after_lock) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }
        const bool submitted = horizontal_chunk.size() > 1u
            ? submit_horizontal_batch(horizontal_chunk)
            : submit_one_action(next_action);
        if (!submitted) {
            signal_recovery("Input lane rejected a calibrated action/chunk: " + error);
            continue;
        }
    }
}

} // namespace topbot