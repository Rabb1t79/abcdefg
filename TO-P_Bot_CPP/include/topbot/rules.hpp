#pragma once
#include "topbot/types.hpp"
#include <optional>
#include <vector>
#include <unordered_set>

namespace topbot {

const std::array<Point, 4>& shape(Piece piece, int rotation);
std::array<Point, 5> rotation_kicks(Piece piece, int from_rotation, int to_rotation);
bool fits(const Board& board, Piece piece, int rotation, int x, int y) noexcept;
std::vector<Placement> enumerate_placements(
    const Board& board, Piece piece, std::optional<PieceState> start = std::nullopt);
std::optional<std::vector<Action>> harddrop_route(
    const Board& board, Piece piece, const PieceState& start, const Placement& target);
std::vector<Placement> harddrop_reachable_placements(
    const Board& board, Piece piece, const PieceState& start);
int detect_tspin(const Board& board_before_lock, Piece piece, const PieceState& placement) noexcept;
Transition apply_transition(const Board& board, Piece piece, const Placement& placement,
                            bool back_to_back, int combo);

} // namespace topbot
