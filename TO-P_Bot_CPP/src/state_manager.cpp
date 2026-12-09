#include "topbot/state_manager.hpp"
#include "topbot/board.hpp"
#include <utility>

namespace topbot {

StateManager::StateManager(GameState initial):state_(std::move(initial)) {}

bool StateManager::commit_lock(const Plan& plan,std::string* error) {
    if(plan.based_on_version!=state_.version) {
        if(error) *error="stale plan: game-state version changed before lock commit";
        return false;
    }
    if(!state_.current_piece) {
        if(error) *error="cannot commit lock without a current piece";
        return false;
    }
    if(plan.root_spawn_piece!=*state_.current_piece) {
        if(error) *error="stale plan: root spawn piece no longer matches current piece";
        return false;
    }
    if(plan.action_piece!=plan.placement.state.piece) {
        if(error) *error="plan piece and placement piece disagree";
        return false;
    }
    // The commit is atomic at the model level: board, counters, Hold and queue
    // move forward together. Vision cannot partially update any of these.
    state_.board=plan.predicted_transition.board_after_clear;
    state_.back_to_back=plan.predicted_transition.back_to_back;
    state_.combo=plan.predicted_transition.combo;
    state_.hold=plan.hold_after;
    if(plan.queue_after.empty()) {
        state_.current_piece.reset();
        state_.next_queue.clear();
    } else {
        state_.current_piece=plan.queue_after.front();
        state_.next_queue.assign(plan.queue_after.begin()+1,plan.queue_after.end());
    }
    ++state_.version;
    reset_observation_stability();
    return true;
}

bool StateManager::commit_lock_observed(const Plan& plan,
                                           const Board& observed_settled,
                                           std::string* error) {
    if (plan.based_on_version != state_.version || !state_.current_piece ||
        plan.root_spawn_piece != *state_.current_piece ||
        plan.action_piece != plan.placement.state.piece) {
        if (error) *error = "observed lock commit rejected: plan no longer matches the active state";
        return false;
    }

    // The next active piece was recognized against this actual settled field.
    // Scoring metadata remains model-derived and is logged separately as prediction.
    state_.board = observed_settled;
    state_.back_to_back = plan.predicted_transition.back_to_back;
    state_.combo = plan.predicted_transition.combo;
    state_.hold = plan.hold_after;
    if (plan.queue_after.empty()) {
        state_.current_piece.reset();
        state_.next_queue.clear();
    } else {
        state_.current_piece = plan.queue_after.front();
        state_.next_queue.assign(plan.queue_after.begin() + 1, plan.queue_after.end());
    }
    ++state_.version;
    reset_observation_stability();
    return true;
}

bool StateManager::refresh_next_queue(const std::vector<Piece>& observed,std::string* error) {
    if(observed.empty()) {
        if(error) *error="preview observation is empty; existing queue retained";
        return false;
    }
    const auto common=std::min(state_.next_queue.size(),observed.size());
    for(std::size_t i=0;i<common;++i) {
        if(state_.next_queue[i]!=observed[i]) {
            if(error) *error="preview mismatch at index "+std::to_string(i)+
                ": expected "+to_char(state_.next_queue[i])+
                ", observed "+to_char(observed[i])+
                "; queue was not overwritten";
            return false;
        }
    }
    // Only extend knowledge; never replace an already trusted queue prefix.
    if(observed.size()>state_.next_queue.size()) state_.next_queue=observed;
    return true;
}

ReconcileResult StateManager::observe(const Observation& observation,int required_stable_frames) {
    ReconcileResult result;
    result.difference=compare_boards(state_.board,observation.board);
    if(observation.sequence<=last_observation_sequence_) {
        // Duplicate/out-of-order frames never count toward stability.
        result.stable=false;
        result.recovery_required=!result.difference.equal();
        return result;
    }
    last_observation_sequence_=observation.sequence;
    if(previous_observation_ && *previous_observation_==observation.board)
        ++stable_observation_count_;
    else {
        previous_observation_=observation.board;
        stable_observation_count_=1;
    }
    result.stable=stable_observation_count_>=std::max(1,required_stable_frames);
    result.recovery_required=result.stable && !result.difference.equal();
    return result;
}

bool StateManager::accept_recovery(const Observation& observation,std::string* error) {
    if(!previous_observation_ || *previous_observation_!=observation.board ||
       stable_observation_count_<3 || observation.sequence!=last_observation_sequence_) {
        if(error) *error="recovery rejected: observation is not the latest board repeated for at least 3 distinct frames";
        return false;
    }
    state_.board=observation.board;
    ++state_.version;
    reset_observation_stability();
    return true;
}

void StateManager::reset_observation_stability() noexcept {
    previous_observation_.reset();
    stable_observation_count_=0;
    // Observation sequence remains monotonic across game-state commits so an
    // old screenshot cannot be counted again as a new stable frame.
}

} // namespace topbot