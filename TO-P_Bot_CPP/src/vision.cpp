#include "topbot/vision.hpp"
#include "topbot/rules.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>

namespace topbot {
namespace {

struct Rect { int x0{}, y0{}, x1{}, y1{}; };

Rect sample_rect(double cx, double cy, double hx, double hy, int width, int height) {
    Rect r;
    r.x0 = std::clamp(static_cast<int>(std::floor(cx - hx)), 0, width);
    r.x1 = std::clamp(static_cast<int>(std::ceil(cx + hx)), 0, width);
    r.y0 = std::clamp(static_cast<int>(std::floor(cy - hy)), 0, height);
    r.y1 = std::clamp(static_cast<int>(std::ceil(cy + hy)), 0, height);
    return r;
}

std::optional<Rgb> mean_rgb(const Frame& frame, Rect rect) {
    if (rect.x1 <= rect.x0 || rect.y1 <= rect.y0) return std::nullopt;
    std::uint64_t r = 0, g = 0, b = 0, n = 0;
    for (int y = rect.y0; y < rect.y1; ++y) {
        for (int x = rect.x0; x < rect.x1; ++x) {
            const auto p = frame.pixel(x, y);
            if (!p) continue;
            r += p->r; g += p->g; b += p->b; ++n;
        }
    }
    if (n == 0) return std::nullopt;
    return Rgb{static_cast<std::uint8_t>(r / n),
               static_cast<std::uint8_t>(g / n),
               static_cast<std::uint8_t>(b / n)};
}

double hue_degrees(Rgb rgb) noexcept {
    const double r = static_cast<double>(rgb.r) / 255.0;
    const double g = static_cast<double>(rgb.g) / 255.0;
    const double b = static_cast<double>(rgb.b) / 255.0;
    const double mx = std::max({r, g, b});
    const double mn = std::min({r, g, b});
    const double d = mx - mn;
    if (d < 1.0e-6) return -999.0;
    double h = 0.0;
    if (mx == r) h = std::fmod(60.0 * ((g - b) / d), 360.0);
    else if (mx == g) h = 60.0 * ((b - r) / d) + 120.0;
    else h = 60.0 * ((r - g) / d) + 240.0;
    if (h < 0.0) h += 360.0;
    return h;
}

int hue_distance(double a, double b) noexcept {
    const int d = static_cast<int>(std::round(std::abs(a - b)));
    return std::min(d, 360 - d);
}

bool is_piece_cell(const Board& observed, const Board& expected, Point p) {
    return !expected.occupied(p.x, p.y) && observed.occupied(p.x, p.y);
}

} // namespace

bool Frame::valid() const noexcept {
    if (width <= 0 || height <= 0 || (channels != 3 && channels != 4)) return false;
    const auto expected = static_cast<std::size_t>(width) *
                          static_cast<std::size_t>(height) * channels;
    return pixels.size() == expected;
}

std::optional<Rgb> Frame::pixel(int x, int y) const noexcept {
    if (!valid() || x < 0 || y < 0 || x >= width || y >= height) return std::nullopt;
    const auto index = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width)
                       + static_cast<std::size_t>(x)) * channels;
    if (bgra32 && channels == 4)
        return Rgb{pixels[index + 2u], pixels[index + 1u], pixels[index]};
    return Rgb{pixels[index], pixels[index + 1u], pixels[index + 2u]};
}

BoardRecognizer::BoardRecognizer(VisionConfig config) : config_(config) {}

Board BoardRecognizer::read_board(const Frame& frame) const {
    Board board{};
    if (!frame.valid()) return board;
    const double sx = static_cast<double>(frame.width) / config_.reference_width;
    const double sy = static_cast<double>(frame.height) / config_.reference_height;
    for (int visible_row = 0; visible_row < kBoardHeight - kHiddenRows; ++visible_row) {
        for (int col = 0; col < kBoardWidth; ++col) {
            const double cx = (config_.board_x0 + config_.cell_width * (col + 0.5)) * sx;
            const double cy = (config_.board_y0 + config_.cell_height * (visible_row + 0.5)) * sy;
            const auto rect = sample_rect(cx, cy,
                config_.cell_width * sx * config_.sample_half_ratio,
                config_.cell_height * sy * config_.sample_half_ratio,
                frame.width, frame.height);
            const auto rgb = mean_rgb(frame, rect);
            if (!rgb) continue;
            const double maximum = static_cast<double>(std::max({rgb->r, rgb->g, rgb->b}));
            if (maximum > config_.board_brightness_threshold) {
                const int board_y = visible_row + kHiddenRows;
                board.rows[static_cast<std::size_t>(board_y)] |= static_cast<std::uint16_t>(1u << col);
            }
        }
    }
    return board;
}

std::optional<Piece> BoardRecognizer::classify_color(Rgb rgb) noexcept {
    const double hue = hue_degrees(rgb);
    if (hue < -100.0) return std::nullopt;
    constexpr std::array<std::pair<Piece, double>, 7> references{{
        {Piece::Z, 347.0}, {Piece::L, 17.0}, {Piece::O, 59.0},
        {Piece::S, 86.0}, {Piece::I, 189.0}, {Piece::J, 226.0}, {Piece::T, 285.0}
    }};
    const auto best = std::min_element(references.begin(), references.end(),
        [hue](const auto& a, const auto& b) {
            return hue_distance(hue, a.second) < hue_distance(hue, b.second);
        });
    return best == references.end() ? std::nullopt : std::optional<Piece>(best->first);
}

std::vector<Piece> BoardRecognizer::read_queue(const Frame& frame) const {
    std::vector<Piece> result;
    if (!frame.valid()) return result;
    const double sx = static_cast<double>(frame.width) / config_.reference_width;
    const double sy = static_cast<double>(frame.height) / config_.reference_height;
    const int x0 = std::clamp(static_cast<int>(config_.queue_x0 * sx), 0, frame.width);
    const int x1 = std::clamp(static_cast<int>(config_.queue_x1 * sx), 0, frame.width);
    const int y0 = std::clamp(static_cast<int>(config_.queue_y0 * sy), 0, frame.height);
    const int y1 = std::clamp(static_cast<int>(config_.queue_y1 * sy), 0, frame.height);
    if (x1 <= x0 || y1 <= y0) return result;

    std::vector<bool> bright_rows(static_cast<std::size_t>(y1 - y0), false);
    for (int y = y0; y < y1; ++y) {
        int count = 0;
        for (int x = x0; x < x1; ++x) {
            const auto p = frame.pixel(x, y);
            if (!p) continue;
            const double lum = (static_cast<double>(p->r) + p->g + p->b) / 3.0;
            if (lum > config_.queue_brightness_threshold) ++count;
        }
        bright_rows[static_cast<std::size_t>(y - y0)] = count >= config_.queue_min_bright_pixels_per_row;
    }

    struct Run { int begin{}, end{}; };
    std::vector<Run> runs;
    int start = -1;
    for (int i = 0; i <= static_cast<int>(bright_rows.size()); ++i) {
        const bool on = i < static_cast<int>(bright_rows.size()) && bright_rows[static_cast<std::size_t>(i)];
        if (on && start < 0) start = i;
        else if (!on && start >= 0) {
            int selected = 0;
            for (int yy = start; yy < i; ++yy) {
                for (int x = x0; x < x1; ++x) {
                    const auto p = frame.pixel(x, y0 + yy);
                    if (!p) continue;
                    const double lum = (static_cast<double>(p->r) + p->g + p->b) / 3.0;
                    const int high = std::max({p->r, p->g, p->b});
                    const int low = std::min({p->r, p->g, p->b});
                    if (lum > config_.queue_brightness_threshold && high - low > config_.queue_min_chroma) {
                        ++selected;
                    }
                }
            }
            if (selected >= config_.queue_min_pixels) runs.push_back({start, i});
            start = -1;
        }
    }
    if (runs.empty()) return result;

    std::vector<Run> merged;
    for (const auto run : runs) {
        if (!merged.empty() && run.begin - merged.back().end <= config_.queue_merge_gap_rows)
            merged.back().end = run.end;
        else merged.push_back(run);
    }

    for (const auto run : merged) {
        std::uint64_t sr = 0, sg = 0, sb = 0;
        int selected = 0;
        for (int yy = run.begin; yy < run.end; ++yy) {
            for (int x = x0; x < x1; ++x) {
                const auto p = frame.pixel(x, y0 + yy);
                if (!p) continue;
                const double lum = (static_cast<double>(p->r) + p->g + p->b) / 3.0;
                const int high = std::max({p->r, p->g, p->b});
                const int low = std::min({p->r, p->g, p->b});
                if (lum > config_.queue_brightness_threshold && high - low > config_.queue_min_chroma) {
                    sr += p->r; sg += p->g; sb += p->b; ++selected;
                }
            }
        }
        if (selected < config_.queue_min_pixels) continue;
        const Rgb average{static_cast<std::uint8_t>(sr / static_cast<unsigned>(selected)),
                          static_cast<std::uint8_t>(sg / static_cast<unsigned>(selected)),
                          static_cast<std::uint8_t>(sb / static_cast<unsigned>(selected))};
        if (const auto piece = classify_color(average)) result.push_back(*piece);
        if (static_cast<int>(result.size()) >= config_.max_queue_items) break;
    }
    return result;
}

std::optional<Rgb> BoardRecognizer::sample_board_cell(const Frame& frame, Point cell) const {
    if (cell.x < 0 || cell.x >= kBoardWidth || cell.y < kHiddenRows || cell.y >= kBoardHeight)
        return std::nullopt;
    const double sx = static_cast<double>(frame.width) / config_.reference_width;
    const double sy = static_cast<double>(frame.height) / config_.reference_height;
    const double cx = (config_.board_x0 + config_.cell_width * (cell.x + 0.5)) * sx;
    const double cy = (config_.board_y0 + config_.cell_height * (cell.y - kHiddenRows + 0.5)) * sy;
    return mean_rgb(frame, sample_rect(cx, cy,
        config_.cell_width * sx * config_.sample_half_ratio,
        config_.cell_height * sy * config_.sample_half_ratio, frame.width, frame.height));
}

std::optional<Piece> BoardRecognizer::identify_initial_piece_by_color(const Frame& frame,
                                                                        const Board& observed) const {
    std::vector<Piece> found;
    for (int y = kHiddenRows; y <= config_.spawn_max_row; ++y) {
        for (int x = 2; x <= 7; ++x) {
            const Point cell{x, y};
            if (!observed.occupied(x, y)) continue;
            const auto rgb = sample_board_cell(frame, cell);
            if (!rgb) continue;
            const int high = std::max({rgb->r, rgb->g, rgb->b});
            const int low = std::min({rgb->r, rgb->g, rgb->b});
            if (high <= config_.board_brightness_threshold || high - low < config_.queue_min_chroma)
                continue;
            const auto piece = classify_color(*rgb);
            if (piece) found.push_back(*piece);
        }
    }
    if (found.empty()) return std::nullopt;
    const Piece candidate = found.front();
    if (!std::all_of(found.begin(), found.end(), [candidate](Piece p) { return p == candidate; }))
        return std::nullopt;
    return candidate;
}

std::optional<SpawnDetection> BoardRecognizer::detect_trusted_spawn(
    const Frame& frame, const Board& observed, const Board& expected_settled, Piece expected_piece) const {
    if (!frame.valid()) return std::nullopt;
    std::optional<SpawnDetection> best;
    for (int offset = 0; offset <= config_.spawn_max_offset; ++offset) {
        SpawnDetection candidate;
        candidate.state = PieceState{expected_piece, 0, kSpawnX, kSpawnY + offset, false};
        if (!fits(expected_settled, expected_piece, 0, candidate.state.x, candidate.state.y))
            continue;
        for (const auto local : shape(expected_piece, 0)) {
            const Point absolute{kSpawnX + local.x, candidate.state.y + local.y};
            if (absolute.y > config_.spawn_max_row ||
                !is_piece_cell(observed, expected_settled, absolute)) continue;
            const auto rgb = sample_board_cell(frame, absolute);
            if (!rgb) continue;
            // Next[0] owns the piece type; the first visible mino's color confirms it.
            const auto observed_color = classify_color(*rgb);
            if (!observed_color || *observed_color != expected_piece) continue;
            candidate.observed_piece_cells.push_back(absolute);
        }
        candidate.matched_cells = static_cast<int>(candidate.observed_piece_cells.size());
        if (candidate.matched_cells == 0) continue;
        // Predict this piece's Ghost landing cells from the authoritative board.
        int ghost_y = candidate.state.y;
        while (fits(expected_settled, expected_piece, 0, candidate.state.x, ghost_y + 1))
            ++ghost_y;
        for (const auto local : shape(expected_piece, 0)) {
            const Point ghost{kSpawnX + local.x, ghost_y + local.y};
            if (ghost.y >= kHiddenRows && ghost.y < kBoardHeight &&
                !expected_settled.occupied(ghost.x, ghost.y))
                candidate.projected_ghost_cells.push_back(ghost);
        }
        if (!best || candidate.matched_cells > best->matched_cells ||
            (candidate.matched_cells == best->matched_cells && candidate.state.y < best->state.y))
            best = std::move(candidate);
    }
    return best;
}


std::optional<PieceState> BoardRecognizer::detect_active_piece(
    const Frame& frame, const Board& observed_board, const Board& settled_board,
    Piece expected_piece, std::optional<PieceState> hint) const {
    if (!frame.valid()) return std::nullopt;

    // Only inspect newly occupied cells. This avoids classifying all settled
    // cells and keeps the hot path small enough for the per-action time budget.
    std::vector<Point> colored_cells;
    colored_cells.reserve(8);
    for (int y = kHiddenRows; y < kBoardHeight; ++y) {
        for (int x = 0; x < kBoardWidth; ++x) {
            if (!observed_board.occupied(x, y) || settled_board.occupied(x, y))
                continue;
            const auto rgb = sample_board_cell(frame, Point{x, y});
            if (!rgb) continue;
            const auto color = classify_color(*rgb);
            if (color && *color == expected_piece)
                colored_cells.push_back(Point{x, y});
        }
    }
    // With a known settled board, this is normally only the newly active
    // piece. During pause/resume reconstruction the settled board may be
    // unknown, so same-colour cells from earlier locks can also be present.
    // Candidate scoring below penalizes those extra cells and prefers the
    // current piece nearest its spawn/hint position.
    if (colored_cells.size() < 2)
        return std::nullopt;

    const auto has_cell = [&colored_cells](Point p) {
        return std::find(colored_cells.begin(), colored_cells.end(), p) != colored_cells.end();
    };
    std::optional<PieceState> best;
    int best_score = std::numeric_limits<int>::min();

    // The piece may be partially inside the hidden rows after a rotation kick.
    // All visible minos must match; at least two visible minos are required.
    for (int rotation = 0; rotation < 4; ++rotation) {
        for (int y = 0; y < kBoardHeight; ++y) {
            for (int x = -3; x < kBoardWidth; ++x) {
                if (!fits(settled_board, expected_piece, rotation, x, y))
                    continue;
                int visible = 0;
                int matched = 0;
                for (const auto local : shape(expected_piece, rotation)) {
                    const Point cell{x + local.x, y + local.y};
                    if (cell.y < kHiddenRows) continue;
                    ++visible;
                    if (has_cell(cell)) ++matched;
                }
                if (visible < 2 || matched < 2 || matched + 1 < visible)
                    continue;

                const int missing = visible - matched;
                const int extra = static_cast<int>(colored_cells.size()) - matched;
                int distance = 0;
                if (hint) {
                    distance = std::abs(x - hint->x) + std::abs(y - hint->y) * 2;
                    int rotation_distance = std::abs(rotation - ((hint->rotation % 4 + 4) % 4));
                    rotation_distance = std::min(rotation_distance, 4 - rotation_distance);
                    distance += rotation_distance * 3;
                } else {
                    distance = std::abs(x - kSpawnX) + std::abs(y - kSpawnY);
                }
                const int score = matched * 100 - missing * 70 - extra * 12 - distance;
                if (score > best_score) {
                    best_score = score;
                    const bool last_rotation = hint && hint->last_action_rotation &&
                        rotation == ((hint->rotation % 4 + 4) % 4);
                    best = PieceState{expected_piece, rotation, x, y, last_rotation};
                }
            }
        }
    }
    return best;
}

} // namespace topbot