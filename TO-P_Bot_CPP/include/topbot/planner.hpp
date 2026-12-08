#pragma once
#include "topbot/evaluator.hpp"
#include "topbot/rules.hpp"
#include <optional>
#include <vector>

namespace topbot {

class Planner {
public:
    explicit Planner(SearchConfig config = {});
    std::optional<Plan> plan(const GameState& game,
                             std::optional<PieceState> current_state = std::nullopt) const;
    const SearchConfig& config() const noexcept { return config_; }
private:
    SearchConfig config_;
};

} // namespace topbot
