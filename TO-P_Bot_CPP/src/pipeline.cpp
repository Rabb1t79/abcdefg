#include "topbot/pipeline.hpp"

namespace topbot {

bool PipelineController::publish_preplan(PipelineTicket ticket,std::uint64_t current_version,
                                         std::string* error) {
    if(state_!=RuntimeState::Idle && state_!=RuntimeState::AwaitingSpawn && state_!=RuntimeState::PlanReady) {
        if(error) *error="cannot publish a preplan from runtime state "+to_string(state_);
        return false;
    }
    if(ticket.board_version!=current_version || ticket.plan.based_on_version!=current_version) {
        require_recovery("preplan version mismatch");
        if(error) *error=last_error_;
        return false;
    }
    ticket_=std::move(ticket);
    state_=RuntimeState::PlanReady;
    last_error_.clear();
    return true;
}

std::optional<PipelineTicket> PipelineController::begin_spawn(Piece observed_piece,
                                                               std::uint64_t current_version,
                                                               std::string* error) {
    if(state_!=RuntimeState::PlanReady || !ticket_) {
        if(error) *error="no ready preplan for spawn handoff";
        return std::nullopt;
    }
    if(ticket_->board_version!=current_version) {
        require_recovery("stale preplan rejected at spawn handoff");
        if(error) *error=last_error_;
        return std::nullopt;
    }
    if(ticket_->spawn_piece!=observed_piece) {
        require_recovery("observed spawn piece does not match trusted Next[0]");
        if(error) *error=last_error_;
        return std::nullopt;
    }
    auto result=ticket_;
    ticket_.reset();
    state_=RuntimeState::Executing;
    return result;
}

bool PipelineController::mark_executing(std::string* error) {
    if(state_!=RuntimeState::PlanReady) {
        if(error) *error="execution can only start from PlanReady";
        return false;
    }
    state_=RuntimeState::Executing;
    return true;
}

bool PipelineController::mark_lock_sent(std::string* error) {
    if(state_!=RuntimeState::Executing) {
        if(error) *error="lock can only be sent while Executing";
        return false;
    }
    state_=RuntimeState::AwaitingLock;
    return true;
}

bool PipelineController::mark_lock_committed(std::string* error) {
    if(state_!=RuntimeState::AwaitingLock) {
        if(error) *error="lock commit acknowledgement received in invalid state";
        return false;
    }
    state_=RuntimeState::AwaitingSpawn;
    return true;
}

void PipelineController::require_recovery(std::string reason) {
    last_error_=std::move(reason);
    ticket_.reset();
    state_=RuntimeState::RecoveryRequired;
}
void PipelineController::pause() { ticket_.reset(); state_=RuntimeState::Paused; }
void PipelineController::stop() { ticket_.reset(); state_=RuntimeState::Stopped; }

} // namespace topbot