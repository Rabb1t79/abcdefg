#pragma once

#include "topbot/planner.hpp"
#include "topbot/vision.hpp"
#include "topbot/win32_capture.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace topbot::runtime {

class LaneCoordinator {
public:
    enum class Phase { Running, Correcting, Stopped };

    LaneCoordinator();
    std::uint64_t epoch() const;
    Phase phase() const;
    bool correcting() const;
    bool accepts(std::uint64_t epoch) const;
    bool wait_until_running(std::uint64_t epoch, const std::atomic<bool>& stop);
    std::uint64_t enter_correction(const std::string& reason);
    std::uint64_t synchronize_after_correction();
    std::uint64_t logical_elapsed_ms() const;
    void stop();

private:
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    Phase phase_{Phase::Running};
    std::uint64_t epoch_{1};
    std::chrono::steady_clock::time_point started_;
    std::chrono::steady_clock::time_point correction_started_{};
    std::chrono::steady_clock::duration paused_total_{};
    std::string correction_reason_;
};

struct VisionRequest {
    std::uint64_t request_id{};
    std::uint64_t epoch{};
    std::uint64_t after_sequence{};
    Piece expected_piece{Piece::I};
    Board settled_board{};
    std::optional<PieceState> hint;
    std::optional<Piece> fallback_piece;
    std::optional<PieceState> fallback_hint;
    int fallback_target_y{0};
    std::optional<Board> fallback_settled_board;
    Action expected_action{Action::Left};
    std::optional<PieceState> expected_state;
    bool last_action_rotation{false};
    bool rotation_attempt{false};
    std::optional<Placement> target;
    bool resolve_lock{false};
};

struct VisionResult {
    std::uint64_t request_id{};
    std::uint64_t epoch{};
    std::uint64_t sequence{};
    Board observed_board{};
    Board actual_settled{};
    std::optional<PieceState> active;
    bool fallback_match{false};
    int calibration_status{2}; // 1=verified, 0=mismatch, 2=not localizable yet
    bool lock_found{false};
    bool board_match{false};
    int missing_cells{0};
    int added_cells{0};
    std::optional<std::vector<Action>> route;
    bool route_computed{false};
    std::int64_t capture_us{};
    std::int64_t recognition_us{};
    std::int64_t route_us{};
    std::int64_t total_us{};
    std::string error;
};

class AsyncVisionLane {
public:
    explicit AsyncVisionLane(std::wstring title_token);
    ~AsyncVisionLane();
    AsyncVisionLane(const AsyncVisionLane&) = delete;
    AsyncVisionLane& operator=(const AsyncVisionLane&) = delete;

    bool start(std::string* error = nullptr);
    void stop() noexcept;
    void request(const VisionRequest& request);
    std::uint64_t latest_sequence() const;
    bool take_result(std::uint64_t request_id, std::uint64_t after_sequence,
                     VisionResult& result);
    bool take_queue(std::vector<Piece>& queue);
    std::string last_capture_error() const;

private:
    void run();

    std::wstring title_token_;
    std::atomic<bool> stopping_{false};
    std::thread worker_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::optional<VisionRequest> request_;
    bool startup_complete_{false};
    bool started_ok_{false};
    std::optional<VisionResult> latest_result_;
    std::vector<Piece> latest_queue_;
    std::uint64_t latest_sequence_{0};
    std::uint64_t queue_generation_{0};
    std::uint64_t consumed_queue_generation_{0};
    std::string last_capture_error_;
};

struct PlannerJobResult {
    std::uint64_t job_id{};
    std::uint64_t epoch{};
    std::uint64_t state_version{};
    std::optional<Plan> plan;
    std::string error;
};

class AsyncPlannerLane {
public:
    explicit AsyncPlannerLane(LaneCoordinator& coordinator, std::size_t workers = 2);
    ~AsyncPlannerLane();
    AsyncPlannerLane(const AsyncPlannerLane&) = delete;
    AsyncPlannerLane& operator=(const AsyncPlannerLane&) = delete;

    std::uint64_t submit(const GameState& state,
                         std::optional<PieceState> active_piece,
                         const SearchConfig& config,
                         std::uint64_t epoch);
    bool take_result(std::uint64_t job_id, PlannerJobResult& result);
    void discard(std::uint64_t job_id);
    void stop() noexcept;

private:
    struct Job {
        std::uint64_t id{};
        std::uint64_t epoch{};
        GameState state;
        std::optional<PieceState> active_piece;
        SearchConfig config;
    };
    void worker_loop();

    LaneCoordinator& coordinator_;
    std::atomic<bool> stopping_{false};
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<Job> jobs_;
    std::deque<PlannerJobResult> results_;
    std::vector<std::thread> workers_;
    std::uint64_t next_job_id_{1};
};

} // namespace topbot::runtime
