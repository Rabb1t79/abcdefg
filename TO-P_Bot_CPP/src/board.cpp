#include "topbot/board.hpp"
#include "topbot/rules.hpp"
#include <stdexcept>

namespace topbot {

BoardDifference compare_boards(const Board& expected, const Board& observed) {
    BoardDifference diff;
    for (int y = 0; y < kBoardHeight; ++y) {
        for (int x = 0; x < kBoardWidth; ++x) {
            const bool a = expected.occupied(x, y);
            const bool b = observed.occupied(x, y);
            if (a && !b) { ++diff.missing_cells; diff.missing.push_back({x, y}); }
            if (!a && b) { ++diff.added_cells; diff.added.push_back({x, y}); }
        }
    }
    return diff;
}

Board lock_piece_no_clear(const Board& board, Piece piece, int rotation, int x, int y) {
    if (!fits(board, piece, rotation, x, y))
        throw std::invalid_argument("cannot lock a colliding/out-of-bounds piece");
    Board result = board;
    for (const auto cell : shape(piece, rotation)) {
        const int px = x + cell.x;
        const int py = y + cell.y;
        result.rows[static_cast<std::size_t>(py)] |= static_cast<std::uint16_t>(1u << px);
    }
    return result;
}

std::pair<Board, int> clear_full_lines(const Board& board) {
    Board result{};
    int write = kBoardHeight - 1;
    int cleared = 0;
    for (int read = kBoardHeight - 1; read >= 0; --read) {
        if (board.row_full(read)) { ++cleared; continue; }
        result.rows[static_cast<std::size_t>(write--)] = board.rows[static_cast<std::size_t>(read)];
    }
    while (write >= 0) result.rows[static_cast<std::size_t>(write--)] = 0;
    return {result, cleared};
}

std::string board_to_ascii(const Board& board) { return board.render(); }

} // namespace topbot
