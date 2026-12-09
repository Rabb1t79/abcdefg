#include "topbot/module_api.h"

#include "topbot/board.hpp"
#include "topbot/rules.hpp"
#include "topbot/vision.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <new>

namespace {
using namespace topbot;

Board read_rows(const std::uint16_t rows[kBoardHeight]) {
    Board board;
    std::copy(rows, rows + kBoardHeight, board.rows.begin());
    return board;
}

void write_rows(const Board& board, std::uint16_t rows[kBoardHeight]) {
    std::copy(board.rows.begin(), board.rows.end(), rows);
}

Board without_active_piece(const Board& observed, const PieceState& active) {
    Board settled = observed;
    for (const auto local : shape(active.piece, active.rotation)) {
        const int x = active.x + local.x;
        const int y = active.y + local.y;
        if (x < 0 || x >= kBoardWidth || y < kHiddenRows || y >= kBoardHeight)
            continue;
        settled.rows[static_cast<std::size_t>(y)] &=
            static_cast<std::uint16_t>(~(1u << x));
    }
    return settled;
}

bool expected_position_matches(const TopbotCalibrationRequest& request,
                               const PieceState& actual) {
    if (!request.expected_state_valid) return true;
    const int expected_rotation = ((request.expected_rotation % 4) + 4) % 4;
    const int actual_rotation = ((actual.rotation % 4) + 4) % 4;
    if (actual.x != request.expected_x || actual_rotation != expected_rotation)
        return false;
    // Gravity continues between the key press and the following captured frame.
    return actual.y >= request.expected_y && actual.y <= request.expected_y + 2;
}

void fill_active(TopbotCalibrationResult& out, const PieceState& active) {
    out.active_valid = 1u;
    out.active_piece = static_cast<uint32_t>(active.piece);
    out.active_last_action_rotation = active.last_action_rotation ? 1u : 0u;
    out.active_x = active.x;
    out.active_y = active.y;
    out.active_rotation = active.rotation;
}

void fill_diff(TopbotCalibrationResult& out, const Board& expected,
               const Board& observed_settled) {
    const auto diff = compare_boards(expected, observed_settled);
    out.missing_cells = diff.missing_cells;
    out.added_cells = diff.added_cells;
    out.board_match = diff.equal() ? 1u : 0u;
    write_rows(observed_settled, out.actual_settled_rows);
}
} // namespace

struct TopbotCalibration {
    TopbotCalibration() : recognizer(topbot::VisionConfig{}) {}
    topbot::BoardRecognizer recognizer;
};

extern "C" {

TOPBOT_MODULE_API uint32_t topbot_calibration_abi_version(void) {
    return TOPBOT_MODULE_ABI_VERSION;
}

TOPBOT_MODULE_API TopbotCalibration* topbot_calibration_create(void) {
    try { return new TopbotCalibration(); }
    catch (...) { return nullptr; }
}

TOPBOT_MODULE_API void topbot_calibration_destroy(TopbotCalibration* calibration) {
    delete calibration;
}

TOPBOT_MODULE_API int32_t topbot_calibration_check(
    TopbotCalibration* calibration,
    const TopbotCalibrationFrame* input,
    const TopbotCalibrationRequest* request,
    TopbotCalibrationResult* output) {
    using namespace topbot;
    if (!calibration || !input || !request || !output ||
        input->struct_size < sizeof(TopbotCalibrationFrame) ||
        request->struct_size < sizeof(TopbotCalibrationRequest) ||
        output->struct_size < sizeof(TopbotCalibrationResult) ||
        !input->pixels || input->width == 0 || input->height == 0 ||
        (input->channels != 3u && input->channels != 4u) ||
        request->expected_piece > 6u ||
        (request->fallback_valid && request->fallback_piece > 6u))
        return -1;

    const std::uint64_t expected_bytes =
        static_cast<std::uint64_t>(input->width) * input->height * input->channels;
    if (input->pixel_bytes != expected_bytes ||
        expected_bytes > static_cast<std::uint64_t>(SIZE_MAX))
        return -1;

    std::memset(output, 0, sizeof(*output));
    output->struct_size = sizeof(*output);
    output->frame_sequence = input->sequence;

    Frame frame;
    frame.width = static_cast<int>(input->width);
    frame.height = static_cast<int>(input->height);
    frame.channels = static_cast<std::uint8_t>(input->channels);
    frame.bgra32 = input->bgra32 != 0u;
    frame.sequence = input->sequence;
    frame.pixels.assign(input->pixels, input->pixels + static_cast<std::size_t>(expected_bytes));
    if (!frame.valid()) return -1;

    const Board observed = calibration->recognizer.read_board(frame);
    write_rows(observed, output->observed_rows);
    const Board settled = read_rows(request->settled_rows);
    const Piece expected_piece = static_cast<Piece>(request->expected_piece);
    const std::optional<PieceState> hint = request->expected_state_valid
        ? std::optional<PieceState>(PieceState{
            expected_piece, request->expected_rotation, request->expected_x,
            request->expected_y, request->expected_last_action_rotation != 0u})
        : std::nullopt;

    if (request->resolve_lock) {
        // The next piece plus the expected settled field proves that the old
        // piece has locked. Never resend hard-drop after this point.
        const auto next_active = calibration->recognizer.detect_active_piece(
            frame, observed, settled, expected_piece, hint);
        if (next_active) {
            Board actual_settled = without_active_piece(observed, *next_active);
            // During a line-clear animation the cleared rows can remain visible
            // as complete rows for a few captured frames. Normalize the observed
            // lock field with the same full-row rule as the game before comparing
            // it with the planner's post-clear board. This is especially important
            // for a four-line clear, where otherwise the transient full rows look
            // like a large, permanent board mismatch.
            const auto normalized = clear_full_lines(actual_settled);
            if (normalized.second > 0)
                actual_settled = normalized.first;
            fill_active(*output, *next_active);
            fill_diff(*output, settled, actual_settled);
            output->lock_found = 1u;
            output->status = output->board_match ? 1u : 0u;
            return static_cast<int32_t>(output->status);
        }

        // If the active field already equals the predicted post-lock board,
        // the piece is settled even if the next active piece has not spawned
        // visibly yet. Mark the lock boundary and wait for the spawn; never
        // repeat hard-drop in this state.
        if (observed == settled) {
            output->lock_found = 1u;
            output->board_match = 1u;
            output->status = 2u;
            write_rows(observed, output->actual_settled_rows);
            return 2;
        }

        // A retry is safe only while the original piece is still clearly
        // above its planned landing row. Once it reaches the landing row the
        // image alone cannot distinguish a locked piece from an active piece
        // resting on the floor, so return "pending" and let the ten-frame
        // deadline protect the next piece from a duplicate hard-drop.
        if (request->fallback_valid) {
            const Board previous_settled = read_rows(request->fallback_settled_rows);
            const Piece previous_piece = static_cast<Piece>(request->fallback_piece);
            const PieceState previous_hint{
                previous_piece, request->fallback_rotation,
                request->fallback_x, request->fallback_y,
                request->fallback_last_action_rotation != 0u};
            const auto previous_active = calibration->recognizer.detect_active_piece(
                frame, observed, previous_settled, previous_piece, previous_hint);
            if (previous_active &&
                previous_active->y + 1 < request->fallback_target_y) {
                fill_active(*output, *previous_active);
                fill_diff(*output, previous_settled,
                          without_active_piece(observed, *previous_active));
                output->fallback_match = 1u;
                output->lock_found = 0u;
                output->status = 0u;
                return 0;
            }
        }
        output->status = 2u;
        return 2;
    }

    const auto active = calibration->recognizer.detect_active_piece(
        frame, observed, settled, expected_piece, hint);
    if (active) {
        fill_active(*output, *active);
        const Board actual_settled = without_active_piece(observed, *active);
        fill_diff(*output, settled, actual_settled);
        const bool position_match = expected_position_matches(*request, *active);
        output->status = (output->board_match && position_match) ? 1u : 0u;
        return static_cast<int32_t>(output->status);
    }

    // HOLD is a piece transition. If the original piece remains visible,
    // report a mismatch so the controller does not assume HOLD succeeded.
    if (request->fallback_valid) {
        const Board fallback_settled = read_rows(request->fallback_settled_rows);
        const Piece fallback_piece = static_cast<Piece>(request->fallback_piece);
        const PieceState fallback_hint{
            fallback_piece, request->fallback_rotation,
            request->fallback_x, request->fallback_y,
            request->fallback_last_action_rotation != 0u};
        const auto fallback_active = calibration->recognizer.detect_active_piece(
            frame, observed, fallback_settled, fallback_piece, fallback_hint);
        if (fallback_active) {
            fill_active(*output, *fallback_active);
            fill_diff(*output, fallback_settled,
                      without_active_piece(observed, *fallback_active));
            output->fallback_match = 1u;
            output->status = 0u;
            return 0;
        }
    }

    output->status = 2u;
    return 2;
}

} // extern "C"
