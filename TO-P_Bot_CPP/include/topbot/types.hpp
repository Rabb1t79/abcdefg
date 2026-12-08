#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace topbot {

inline constexpr int kBoardWidth = 10;
inline constexpr int kBoardHeight = 22;
inline constexpr int kHiddenRows = 2;
inline constexpr int kSpawnX = 3;
inline constexpr int kSpawnY = 2;
inline constexpr std::uint16_t kFullRowMask = (1u << kBoardWidth) - 1u;

// Keep the piece set closed and type-safe. Invalid/unknown preview data is
// represented by std::nullopt rather than an arbitrary string.
enum class Piece : std::uint8_t { I, J, L, O, S, T, Z };
enum class Action : std::uint8_t { Left, Right, Down, RotateCW, RotateCCW, HardDrop, Hold };
enum class Strategy : std::uint8_t { Tetris, Ren, TSpin, Classic, Beginner, TetrisBeginner };
enum class ThinkState : std::uint8_t { Build, Busy, Fixed };

enum class RuntimeState : std::uint8_t {
    Idle, Planning, PlanReady, Executing, AwaitingLock, AwaitingSpawn,
    RecoveryRequired, Paused, Stopped
};

char to_char(Piece piece) noexcept;
std::optional<Piece> piece_from_char(char value) noexcept;
std::string to_string(Action action);
std::string to_string(Strategy strategy);
std::string to_string(RuntimeState state);

struct Point {
    int x{};
    int y{};
    friend bool operator==(const Point& a, const Point& b) noexcept {
        return a.x == b.x && a.y == b.y;
    }
    friend bool operator!=(const Point& a, const Point& b) noexcept { return !(a == b); }
};

struct Board {
    // Bit x in rows[y] means cell (x,y) is occupied. Row 0 is the ceiling.
    std::array<std::uint16_t, kBoardHeight> rows{};

    bool occupied(int x, int y) const noexcept {
        if (x < 0 || x >= kBoardWidth || y < 0 || y >= kBoardHeight) return true;
        return (rows[static_cast<std::size_t>(y)] & (1u << x)) != 0;
    }
    bool row_full(int y) const noexcept {
        return rows[static_cast<std::size_t>(y)] == kFullRowMask;
    }
    int occupied_count() const noexcept;
    std::uint64_t hash() const noexcept;
    std::string render() const;

    friend bool operator==(const Board& a, const Board& b) noexcept { return a.rows == b.rows; }
    friend bool operator!=(const Board& a, const Board& b) noexcept { return !(a == b); }
};

struct PieceState {
    Piece piece{Piece::I};
    int rotation{0};
    int x{kSpawnX};
    int y{kSpawnY};
    bool last_action_rotation{false};
};

struct Placement {
    PieceState state{};
    std::vector<Action> route;
    std::uint32_t order{0};
};

struct Transition {
    Board board_after_clear{};
    int lines_cleared{0};
    int points{0};
    bool back_to_back{false};
    int combo{-1};
    double legacy_reward{0.0};
    int tspin_kind{0}; // 0 none, 1 mini, 2 full (current bot's corner heuristic)
};

struct GameState {
    Board board{};
    bool back_to_back{false};
    int combo{-1};
    std::optional<Piece> current_piece{};
    std::optional<Piece> hold{};
    std::vector<Piece> next_queue{};
    std::uint64_t version{0};
};

struct SearchConfig {
    int depth{2};
    int beam_width{2};
    Strategy strategy{Strategy::Tetris};
    std::optional<int> hold_min_diff{}; // nullopt uses TOP strategy default
    bool hold_enabled{true};
    bool require_direct_harddrop_for_root{true};
    bool use_top_evaluator{true};
};

struct Plan {
    Piece root_spawn_piece{Piece::I};
    Piece action_piece{Piece::I};
    Placement placement{};
    bool use_hold{false};
    std::optional<Piece> hold_after{};
    std::vector<Piece> queue_after{};
    std::optional<int> normal_score{};
    std::optional<int> hold_score{};
    int hold_min_diff{0};
    int score{0};
    std::uint64_t based_on_version{0};
    Transition predicted_transition{};
};

struct Observation {
    Board board{};
    std::optional<Piece> first_next{};
    std::uint64_t sequence{0};
    std::uint64_t captured_at_ms{0};
};

struct BoardDifference {
    int missing_cells{0};
    int added_cells{0};
    std::vector<Point> missing;
    std::vector<Point> added;
    bool equal() const noexcept { return missing_cells == 0 && added_cells == 0; }
};

} // namespace topbot
