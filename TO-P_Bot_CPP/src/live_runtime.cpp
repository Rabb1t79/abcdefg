#include "topbot/live_runtime.hpp"

#include "topbot/diagnostics.hpp"
#include "topbot/planner.hpp"
#include "topbot/state_manager.hpp"
#include "topbot/vision.hpp"
#include "topbot/win32_capture.hpp"
#include "topbot/win32_input.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <exception>
#include <future>
#include <iostream>
#include <memory>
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

BoardDifference compare_visible_boards(const Board& expected, const Board& observed) {
    BoardDifference diff;
    // Rows 0-1 are hidden by the game's viewport and cannot be judged from pixels.
    for (int y = kHiddenRows; y < kBoardHeight; ++y) {
        for (int x = 0; x < kBoardWidth; ++x) {
            const bool a = expected.occupied(x, y);
            const bool b = observed.occupied(x, y);
            if (a && !b) { ++diff.missing_cells; diff.missing.push_back({x, y}); }
            if (!a && b) { ++diff.added_cells; diff.added.push_back({x, y}); }
        }
    }
    return diff;
}

bool execute_plan(Win32WindowCapture& capture, Win32Input& input,
                  const Plan& plan, const LiveConfig& config, std::string* error) {
    auto send = [&](Action action, int duration) {
        if (!capture.is_foreground()) {
            if (error) *error = "Game window lost foreground before action " + to_string(action);
            return false;
        }
        if (!input.send(action, std::chrono::milliseconds(duration))) {
            if (error) *error = "SendInput failed for action " + to_string(action);
            return false;
        }
        return true;
    };

    if (plan.use_hold && !send(Action::Hold, config.hold_key_ms)) return false;
    for (const auto action : plan.placement.route) {
        int duration = config.key_hold_ms;
        if (plan.action_piece == Piece::I &&
            (action == Action::RotateCW || action == Action::RotateCCW))
            duration = config.i_rotation_key_ms;
        if (!send(action, duration)) return false;
    }
    // Preserve a T-Spin's final rotation and let the game gravity lock it.
    if (plan.predicted_transition.tspin_kind == 0)
        return send(Action::HardDrop, config.key_hold_ms);
    return true;
}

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
    Win32Input input;
    BoardRecognizer recognizer;
    DiagnosticLog diagnostics(log_path());
    const SearchConfig search_config = make_search_config(config);
    const Planner planner(search_config);

    std::cout << "TO-P Bot C++ live runtime 0.2\n"
              << "F9 start/pause | F8 vision dump | F10 exit\n"
              << "Start from a fresh single-player game with an empty field. HOLD initial="
              << (config.initial_hold ? std::string(1, *config.initial_hold) : "empty") << "\n"
              << "The first piece is color-identified; later piece type comes from trusted Next[0].\n"
              << "Log: topbot_live.log (next to the executable)\n";

    bool running = false;
    // A manually paused bot can resume. Any uncertain in-game transition latches
    // recovery and forbids reusing the stale in-memory board on a later F9 press.
    bool recovery_latched = false;
    bool previous_f9 = false, previous_f8 = false, previous_f10 = false;
    bool initialized = false;
    bool waiting_for_spawn = false;
    std::optional<StateManager> manager;
    std::optional<Plan> pending_lock_plan;
    std::optional<GameState> pending_next_state;
    // A first-cell spawn detector can infer the piece's current vertical offset.
    // Keep that observation so the first route starts from the actual visible state,
    // not an assumed pristine spawn coordinate.
    std::optional<PieceState> current_spawn_state;
    std::future<std::optional<Plan>> preplan_future;
    bool preplan_valid = false;
    Clock::time_point spawn_wait_started{};
    Clock::time_point capture_error_started{};
    std::uint64_t pieces_played = 0;
    std::uint64_t lines_total = 0;

    while (true) {
        if (key_pressed_edge(kVkF10, previous_f10)) {
            std::cout << "Exit requested.\n";
            input.release_all();
            return 0;
        }
        if (key_pressed_edge(kVkF8, previous_f8)) {
            Frame frame;
            if (capture.capture(frame, &error)) print_snapshot(frame, recognizer);
            else std::cout << "Vision capture failed: " << error << "\n";
        }
        if (key_pressed_edge(kVkF9, previous_f9)) {
            if (running) {
                running = false;
                std::cout << ">> PAUSED\n";
                input.release_all();
            } else if (recovery_latched) {
                std::cout << "Recovery is latched: this process cannot resume with stale game state. "
                             "Exit with F10, restart on a fresh single-player game, then press F9.\n";
            } else if (!capture.bring_to_front(&error)) {
                std::cout << "Cannot start: " << error << "\n";
            } else {
                running = true;
                std::cout << ">> RUN\n";
            }
        }
        if (!running) {
            std::this_thread::sleep_for(std::chrono::milliseconds(40));
            continue;
        }
        if (!capture.is_foreground()) {
            std::cout << "Game window lost foreground; input paused. Click game and press F9.\n";
            running = false;
            input.release_all();
            continue;
        }

        Frame frame;
        if (!capture.capture(frame, &error)) {
            if (capture_error_started == Clock::time_point{}) capture_error_started = Clock::now();
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - capture_error_started).count();
            if (elapsed >= config.capture_error_timeout_ms) {
                const GameState empty_state{};
                diagnostics.event("capture_timeout", manager ? manager->state() : empty_state, error);
                std::cout << "Capture unavailable for " << elapsed << "ms: " << error << "; paused.\n";
                running = false;
                if (waiting_for_spawn) recovery_latched = true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(config.poll_interval_ms));
            continue;
        }
        capture_error_started = Clock::time_point{};
        const Board observed_board = recognizer.read_board(frame);
        const auto visible_queue = recognizer.read_queue(frame);

        if (!initialized) {
            const auto initial_piece = recognizer.identify_initial_piece_by_color(frame, observed_board);
            if (!initial_piece) {
                std::cout << "Waiting for a clearly visible first piece in the spawn area...\n";
                std::this_thread::sleep_for(std::chrono::milliseconds(config.poll_interval_ms));
                continue;
            }
            const auto initial_spawn = recognizer.detect_trusted_spawn(frame, observed_board, Board{}, *initial_piece);
            if (!initial_spawn) {
                std::cout << "Detected first-piece color " << to_char(*initial_piece)
                          << " but no matching spawn cell yet.\n";
                std::this_thread::sleep_for(std::chrono::milliseconds(config.poll_interval_ms));
                continue;
            }
            if (visible_queue.empty()) {
                std::cout << "Current piece=" << to_char(*initial_piece)
                          << ", but Next preview is not readable yet. Waiting.\n";
                std::this_thread::sleep_for(std::chrono::milliseconds(config.poll_interval_ms));
                continue;
            }
            GameState initial;
            initial.board = Board{}; // fresh-game invariant: never seed from Ghost-contaminated pixels
            initial.current_piece = *initial_piece;
            initial.next_queue = visible_queue;
            initial.hold = parse_hold(config.initial_hold);
            initial.version = 1;
            manager.emplace(std::move(initial));
            current_spawn_state = initial_spawn->state;
            initialized = true;
            std::cout << "Initialized fresh game: current=" << to_char(*initial_piece)
                      << " Next=" << queue_text(visible_queue) << "\n";
            diagnostics.event("game_initialized", manager->state(), "fresh game initialized from current-piece color and Next preview");
        } else if (waiting_for_spawn) {
            if (!pending_lock_plan || !pending_next_state || !pending_next_state->current_piece) {
                const auto& state = manager->state();
                std::cout << "Pending lock state is incomplete; entering recovery pause.\n";
                diagnostics.event("pending_state_invalid", state, "pending plan or expected next piece is missing");
                running = false;
                recovery_latched = true;
                waiting_for_spawn = false;
                continue;
            }
            const Piece expected_piece = *pending_next_state->current_piece;
            const auto spawn = recognizer.detect_trusted_spawn(
                frame, observed_board, pending_next_state->board, expected_piece);
            if (!spawn) {
                const auto age = std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - spawn_wait_started).count();
                if (age >= config.spawn_timeout_seconds) {
                    diagnostics.event("spawn_timeout", manager->state(), "next piece did not appear; predicted lock was NOT committed");
                    std::cout << "Spawn timeout after " << age
                              << "s. Predicted lock was not committed; paused for diagnosis.\n";
                    running = false;
                    recovery_latched = true;
                    waiting_for_spawn = false;
                    preplan_valid = false;
                    pending_lock_plan.reset();
                    pending_next_state.reset();
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(config.poll_interval_ms));
                continue;
            }

            // Remove the visible subset of the newly spawned piece from the
            // screenshot before comparing the settled field. This is a guard,
            // not a resynchronization: large differences stop the bot and the
            // observed pixels never overwrite the authoritative board.
            Board observed_settled = observed_board;
            for (const auto cell : spawn->observed_piece_cells) {
                observed_settled.rows[static_cast<std::size_t>(cell.y)] &=
                    static_cast<std::uint16_t>(~(1u << cell.x));
            }
            int ghost_cells_filtered = 0;
            for (const auto cell : spawn->projected_ghost_cells) {
                if (cell.y < kHiddenRows || cell.y >= kBoardHeight) continue;
                const auto bit = static_cast<std::uint16_t>(1u << cell.x);
                if ((observed_settled.rows[static_cast<std::size_t>(cell.y)] & bit) != 0 &&
                    !pending_next_state->board.occupied(cell.x, cell.y)) {
                    observed_settled.rows[static_cast<std::size_t>(cell.y)] &=
                        static_cast<std::uint16_t>(~bit);
                    ++ghost_cells_filtered;
                }
            }
            const auto visual_difference = compare_visible_boards(
                pending_next_state->board, observed_settled);
            const int mismatch_total = visual_difference.missing_cells + visual_difference.added_cells;
            if (mismatch_total > config.max_visual_mismatch_cells) {
                const std::string message = "visible board differs from predicted lock: missing=" +
                    std::to_string(visual_difference.missing_cells) + ", added=" +
                    std::to_string(visual_difference.added_cells) +
                    "; predicted state retained and lock not committed";
                diagnostics.event("board_divergence", manager->state(), message);
                std::cout << "BOARD DIVERGENCE: " << message << "; paused before next-piece input.\n";
                running = false;
                recovery_latched = true;
                waiting_for_spawn = false;
                preplan_valid = false;
                pending_lock_plan.reset();
                pending_next_state.reset();
                continue;
            }

            // The first colored spawn cell plus a bounded board check confirms
            // the preceding piece actually locked. Only now atomically advance
            // board/HOLD/queue.
            if (!manager->commit_lock(*pending_lock_plan, &error)) {
                diagnostics.event("lock_commit_rejected", manager->state(), error);
                std::cout << "Lock commit rejected: " << error << "; paused.\n";
                running = false;
                recovery_latched = true;
                waiting_for_spawn = false;
                continue;
            }
            ++pieces_played;
            lines_total += static_cast<std::uint64_t>(pending_lock_plan->predicted_transition.lines_cleared);
            const auto& committed = manager->state();
            std::cout << "Lock confirmed v" << committed.version
                      << " action_piece=" << to_char(pending_lock_plan->action_piece)
                      << " lines=" << pending_lock_plan->predicted_transition.lines_cleared
                      << " next=" << to_char(expected_piece)
                      << " matched_spawn_cells=" << spawn->matched_cells
                      << " board_cells=" << committed.board.occupied_count()
                      << " HOLD=" << (committed.hold ? std::string(1, to_char(*committed.hold)) : "-")
                      << " total_lines=" << lines_total << "\n";
            diagnostics.event("lock_committed", committed,
                plan_description(*pending_lock_plan) + " visual_missing=" +
                std::to_string(visual_difference.missing_cells) + " visual_added=" +
                std::to_string(visual_difference.added_cells) + " ghost_filtered=" +
                std::to_string(ghost_cells_filtered));
            pending_lock_plan.reset();
            pending_next_state.reset();
            waiting_for_spawn = false;
            current_spawn_state = spawn->state;

            // The Next preview may now expose new tail pieces. It can extend a
            // matching trusted prefix, but it is never allowed to rewrite it.
            std::string queue_error;
            if (!visible_queue.empty() && !manager->refresh_next_queue(visible_queue, &queue_error)) {
                std::cout << "Preview validation warning: " << queue_error << "\n";
                diagnostics.event("preview_mismatch", manager->state(), queue_error);
            }
            std::cout << "Trusted spawn: " << to_char(expected_piece)
                      << " matched cells=" << spawn->matched_cells
                      << " offset=" << (spawn->state.y - kSpawnY) << "\n";
        }

        const auto& game_state = manager->state();
        if (!game_state.current_piece) {
            std::cout << "No trusted current piece remains in preview queue; paused safely.\n";
            diagnostics.event("queue_exhausted", game_state, "no trusted current piece after confirmed lock");
            running = false;
            recovery_latched = true;
            continue;
        }

        // The background plan must match the exact version committed only after
        // a newly spawned cell confirms the previous lock.
        std::optional<Plan> selected_plan;
        if (preplan_valid && preplan_future.valid()) {
            if (preplan_future.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
                try {
                    selected_plan = preplan_future.get();
                } catch (const std::exception& ex) {
                    diagnostics.event("preplan_exception", game_state, ex.what());
                    std::cout << "Background preplan failed; using synchronous planner: " << ex.what() << "\n";
                } catch (...) {
                    diagnostics.event("preplan_exception", game_state, "unknown background planning exception");
                }
            }
            preplan_valid = false;
        }
        if (selected_plan && (selected_plan->based_on_version != game_state.version ||
                              selected_plan->root_spawn_piece != *game_state.current_piece)) {
            diagnostics.event("stale_preplan", game_state, "preplan version or root piece mismatch; discarded");
            selected_plan.reset();
        }
        // Keep a ready preplan even when gravity has advanced the piece.
        // The route is revalidated below from the observed live spawn state;
        // only an unreachable target forces a fresh search.
        if (!selected_plan)
            selected_plan = planner.plan(game_state, current_spawn_state);
        if (!selected_plan) {
            std::cout << "No legal plan for current state; paused. Board hash=" << game_state.board.hash() << "\n";
            diagnostics.event("no_plan", game_state, "planner returned no legal plan; paused instead of retrying forever");
            running = false;
            recovery_latched = true;
            continue;
        }

        Plan plan = *selected_plan;
        auto route_start_for = [&](const Plan& candidate) {
            // Pressing C respawns the held/next piece at the game's spawn origin;
            // without HOLD, start from the first-cell position inferred by vision.
            if (!candidate.use_hold && current_spawn_state &&
                current_spawn_state->piece == candidate.action_piece)
                return *current_spawn_state;
            return PieceState{candidate.action_piece, 0, kSpawnX, kSpawnY, false};
        };
        auto verified_direct_route = harddrop_route(
            game_state.board, plan.action_piece, route_start_for(plan), plan.placement);
        if (!verified_direct_route) {
            // A preplan may target a location no longer reachable from the actual
            // fallen spawn position. Re-run the planner from the observed live
            // state before rejecting the piece.
            selected_plan = planner.plan(game_state, current_spawn_state);
            if (selected_plan) {
                plan = *selected_plan;
                verified_direct_route = harddrop_route(
                    game_state.board, plan.action_piece, route_start_for(plan), plan.placement);
            }
        }
        if (!verified_direct_route) {
            const std::string message = "no verified direct-harddrop route from the observed spawn state; no input sent";
            diagnostics.event("unsupported_route", game_state, message);
            std::cout << "Unsupported route: " << message << "; paused without sending inputs.\n";
            running = false;
            recovery_latched = true;
            preplan_valid = false;
            continue;
        }
        // Always execute the route freshly verified against this exact board.
        plan.placement.route = *verified_direct_route;
        std::cout << "Plan #" << (pieces_played + 1) << ": " << plan_description(plan) << "\n";
        if (plan.normal_score && plan.hold_score) {
            std::cout << "  HOLD scores normal=" << *plan.normal_score << " swap=" << *plan.hold_score
                      << " threshold=" << plan.hold_min_diff << " -> " << (plan.use_hold ? "C" : "keep") << "\n";
        }

        // Compute the following plan concurrently with the current action route.
        const GameState predicted_next = future_state_after(game_state, plan);
        preplan_valid = false;
        if (predicted_next.current_piece) {
            launch_preplan(preplan_future, predicted_next, search_config);
            preplan_valid = true;
            diagnostics.event("preplan_started", game_state,
                "target_version=" + std::to_string(predicted_next.version) +
                " next=" + std::string(1, to_char(*predicted_next.current_piece)));
        }

        if (!capture.is_foreground() && !capture.bring_to_front(&error)) {
            diagnostics.event("foreground_lost", game_state, error);
            std::cout << "Lost foreground before input: " << error << "; paused.\n";
            running = false;
            preplan_valid = false;
            continue;
        }
        const auto exec_started = Clock::now();
        if (!execute_plan(capture, input, plan, config, &error)) {
            input.release_all();
            diagnostics.event("input_failure", game_state, error);
            std::cout << "Input execution failed: " << error << "; predicted state not committed. Paused.\n";
            running = false;
            recovery_latched = true;
            preplan_valid = false;
            continue;
        }
        const auto exec_ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - exec_started).count();
        std::cout << "Actions sent for " << to_char(plan.action_piece) << " in " << exec_ms
                  << "ms; waiting for trusted Next[0] spawn before committing lock.\n";
        diagnostics.event("actions_sent", game_state, plan_description(plan));

        pending_lock_plan = plan;
        pending_next_state = predicted_next;
        current_spawn_state.reset();
        if (!pending_next_state->current_piece) {
            std::cout << "Preview is exhausted after the planned lock. Runtime will not guess the next piece.\n";
            diagnostics.event("preview_exhausted", game_state, "cannot identify next spawn from an empty trusted queue");
            running = false;
            recovery_latched = true;
            pending_lock_plan.reset();
            pending_next_state.reset();
            preplan_valid = false;
            continue;
        }
        waiting_for_spawn = true;
        spawn_wait_started = Clock::now();
        std::this_thread::sleep_for(std::chrono::milliseconds(config.poll_interval_ms));
    }
}

} // namespace topbot