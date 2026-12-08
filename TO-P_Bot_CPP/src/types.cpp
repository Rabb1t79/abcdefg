#include "topbot/types.hpp"
#include <algorithm>

namespace topbot {

char to_char(Piece piece) noexcept {
    switch (piece) {
    case Piece::I: return 'I'; case Piece::J: return 'J'; case Piece::L: return 'L';
    case Piece::O: return 'O'; case Piece::S: return 'S'; case Piece::T: return 'T';
    case Piece::Z: return 'Z';
    }
    return '?';
}

std::optional<Piece> piece_from_char(char value) noexcept {
    switch (value) {
    case 'I': case 'i': return Piece::I;
    case 'J': case 'j': return Piece::J;
    case 'L': case 'l': return Piece::L;
    case 'O': case 'o': return Piece::O;
    case 'S': case 's': return Piece::S;
    case 'T': case 't': return Piece::T;
    case 'Z': case 'z': return Piece::Z;
    default: return std::nullopt;
    }
}

std::string to_string(Action action) {
    switch (action) {
    case Action::Left: return "L"; case Action::Right: return "R";
    case Action::Down: return "D"; case Action::RotateCW: return "CW";
    case Action::RotateCCW: return "CCW"; case Action::HardDrop: return "HARD_DROP";
    case Action::Hold: return "HOLD";
    }
    return "UNKNOWN";
}

std::string to_string(Strategy strategy) {
    switch (strategy) {
    case Strategy::Tetris: return "tetris"; case Strategy::Ren: return "ren";
    case Strategy::TSpin: return "tspin"; case Strategy::Classic: return "classic";
    case Strategy::Beginner: return "beginner";
    case Strategy::TetrisBeginner: return "tetris_beginner";
    }
    return "unknown";
}

std::string to_string(RuntimeState state) {
    switch (state) {
    case RuntimeState::Idle: return "idle"; case RuntimeState::Planning: return "planning";
    case RuntimeState::PlanReady: return "plan_ready"; case RuntimeState::Executing: return "executing";
    case RuntimeState::AwaitingLock: return "awaiting_lock"; case RuntimeState::AwaitingSpawn: return "awaiting_spawn";
    case RuntimeState::RecoveryRequired: return "recovery_required"; case RuntimeState::Paused: return "paused";
    case RuntimeState::Stopped: return "stopped";
    }
    return "unknown";
}

int Board::occupied_count() const noexcept {
    int count = 0;
    for (const auto row : rows) {
#if defined(__GNUC__) || defined(__clang__)
        count += __builtin_popcount(static_cast<unsigned>(row));
#else
        auto value = row;
        while (value) { value &= static_cast<std::uint16_t>(value - 1); ++count; }
#endif
    }
    return count;
}

std::uint64_t Board::hash() const noexcept {
    // FNV-1a over the fixed board representation.
    std::uint64_t h = 1469598103934665603ull;
    for (const auto row : rows) {
        h ^= static_cast<std::uint8_t>(row & 0xffu); h *= 1099511628211ull;
        h ^= static_cast<std::uint8_t>((row >> 8) & 0xffu); h *= 1099511628211ull;
    }
    return h;
}

std::string Board::render() const {
    std::string out;
    out.reserve((kBoardWidth + 1) * kBoardHeight);
    for (int y = 0; y < kBoardHeight; ++y) {
        for (int x = 0; x < kBoardWidth; ++x) out.push_back(occupied(x, y) ? '#' : '.');
        if (y + 1 < kBoardHeight) out.push_back('\n');
    }
    return out;
}

} // namespace topbot