#pragma once
#include <optional>
#include <string>

namespace topbot {

struct LiveConfig {
    std::wstring window_title_token{L"tetris"};
    std::optional<char> initial_hold{};
    int search_depth{2};
    int beam_width{2};
    int spawn_timeout_seconds{12};
    int capture_error_timeout_ms{1500};
    int max_visual_mismatch_cells{6};
    int key_hold_ms{20};
    int hold_key_ms{22};
    int i_rotation_key_ms{42};
    int poll_interval_ms{8};
    bool allow_hold{true};
    bool use_top_evaluator{true};
};

int run_live_bot(const LiveConfig& config = {});

} // namespace topbot
