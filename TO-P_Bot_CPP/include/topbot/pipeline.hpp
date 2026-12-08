#pragma once
#include "topbot/types.hpp"
#include <optional>
#include <string>

namespace topbot {

struct PipelineTicket {
    std::uint64_t board_version{0};
    Piece spawn_piece{Piece::I};
    Plan plan{};
};

// Small guarded state machine. It rejects stale plans and illegal handoffs
// rather than spinning indefinitely or silently advancing the queue.
class PipelineController {
public:
    RuntimeState state() const noexcept { return state_; }
    bool publish_preplan(PipelineTicket ticket, std::uint64_t current_version,
                         std::string* error = nullptr);
    std::optional<PipelineTicket> begin_spawn(Piece observed_piece,
                                               std::uint64_t current_version,
                                               std::string* error = nullptr);
    bool mark_executing(std::string* error = nullptr);
    bool mark_lock_sent(std::string* error = nullptr);
    bool mark_lock_committed(std::string* error = nullptr);
    void require_recovery(std::string reason);
    void pause();
    void stop();
    const std::string& last_error() const noexcept { return last_error_; }
private:
    RuntimeState state_{RuntimeState::Idle};
    std::optional<PipelineTicket> ticket_;
    std::string last_error_;
};

} // namespace topbot
