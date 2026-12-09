#pragma once

#include <atomic>
#include <deque>
#include <mutex>
#include <memory>
#include <optional>
#include <string>

namespace topbot {

enum class LiveCommand : int {
    None = 0,
    Toggle = 1,
    StopRuntime = 2,
    VisionDump = 3,
    EmergencyStop = 4
};

enum class LiveStatus : int {
    Starting = 0,
    Paused = 1,
    Running = 2,
    PausePending = 3,
    Recovering = 4,
    Stopped = 5,
    Failed = 6,
    Scanning = 7,
    Stopping = 8
};

// Thread-safe bridge between the GUI and the existing runtime host.
struct LiveControl {
    std::atomic<int> command{static_cast<int>(LiveCommand::None)};
    std::atomic<int> speed_percent{150};
    std::atomic<LiveStatus> status{LiveStatus::Paused};
    std::mutex log_mutex;
    std::deque<std::string> log_lines;
};

struct LiveConfig {
    std::wstring window_title_token{L"tetris"};
    std::optional<char> initial_hold{};
    int search_depth{2};
    int beam_width{8};
    int spawn_timeout_seconds{12};
    int capture_error_timeout_ms{1500};
    int max_visual_mismatch_cells{6};
    int key_hold_ms{28};
    int hold_key_ms{36};
    int i_rotation_key_ms{48};
    int poll_interval_ms{8};
    bool allow_hold{true};
    bool use_top_evaluator{true};
    bool batch_execution{false};
    std::shared_ptr<LiveControl> control{};
};

int run_live_bot(const LiveConfig& config = {});

} // namespace topbot
