#include "topbot/planner.hpp"
#include "topbot/board.hpp"
#include <algorithm>
#include <limits>
#include <unordered_map>

namespace topbot {
namespace {

bool same_target(const Placement& a, const Placement& b, Piece piece) {
    std::array<Point,4> ca{},cb{};
    const auto& sa=shape(piece,a.state.rotation);
    const auto& sb=shape(piece,b.state.rotation);
    for(int i=0;i<4;++i) {
        ca[static_cast<std::size_t>(i)]={a.state.x+sa[static_cast<std::size_t>(i)].x,a.state.y+sa[static_cast<std::size_t>(i)].y};
        cb[static_cast<std::size_t>(i)]={b.state.x+sb[static_cast<std::size_t>(i)].x,b.state.y+sb[static_cast<std::size_t>(i)].y};
    }
    auto cmp=[](Point p,Point q){return p.x==q.x?p.y<q.y:p.x<q.x;};
    std::sort(ca.begin(),ca.end(),cmp); std::sort(cb.begin(),cb.end(),cmp);
    if(ca!=cb) return false;
    if(piece==Piece::T)
        return a.state.rotation==b.state.rotation && a.state.last_action_rotation==b.state.last_action_rotation;
    return true;
}

struct FirstAction {
    bool use_hold{false};
    Piece piece{Piece::I};
    Placement placement{};
    std::optional<Piece> hold_after{};
    std::size_t next_index{0};
    Transition transition{};
};

struct Node {
    Board board{};
    bool back_to_back{false};
    int combo{-1};
    double accumulated{0.0};
    double rank{0.0};
    std::optional<FirstAction> first{};
    std::size_t index{0};
    std::optional<Piece> hold{};
};

struct NodeKey {
    Board board{};
    bool back_to_back{false};
    int combo{-1};
    std::size_t index{0};
    int hold{-1};
    bool operator==(const NodeKey& other) const noexcept {
        return board==other.board && back_to_back==other.back_to_back && combo==other.combo
            && index==other.index && hold==other.hold;
    }
};
struct NodeKeyHash {
    std::size_t operator()(const NodeKey& key) const noexcept {
        std::uint64_t h=key.board.hash();
        h^=(static_cast<std::uint64_t>(key.index)+0x9e3779b97f4a7c15ull+(h<<6)+(h>>2));
        h^=(static_cast<std::uint64_t>(static_cast<std::uint32_t>(key.combo))+0x9e3779b97f4a7c15ull+(h<<6)+(h>>2));
        h^=(static_cast<std::uint64_t>(key.hold+1)+0x9e3779b97f4a7c15ull+(h<<6)+(h>>2));
        h^=(static_cast<std::uint64_t>(key.back_to_back)+0x9e3779b97f4a7c15ull+(h<<6)+(h>>2));
        return static_cast<std::size_t>(h);
    }
};

struct BranchResult {
    double score{0.0};
    FirstAction first{};
};

std::optional<BranchResult> search_branch(const std::vector<Piece>& sequence,
                                          const Board& initial_board,
                                          bool initial_b2b, int initial_combo,
                                          std::optional<Piece> initial_hold,
                                          bool force_root_hold, int depth, int beam,
                                          std::optional<PieceState> root_state,
                                          const SearchConfig& config,
                                          bool pipeline_first) {
    if(sequence.empty()) return std::nullopt;
    std::vector<Node> states{{initial_board,initial_b2b,initial_combo,0.0,0.0,std::nullopt,0,initial_hold}};

    for(int ply=0;ply<depth;++ply) {
        std::vector<Node> next;
        std::unordered_map<NodeKey,std::size_t,NodeKeyHash> index_by_key;
        for(const auto& node:states) {
            if(node.index>=sequence.size()) continue;
            const std::vector<bool> hold_choices = ply==0
                ? std::vector<bool>{force_root_hold}
                : std::vector<bool>{false,true};
            const ThinkState top_state=determine_state(node.board,config.strategy,std::max(node.combo,0));

            for(const bool use_hold:hold_choices) {
                Piece active{};
                std::size_t next_index=node.index+1;
                std::optional<Piece> hold_after=node.hold;
                if(use_hold) {
                    if(!config.hold_enabled) continue;
                    if(!node.hold) {
                        if(node.index+1>=sequence.size()) continue;
                        active=sequence[node.index+1];
                        next_index=node.index+2;
                        hold_after=sequence[node.index];
                    } else {
                        active=*node.hold;
                        next_index=node.index+1;
                        hold_after=sequence[node.index];
                    }
                } else {
                    active=sequence[node.index];
                }
                std::optional<PieceState> start;
                if(ply==0 && !use_hold && root_state) start=root_state;
                else start=PieceState{active,0,kSpawnX,kSpawnY,false};

                auto placements=enumerate_placements(node.board,active,start);
                std::vector<Placement> direct;
                if(ply==0 && pipeline_first && config.require_direct_harddrop_for_root)
                    direct=harddrop_reachable_placements(node.board,active,*start);

                for(auto placement:placements) {
                    if(ply==0 && pipeline_first && config.require_direct_harddrop_for_root) {
                        const auto hit=std::find_if(direct.begin(),direct.end(),[&](const Placement& d){return same_target(placement,d,active);});
                        if(hit==direct.end()) continue;
                        placement.route=hit->route;
                    }
                    const auto transition=apply_transition(node.board,active,placement,node.back_to_back,node.combo);
                    double step_score=0.0;
                    if(config.use_top_evaluator) {
                        Board preclear;
                        try { preclear=lock_piece_no_clear(node.board,active,placement.state.rotation,
                                                            placement.state.x,placement.state.y); }
                        catch(...) { continue; }
                        step_score=static_cast<double>(evaluate_board(preclear,config.strategy,top_state,
                                                                       std::max(node.combo,0)).score);
                    } else {
                        step_score=transition.legacy_reward;
                    }
                    Node next_node;
                    next_node.board=transition.board_after_clear;
                    next_node.back_to_back=transition.back_to_back;
                    next_node.combo=transition.combo;
                    next_node.accumulated=node.accumulated+step_score;
                    next_node.rank=config.use_top_evaluator
                        ? next_node.accumulated
                        : next_node.accumulated+legacy_heuristic(next_node.board);
                    next_node.index=next_index;
                    next_node.hold=hold_after;
                    if(ply==0) {
                        next_node.first=FirstAction{use_hold,active,placement,hold_after,next_index,transition};
                    } else next_node.first=node.first;

                    const NodeKey key{next_node.board,next_node.back_to_back,next_node.combo,
                                      next_node.index,next_node.hold?static_cast<int>(*next_node.hold):-1};
                    const auto found=index_by_key.find(key);
                    if(found==index_by_key.end()) {
                        index_by_key.emplace(key,next.size());
                        next.push_back(std::move(next_node));
                    } else if(next_node.rank>next[found->second].rank) {
                        next[found->second]=std::move(next_node);
                    }
                }
            }
        }
        if(next.empty()) {
            if(ply==0 && pipeline_first && config.require_direct_harddrop_for_root) {
                auto relaxed=config;
                relaxed.require_direct_harddrop_for_root=false;
                return search_branch(sequence,initial_board,initial_b2b,initial_combo,initial_hold,
                                     force_root_hold,depth,beam,root_state,relaxed,false);
            }
            break;
        }
        std::stable_sort(next.begin(),next.end(),[](const Node& a,const Node& b){return a.rank>b.rank;});
        if(static_cast<int>(next.size())>std::max(1,beam)) next.resize(static_cast<std::size_t>(std::max(1,beam)));
        states=std::move(next);
    }
    if(states.empty()) return std::nullopt;
    const auto best=std::max_element(states.begin(),states.end(),[&](const Node& a,const Node& b){
        const double sa=config.use_top_evaluator?a.accumulated:a.accumulated+legacy_heuristic(a.board);
        const double sb=config.use_top_evaluator?b.accumulated:b.accumulated+legacy_heuristic(b.board);
        return sa<sb;
    });
    if(!best->first) return std::nullopt;
    const double score=config.use_top_evaluator?best->accumulated:best->accumulated+legacy_heuristic(best->board);
    return BranchResult{score,*best->first};
}

} // namespace

Planner::Planner(SearchConfig config):config_(config) {
    if(config_.depth<1) config_.depth=1;
    if(config_.beam_width<1) config_.beam_width=1;
}

std::optional<Plan> Planner::plan(const GameState& game,std::optional<PieceState> current_state) const {
    if(!game.current_piece) return std::nullopt;
    std::vector<Piece> sequence;
    sequence.reserve(game.next_queue.size()+1);
    sequence.push_back(*game.current_piece);
    sequence.insert(sequence.end(),game.next_queue.begin(),game.next_queue.end());
    int comparable_depth=std::min(config_.depth,static_cast<int>(sequence.size()));
    if(config_.hold_enabled && !game.hold)
        comparable_depth=std::min(comparable_depth,std::max(1,static_cast<int>(sequence.size())-1));

    const auto normal=search_branch(sequence,game.board,game.back_to_back,game.combo,game.hold,
                                    false,comparable_depth,config_.beam_width,current_state,
                                    config_,true);
    std::optional<BranchResult> held;
    if(config_.hold_enabled)
        held=search_branch(sequence,game.board,game.back_to_back,game.combo,game.hold,
                           true,comparable_depth,config_.beam_width,std::nullopt,config_,true);

    if(!normal && !held) return std::nullopt;
    int threshold=config_.hold_min_diff.value_or(strategy_settings(config_.strategy).hold_min_diff);
    if (normal && held) {
        // Prefer the current piece when it already clears lines. HOLD must
        // recover that immediate scoring opportunity before its look-ahead
        // score is allowed to replace the direct placement.
        const int lost_lines = std::max(
            0, normal->first.transition.lines_cleared -
               held->first.transition.lines_cleared);
        threshold += lost_lines * 750;
    }
    bool choose_hold=false;
    const BranchResult* chosen=nullptr;
    if(!normal) { choose_hold=true; chosen=&*held; }
    else if(!held) { chosen=&*normal; }
    else if(held->score>normal->score+threshold) { choose_hold=true; chosen=&*held; }
    else chosen=&*normal;

    Plan plan;
    plan.root_spawn_piece=*game.current_piece;
    plan.action_piece=chosen->first.piece;
    plan.placement=chosen->first.placement;
    plan.use_hold=choose_hold;
    plan.hold_after=chosen->first.hold_after;
    plan.normal_score=normal?std::optional<int>(static_cast<int>(normal->score)):std::nullopt;
    plan.hold_score=held?std::optional<int>(static_cast<int>(held->score)):std::nullopt;
    plan.hold_min_diff=threshold;
    plan.score=static_cast<int>(chosen->score);
    plan.based_on_version=game.version;
    plan.predicted_transition=chosen->first.transition;
    const auto next_index=chosen->first.next_index;
    if(next_index<sequence.size())
        plan.queue_after.assign(sequence.begin()+static_cast<std::ptrdiff_t>(next_index),sequence.end());
    return plan;
}

} // namespace topbot