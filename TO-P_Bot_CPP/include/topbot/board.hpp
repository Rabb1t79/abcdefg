#pragma once
#include "topbot/types.hpp"
#include <optional>

namespace topbot {

BoardDifference compare_boards(const Board& expected, const Board& observed);
Board lock_piece_no_clear(const Board& board, Piece piece, int rotation, int x, int y);
std::pair<Board, int> clear_full_lines(const Board& board);
std::string board_to_ascii(const Board& board);

} // namespace topbot
