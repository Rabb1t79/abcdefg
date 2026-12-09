#pragma once
#include "topbot/types.hpp"
#include <optional>

namespace topbot {

struct ReconcileResult {
    BoardDifference difference{};
    bool stable{false};
    bool recovery_required{false};
};

// Owns the only authoritative GameState. Vision observations are evidence, not
// state mutations. A lock commit is version-checked and a recovery requires a
// stable repeated observation plus an explicit caller decision.
class StateManager {
public:
    explicit StateManager(GameState initial = {});
    const GameState& state() const noexcept { return state_; }
    bool commit_lock(const Plan& plan, std::string* error = nullptr);
    bool commit_lock_observed(const Plan& plan, const Board& observed_settled,
                              std::string* error = nullptr);
    bool refresh_next_queue(const std::vector<Piece>& observed, std::string* error = nullptr);
    ReconcileResult observe(const Observation& observation, int required_stable_frames = 3);
    bool accept_recovery(const Observation& observation, std::string* error = nullptr);
    void reset_observation_stability() noexcept;
private:
    GameState state_;
    std::optional<Board> previous_observation_;
    int stable_observation_count_{0};
    std::uint64_t last_observation_sequence_{0};
};

} // namespace topbot
