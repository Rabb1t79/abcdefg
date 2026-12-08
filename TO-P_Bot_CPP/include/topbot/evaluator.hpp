#pragma once
#include "topbot/types.hpp"

namespace topbot {

struct Features {
    int highest_block{0};
    int horizontal_transitions{0};
    int vertical_transitions{0};
    int blocked_cells{0};
    int wells{0};
    int filled_lines{0};
    int tetris_shape{0};
    int blocked_wells{0};
    int scan_height{kBoardHeight};
    int start_height{0};
};

struct ScoreResult {
    int score{0};
    Strategy strategy{Strategy::Tetris};
    ThinkState state{ThinkState::Build};
    Features features{};
};

struct StrategySettings {
    int hold_min_diff{0};
    int tspin_min_diff{0};
    bool enable_tspin{false};
    int build_height{-1};
    int build_min_eval{-1};
};

StrategySettings strategy_settings(Strategy strategy) noexcept;
ThinkState determine_state(const Board& board, Strategy strategy, int combo_count = 0);
Features extract_features(const Board& board, ThinkState state, Strategy strategy);
ScoreResult evaluate_board(const Board& board, Strategy strategy,
                           std::optional<ThinkState> state = std::nullopt,
                           int combo_count = 0);
int legacy_heuristic(const Board& board) noexcept;

} // namespace topbot
