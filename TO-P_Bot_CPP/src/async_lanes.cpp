#include "topbot/async_lanes.hpp"

#include "topbot/calibration_module.hpp"
#include "topbot/rules.hpp"

#include <algorithm>
#include <exception>
#include <chrono>
#include <utility>

namespace topbot::runtime {

LaneCoordinator::LaneCoordinator() : started_(std::chrono::steady_clock::now()) {}

std::uint64_t LaneCoordinator::epoch() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return epoch_;
}

LaneCoordinator::Phase LaneCoordinator::phase() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return phase_;
}

bool LaneCoordinator::correcting() const {
    return phase() == Phase::Correcting;
}

bool LaneCoordinator::accepts(std::uint64_t epoch_value) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return phase_ == Phase::Running && epoch_ == epoch_value;
}

bool LaneCoordinator::wait_until_running(std::uint64_t epoch_value,
                                         const std::atomic<bool>& stop_flag) {
    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait_for(lock, std::chrono::milliseconds(10), [&] {
        return stop_flag.load() || phase_ == Phase::Stopped ||
               (phase_ == Phase::Running && epoch_ == epoch_value) ||
               epoch_ != epoch_value;
    });
    return !stop_flag.load() && phase_ == Phase::Running && epoch_ == epoch_value;
}

std::uint64_t LaneCoordinator::enter_correction(const std::string& reason) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (phase_ != Phase::Correcting) {
        phase_ = Phase::Correcting;
        correction_started_ = std::chrono::steady_clock::now();
        correction_reason_ = reason;
        ++epoch_;
    } else if (!reason.empty()) {
        correction_reason_ = reason;
    }
    cv_.notify_all();
    return epoch_;
}

std::uint64_t LaneCoordinator::synchronize_after_correction() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (phase_ == Phase::Correcting) {
        paused_total_ += std::chrono::steady_clock::now() - correction_started_;
        correction_started_ = {};
        correction_reason_.clear();
        phase_ = Phase::Running;
        ++epoch_;
    }
    cv_.notify_all();
    return epoch_;
}

std::uint64_t LaneCoordinator::logical_elapsed_ms() const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto paused = paused_total_;
    if (phase_ == Phase::Correcting)
        paused += std::chrono::steady_clock::now() - correction_started_;
    const auto elapsed = std::chrono::steady_clock::now() - started_ - paused;
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());
}

void LaneCoordinator::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        phase_ = Phase::Stopped;
        ++epoch_;
    }
    cv_.notify_all();
}

AsyncVisionLane::AsyncVisionLane(std::wstring title_token)
    : title_token_(std::move(title_token)) {}

AsyncVisionLane::~AsyncVisionLane() {
    stop();
}

bool AsyncVisionLane::start(std::string* error) {
    if (worker_.joinable()) return started_ok_;
    stopping_.store(false);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        startup_complete_ = false;
        started_ok_ = false;
        last_capture_error_.clear();
    }
    try {
        worker_ = std::thread([this] { run(); });
    } catch (const std::exception& ex) {
        if (error) *error = ex.what();
        return false;
    }
    std::unique_lock<std::mutex> lock(mutex_);
    const bool ready = cv_.wait_for(lock, std::chrono::seconds(2),
        [this] { return startup_complete_ || stopping_.load(); });
    if (!ready || !started_ok_) {
        if (error) *error = last_capture_error_.empty()
            ? "Vision lane startup timed out." : last_capture_error_;
        stopping_.store(true);
        lock.unlock();
        cv_.notify_all();
        if (worker_.joinable()) worker_.join();
        return false;
    }
    return true;
}

void AsyncVisionLane::stop() noexcept {
    stopping_.store(true);
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
}

void AsyncVisionLane::request(const VisionRequest& request_value) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        request_ = request_value;
        latest_result_.reset();
        last_capture_error_.clear();
    }
    cv_.notify_one();
}

std::uint64_t AsyncVisionLane::latest_sequence() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return latest_sequence_;
}

bool AsyncVisionLane::take_result(std::uint64_t request_id,
                                  std::uint64_t after_sequence,
                                  VisionResult& result) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!latest_result_ || latest_result_->request_id != request_id ||
        latest_result_->sequence <= after_sequence)
        return false;
    result = *latest_result_;
    return true;
}

bool AsyncVisionLane::take_queue(std::vector<Piece>& queue) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (queue_generation_ == consumed_queue_generation_ || latest_queue_.empty())
        return false;
    consumed_queue_generation_ = queue_generation_;
    queue = latest_queue_;
    return true;
}

std::string AsyncVisionLane::last_capture_error() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return last_capture_error_;
}

void AsyncVisionLane::run() {
    CalibrationModule calibration;
    std::string error;
    if (!calibration.load(&error)) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            last_capture_error_ = error;
            startup_complete_ = true;
            started_ok_ = false;
        }
        cv_.notify_all();
        return;
    }

    Win32WindowCapture capture(title_token_);
    if (!capture.locate(&error)) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            last_capture_error_ = error;
            startup_complete_ = true;
            started_ok_ = false;
        }
        cv_.notify_all();
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        startup_complete_ = true;
        started_ok_ = true;
        last_capture_error_.clear();
    }
    cv_.notify_all();

    BoardRecognizer recognizer;
    Frame frame;
    constexpr auto kCaptureFramePeriod = std::chrono::microseconds(16667);
    auto next_capture = std::chrono::steady_clock::now();
    auto last_queue_scan = std::chrono::steady_clock::now() -
                           std::chrono::milliseconds(100);
    while (!stopping_.load()) {
        const auto before_capture = std::chrono::steady_clock::now();
        if (before_capture < next_capture)
            std::this_thread::sleep_until(next_capture);
        const auto sample_begin = std::chrono::steady_clock::now();
        next_capture = sample_begin + kCaptureFramePeriod;
        error.clear();
        if (!capture.capture(frame, &error)) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                last_capture_error_ = error;
            }
            std::this_thread::sleep_until(next_capture);
            continue;
        }

        const auto capture_end = std::chrono::steady_clock::now();

        if (capture_end - last_queue_scan >= std::chrono::milliseconds(80)) {
            auto queue = recognizer.read_queue(frame);
            if (!queue.empty()) {
                std::lock_guard<std::mutex> lock(mutex_);
                latest_queue_ = std::move(queue);
                ++queue_generation_;
            }
            last_queue_scan = capture_end;
        }

        std::optional<VisionRequest> request_copy;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            latest_sequence_ = frame.sequence;
            if (request_ && frame.sequence > request_->after_sequence)
                request_copy = request_;
        }

        if (request_copy) {
            VisionResult result;
            result.request_id = request_copy->request_id;
            result.epoch = request_copy->epoch;
            result.sequence = frame.sequence;
            result.capture_us = std::chrono::duration_cast<std::chrono::microseconds>(
                capture_end - sample_begin).count();

            TopbotCalibrationRequest calibration_request{};
            calibration_request.struct_size = sizeof(calibration_request);
            calibration_request.expected_piece =
                static_cast<std::uint32_t>(request_copy->expected_piece);
            calibration_request.expected_action =
                static_cast<std::uint32_t>(request_copy->expected_action);
            calibration_request.expected_state_valid =
                request_copy->expected_state ? 1u : 0u;
            calibration_request.expected_last_action_rotation =
                request_copy->last_action_rotation ? 1u : 0u;
            if (request_copy->expected_state) {
                calibration_request.expected_x = request_copy->expected_state->x;
                calibration_request.expected_y = request_copy->expected_state->y;
                calibration_request.expected_rotation = request_copy->expected_state->rotation;
                calibration_request.expected_last_action_rotation =
                    request_copy->expected_state->last_action_rotation ? 1u : 0u;
            }
            calibration_request.resolve_lock = request_copy->resolve_lock ? 1u : 0u;
            calibration_request.fallback_valid = request_copy->fallback_piece ? 1u : 0u;
            if (request_copy->fallback_piece) {
                calibration_request.fallback_piece =
                    static_cast<std::uint32_t>(*request_copy->fallback_piece);
                calibration_request.fallback_x = request_copy->fallback_hint
                    ? request_copy->fallback_hint->x : kSpawnX;
                calibration_request.fallback_y = request_copy->fallback_hint
                    ? request_copy->fallback_hint->y : kSpawnY;
                calibration_request.fallback_rotation = request_copy->fallback_hint
                    ? request_copy->fallback_hint->rotation : 0;
                calibration_request.fallback_target_y = request_copy->fallback_target_y;
                calibration_request.fallback_last_action_rotation =
                    request_copy->fallback_hint &&
                    request_copy->fallback_hint->last_action_rotation ? 1u : 0u;
                const Board& fallback_board = request_copy->fallback_settled_board
                    ? *request_copy->fallback_settled_board : request_copy->settled_board;
                std::copy(fallback_board.rows.begin(), fallback_board.rows.end(),
                          calibration_request.fallback_settled_rows);
            }
            std::copy(request_copy->settled_board.rows.begin(),
                      request_copy->settled_board.rows.end(),
                      calibration_request.settled_rows);

            TopbotCalibrationResult calibration_result{};
            calibration_result.struct_size = sizeof(calibration_result);
            const auto recognition_begin = std::chrono::steady_clock::now();
            result.calibration_status = calibration.check(
                frame, calibration_request, calibration_result, &error);
            result.recognition_us = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - recognition_begin).count();
            if (result.calibration_status < 0) {
                result.error = error.empty() ? "Calibration.dll verification failed." : error;
                result.calibration_status = 2;
            } else {
                std::copy(calibration_result.observed_rows,
                          calibration_result.observed_rows + kBoardHeight,
                          result.observed_board.rows.begin());
                result.lock_found = calibration_result.lock_found != 0u;
                result.fallback_match = calibration_result.fallback_match != 0u;
                result.board_match = calibration_result.board_match != 0u;
                result.missing_cells = calibration_result.missing_cells;
                result.added_cells = calibration_result.added_cells;
                if (calibration_result.active_valid) {
                    result.active = PieceState{
                        static_cast<Piece>(calibration_result.active_piece),
                        calibration_result.active_rotation,
                        calibration_result.active_x,
                        calibration_result.active_y,
                        calibration_result.active_last_action_rotation != 0u};
                    if (request_copy->rotation_attempt && request_copy->hint) {
                        result.active->last_action_rotation =
                            request_copy->hint->last_action_rotation ||
                            result.active->rotation != request_copy->hint->rotation;
                    }
                }
                if (result.lock_found) {
                    std::copy(calibration_result.actual_settled_rows,
                              calibration_result.actual_settled_rows + kBoardHeight,
                              result.actual_settled.rows.begin());
                }
            }

            if (result.active && request_copy->target &&
                !request_copy->resolve_lock && !result.fallback_match) {
                const auto route_begin = std::chrono::steady_clock::now();
                result.route = harddrop_route(request_copy->settled_board,
                    request_copy->expected_piece, *result.active, *request_copy->target);
                result.route_computed = true;
                result.route_us = std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - route_begin).count();
            }

            result.total_us = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - sample_begin).count();
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (request_ && request_->request_id == request_copy->request_id)
                    latest_result_ = std::move(result);
            }
        }

        cv_.notify_all();
        std::this_thread::sleep_until(next_capture);
    }
}

AsyncPlannerLane::AsyncPlannerLane(LaneCoordinator& coordinator, std::size_t workers)
    : coordinator_(coordinator) {
    workers = std::clamp<std::size_t>(workers, 1, 4);
    workers_.reserve(workers);
    for (std::size_t i = 0; i < workers; ++i)
        workers_.emplace_back([this] { worker_loop(); });
}

AsyncPlannerLane::~AsyncPlannerLane() {
    stop();
}

std::uint64_t AsyncPlannerLane::submit(const GameState& state,
                                       std::optional<PieceState> active_piece,
                                       const SearchConfig& config,
                                       std::uint64_t epoch_value) {
    std::uint64_t id = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_.load()) return 0;
        id = next_job_id_++;
        jobs_.push_back(Job{id, epoch_value, state, active_piece, config});
    }
    cv_.notify_one();
    return id;
}

bool AsyncPlannerLane::take_result(std::uint64_t job_id, PlannerJobResult& result) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = std::find_if(results_.begin(), results_.end(),
        [job_id](const PlannerJobResult& r) { return r.job_id == job_id; });
    if (it == results_.end()) return false;
    result = std::move(*it);
    results_.erase(it);
    return true;
}

void AsyncPlannerLane::discard(std::uint64_t job_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    jobs_.erase(std::remove_if(jobs_.begin(), jobs_.end(),
        [job_id](const Job& job) { return job.id == job_id; }), jobs_.end());
    results_.erase(std::remove_if(results_.begin(), results_.end(),
        [job_id](const PlannerJobResult& r) { return r.job_id == job_id; }), results_.end());
}

void AsyncPlannerLane::stop() noexcept {
    stopping_.store(true);
    cv_.notify_all();
    for (auto& worker : workers_)
        if (worker.joinable()) worker.join();
    workers_.clear();
}

void AsyncPlannerLane::worker_loop() {
    while (!stopping_.load()) {
        Job job;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this] { return stopping_.load() || !jobs_.empty(); });
            if (stopping_.load()) return;
            job = std::move(jobs_.front());
            jobs_.pop_front();
        }

        if (!coordinator_.wait_until_running(job.epoch, stopping_))
            continue;

        PlannerJobResult result;
        result.job_id = job.id;
        result.epoch = job.epoch;
        result.state_version = job.state.version;
        try {
            Planner planner(job.config);
            result.plan = planner.plan(job.state, job.active_piece);
        } catch (const std::exception& ex) {
            result.error = ex.what();
        } catch (...) {
            result.error = "Unknown planner worker exception.";
        }

        if (!coordinator_.accepts(job.epoch))
            continue;

        {
            std::lock_guard<std::mutex> lock(mutex_);
            results_.push_back(std::move(result));
            while (results_.size() > 16) results_.pop_front();
        }
        cv_.notify_all();
    }
}

} // namespace topbot::runtime
