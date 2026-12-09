#pragma once

#include "topbot/types.hpp"
#include <cstdint>
#include <optional>
#include <vector>

namespace topbot {

struct Rgb {
    std::uint8_t r{};
    std::uint8_t g{};
    std::uint8_t b{};
};

struct Frame {
    int width{};
    int height{};
    // RGB888 by default. Win32 capture uses BGRA8888 (channels=4, bgra32=true)
    // so the capture lane can bulk-copy DIB memory without per-pixel conversion.
    std::vector<std::uint8_t> pixels;
    std::uint8_t channels{3};
    bool bgra32{false};
    std::uint64_t sequence{};
    std::uint64_t captured_at_ms{};

    bool valid() const noexcept;
    std::optional<Rgb> pixel(int x, int y) const noexcept;
};

struct VisionConfig {
    int reference_width{800};
    int reference_height{600};
    double board_x0{120.0};
    double board_y0{101.0};
    double cell_width{18.1};
    double cell_height{18.05};
    double sample_half_ratio{0.30};
    double board_brightness_threshold{80.0};
    double queue_brightness_threshold{110.0};
    int queue_x0{345};
    int queue_x1{373};
    int queue_y0{125};
    int queue_y1{462};
    int queue_min_bright_pixels_per_row{4};
    int queue_min_chroma{40};
    int queue_min_pixels{8};
    int queue_merge_gap_rows{6};
    int max_queue_items{6};
    int spawn_max_offset{5};
    int spawn_max_row{9};
};

struct SpawnDetection {
    PieceState state{};
    std::vector<Point> observed_piece_cells;
    // Model-derived landing shadow for trusted Next[0]; used only in visual comparison.
    std::vector<Point> projected_ghost_cells;
    int matched_cells{};
};

class BoardRecognizer {
public:
    explicit BoardRecognizer(VisionConfig config = {});

    Board read_board(const Frame& frame) const;
    std::vector<Piece> read_queue(const Frame& frame) const;

    // Used only to bootstrap a fresh game when there is no trusted Next[0].
    // All visible colored cells in the spawn region must agree on one type.
    std::optional<Piece> identify_initial_piece_by_color(const Frame& frame,
                                                         const Board& observed) const;

    // Next[0] is authoritative for piece type. A single newly visible cell
    // matching that piece's spawn template is enough to trigger the handoff.
    std::optional<SpawnDetection> detect_trusted_spawn(const Frame& frame,
                                                       const Board& observed,
                                                       const Board& expected_settled,
                                                       Piece expected_piece) const;
    // Detect a live active piece by matching its color against the known settled board.
    std::optional<PieceState> detect_active_piece(const Frame& frame,
                                                   const Board& observed_board,
                                                   const Board& settled_board,
                                                   Piece expected_piece,
                                                   std::optional<PieceState> hint = std::nullopt) const;

    const VisionConfig& config() const noexcept { return config_; }

private:
    VisionConfig config_;
    std::optional<Rgb> sample_board_cell(const Frame& frame, Point cell) const;
    static std::optional<Piece> classify_color(Rgb rgb) noexcept;
};

} // namespace topbot
