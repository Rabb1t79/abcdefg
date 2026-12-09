#include "topbot/rules.hpp"
#include "topbot/board.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>

namespace topbot {
namespace {
using Shape = std::array<Point, 4>;
using StateKey = std::tuple<int, int, int, int>; // rotation, x, y, last-rotation
using PositionKey = std::tuple<int, int, int>;  // rotation, x, y

const std::array<Shape, 4> kI{{
    Shape{{{0,1},{1,1},{2,1},{3,1}}}, Shape{{{2,0},{2,1},{2,2},{2,3}}},
    Shape{{{0,2},{1,2},{2,2},{3,2}}}, Shape{{{1,0},{1,1},{1,2},{1,3}}}
}};
const std::array<Shape, 4> kJ{{
    Shape{{{0,0},{0,1},{1,1},{2,1}}}, Shape{{{1,0},{1,1},{1,2},{2,0}}},
    Shape{{{0,1},{1,1},{2,1},{2,2}}}, Shape{{{0,2},{1,0},{1,1},{1,2}}}
}};
const std::array<Shape, 4> kL{{
    Shape{{{2,0},{0,1},{1,1},{2,1}}}, Shape{{{1,0},{1,1},{1,2},{2,2}}},
    Shape{{{0,1},{0,2},{1,1},{2,1}}}, Shape{{{0,0},{1,0},{1,1},{1,2}}}
}};
const std::array<Shape, 4> kO{{
    Shape{{{1,0},{2,0},{1,1},{2,1}}}, Shape{{{1,0},{2,0},{1,1},{2,1}}},
    Shape{{{1,0},{2,0},{1,1},{2,1}}}, Shape{{{1,0},{2,0},{1,1},{2,1}}}
}};
const std::array<Shape, 4> kS{{
    Shape{{{1,0},{2,0},{0,1},{1,1}}}, Shape{{{1,0},{1,1},{2,1},{2,2}}},
    Shape{{{0,2},{1,1},{1,2},{2,1}}}, Shape{{{0,0},{0,1},{1,1},{1,2}}}
}};
const std::array<Shape, 4> kT{{
    Shape{{{1,0},{0,1},{1,1},{2,1}}}, Shape{{{1,0},{1,1},{1,2},{2,1}}},
    Shape{{{0,1},{1,1},{1,2},{2,1}}}, Shape{{{0,1},{1,0},{1,1},{1,2}}}
}};
const std::array<Shape, 4> kZ{{
    Shape{{{0,0},{1,0},{1,1},{2,1}}}, Shape{{{1,1},{1,2},{2,0},{2,1}}},
    Shape{{{0,1},{1,1},{1,2},{2,2}}}, Shape{{{0,1},{0,2},{1,0},{1,1}}}
}};

const std::array<Point, 5> kZeroKicks{{{0,0},{0,0},{0,0},{0,0},{0,0}}};
const std::array<Point, 5> kNormal01{{{0,0},{-1,0},{-1,-1},{0,2},{-1,2}}};
const std::array<Point, 5> kNormal10{{{0,0},{1,0},{1,1},{0,-2},{1,-2}}};
const std::array<Point, 5> kNormal12{{{0,0},{1,0},{1,1},{0,-2},{1,-2}}};
const std::array<Point, 5> kNormal21{{{0,0},{-1,0},{-1,-1},{0,2},{-1,2}}};
const std::array<Point, 5> kNormal23{{{0,0},{1,0},{1,-1},{0,2},{1,2}}};
const std::array<Point, 5> kNormal32{{{0,0},{-1,0},{-1,1},{0,-2},{-1,-2}}};
const std::array<Point, 5> kNormal30{{{0,0},{-1,0},{-1,1},{0,-2},{-1,-2}}};
const std::array<Point, 5> kNormal03{{{0,0},{1,0},{1,-1},{0,2},{1,2}}};
const std::array<Point, 5> kI01{{{0,0},{-2,0},{1,0},{-2,1},{1,-2}}};
const std::array<Point, 5> kI10{{{0,0},{2,0},{-1,0},{2,-1},{-1,2}}};
const std::array<Point, 5> kI12{{{0,0},{-1,0},{2,0},{-1,-2},{2,1}}};
const std::array<Point, 5> kI21{{{0,0},{1,0},{-2,0},{1,2},{-2,-1}}};

struct Parent { StateKey previous{}; Action action{Action::Left}; bool has_parent{false}; };

std::vector<Action> reconstruct(const StateKey& state, const std::map<StateKey, Parent>& parents) {
    std::vector<Action> path;
    StateKey cur = state;
    auto it = parents.find(cur);
    while (it != parents.end() && it->second.has_parent) {
        path.push_back(it->second.action);
        cur = it->second.previous;
        it = parents.find(cur);
    }
    std::reverse(path.begin(), path.end());
    return path;
}

bool target_equal(const PieceState& a, const PieceState& b, Piece piece) {
    std::array<Point,4> ca{}, cb{};
    const auto& sa = shape(piece, a.rotation);
    const auto& sb = shape(piece, b.rotation);
    for (int i=0;i<4;++i) {
        ca[static_cast<std::size_t>(i)] = {a.x+sa[static_cast<std::size_t>(i)].x,
                                          a.y+sa[static_cast<std::size_t>(i)].y};
        cb[static_cast<std::size_t>(i)] = {b.x+sb[static_cast<std::size_t>(i)].x,
                                          b.y+sb[static_cast<std::size_t>(i)].y};
    }
    auto sort_cells=[](auto& cells){ std::sort(cells.begin(),cells.end(),[](Point p,Point q){return std::tie(p.x,p.y)<std::tie(q.x,q.y);}); };
    sort_cells(ca); sort_cells(cb);
    if (ca != cb) return false;
    if (piece == Piece::T)
        return (a.rotation % 4) == (b.rotation % 4) && a.last_action_rotation == b.last_action_rotation;
    return true;
}

int count_cells_in_rows(const PieceState& state, Piece piece, const std::array<bool,kBoardHeight>& full) {
    int count=0;
    for (const auto p : shape(piece,state.rotation)) {
        const int y=state.y+p.y;
        if (y>=0 && y<kBoardHeight && full[static_cast<std::size_t>(y)]) ++count;
    }
    return count;
}
} // namespace

const std::array<Point, 4>& shape(Piece piece, int rotation) {
    const int r=((rotation%4)+4)%4;
    switch(piece) {
    case Piece::I: return kI[static_cast<std::size_t>(r)];
    case Piece::J: return kJ[static_cast<std::size_t>(r)];
    case Piece::L: return kL[static_cast<std::size_t>(r)];
    case Piece::O: return kO[static_cast<std::size_t>(r)];
    case Piece::S: return kS[static_cast<std::size_t>(r)];
    case Piece::T: return kT[static_cast<std::size_t>(r)];
    case Piece::Z: return kZ[static_cast<std::size_t>(r)];
    }
    return kI[0];
}

std::array<Point, 5> rotation_kicks(Piece piece, int from, int to) {
    const auto key=std::make_pair(((from%4)+4)%4,((to%4)+4)%4);
    if (piece == Piece::I) {
        if (key==std::make_pair(0,1) || key==std::make_pair(3,2)) return kI01;
        if (key==std::make_pair(1,0) || key==std::make_pair(2,3)) return kI10;
        if (key==std::make_pair(1,2) || key==std::make_pair(0,3)) return kI12;
        if (key==std::make_pair(2,1) || key==std::make_pair(3,0)) return kI21;
        return kZeroKicks;
    }
    if (key==std::make_pair(0,1)) return kNormal01;
    if (key==std::make_pair(1,0)) return kNormal10;
    if (key==std::make_pair(1,2)) return kNormal12;
    if (key==std::make_pair(2,1)) return kNormal21;
    if (key==std::make_pair(2,3)) return kNormal23;
    if (key==std::make_pair(3,2)) return kNormal32;
    if (key==std::make_pair(3,0)) return kNormal30;
    if (key==std::make_pair(0,3)) return kNormal03;
    return kZeroKicks;
}

bool fits(const Board& board, Piece piece, int rotation, int x, int y) noexcept {
    for (const auto p : shape(piece,rotation)) {
        const int px=x+p.x, py=y+p.y;
        if (px<0 || px>=kBoardWidth || py<0 || py>=kBoardHeight) return false;
        if (board.occupied(px,py)) return false;
    }
    return true;
}

std::vector<Placement> enumerate_placements(const Board& board, Piece piece, std::optional<PieceState> start) {
    PieceState initial = start.value_or(PieceState{piece,0,kSpawnX,kSpawnY,false});
    if (initial.piece != piece) return {};
    if (!fits(board,piece,initial.rotation,initial.x,initial.y)) return {};
    StateKey root{initial.rotation,initial.x,initial.y,0};
    std::deque<StateKey> queue{root};
    std::set<StateKey> seen{root};
    std::map<StateKey,Parent> parents;
    parents[root]=Parent{};
    std::vector<StateKey> finals;
    std::map<PositionKey,std::size_t> final_index;

    while(!queue.empty()) {
        const StateKey state=queue.front(); queue.pop_front();
        const auto [r,x,y,last]=state;
        struct Next { Action action; StateKey key; };
        std::vector<Next> next;
        const StateKey left{r,x-1,y,0}, right{r,x+1,y,0}, down{r,x,y+1,0};
        if (fits(board,piece,r,x-1,y)) next.push_back({Action::Left,left});
        if (fits(board,piece,r,x+1,y)) next.push_back({Action::Right,right});
        if (fits(board,piece,r,x,y+1)) next.push_back({Action::Down,down});
        if (piece != Piece::O) {
            for (const auto& pair : {std::make_pair(Action::RotateCW,(r+1)%4),
                                    std::make_pair(Action::RotateCCW,(r+3)%4)}) {
                const auto kicks=rotation_kicks(piece,r,pair.second);
                for (const auto kick : kicks) {
                    const int nx=x+kick.x, ny=y+kick.y;
                    if (fits(board,piece,pair.second,nx,ny)) {
                        const int nlast=(piece==Piece::T)?1:0;
                        next.push_back({pair.first,StateKey{pair.second,nx,ny,nlast}});
                        break;
                    }
                }
            }
        }
        for (const auto& candidate : next) {
            const auto& ns=candidate.key;
            if (seen.insert(ns).second) {
                parents[ns]=Parent{state,candidate.action,true};
                queue.push_back(ns);
            }
        }
        if (!fits(board,piece,r,x,y+1)) {
            const PositionKey pos{r,x,y};
            const auto found=final_index.find(pos);
            if (found==final_index.end()) {
                final_index[pos]=finals.size();
                finals.push_back(state);
            } else if (last!=0) {
                finals[found->second]=state;
            }
        }
    }

    std::vector<Placement> result;
    result.reserve(finals.size());
    std::uint32_t order=0;
    for (const auto& state : finals) {
        const auto [r,x,y,last]=state;
        Placement p;
        p.state=PieceState{piece,r,x,y,last!=0};
        p.route=reconstruct(state,parents);
        p.order=order++;
        result.push_back(std::move(p));
    }
    return result;
}

std::optional<std::vector<Action>> harddrop_route(
    const Board& board, Piece piece, const PieceState& start, const Placement& target) {
    if (start.piece != piece || !fits(board, piece, start.rotation, start.x, start.y))
        return std::nullopt;

    // Bounded state space: four rotations, a small kick-safe x-origin range,
    // board rows and the T-spin last-rotation flag. The hot path performs no
    // tree/set allocations, making one-step replanning much cheaper and stable.
    constexpr int kOriginMinX = -3;
    constexpr int kOriginWidth = kBoardWidth + 6;
    constexpr std::size_t kStateCount =
        static_cast<std::size_t>(4 * kOriginWidth * kBoardHeight * 2);
    struct FastParent {
        std::uint16_t previous{0};
        Action action{Action::Left};
        bool has_parent{false};
    };
    const auto encode = [](int rotation, int x, int y, int last) -> std::size_t {
        return (((static_cast<std::size_t>(rotation) * kOriginWidth +
                   static_cast<std::size_t>(x - kOriginMinX)) * kBoardHeight +
                  static_cast<std::size_t>(y)) * 2u) + static_cast<std::size_t>(last);
    };
    const auto decode = [](std::size_t key, int& rotation, int& x, int& y, int& last) {
        last = static_cast<int>(key % 2u); key /= 2u;
        y = static_cast<int>(key % static_cast<std::size_t>(kBoardHeight));
        key /= static_cast<std::size_t>(kBoardHeight);
        x = static_cast<int>(key % static_cast<std::size_t>(kOriginWidth)) + kOriginMinX;
        key /= static_cast<std::size_t>(kOriginWidth);
        rotation = static_cast<int>(key);
    };

    if (start.x < kOriginMinX || start.x >= kBoardWidth + 3 ||
        start.y < 0 || start.y >= kBoardHeight)
        return std::nullopt;

    std::array<FastParent, kStateCount> parents{};
    std::array<std::uint8_t, kStateCount> visited{};
    std::array<std::uint16_t, kStateCount> queue{};
    const int initial_rotation = ((start.rotation % 4) + 4) % 4;
    const std::size_t root = encode(initial_rotation, start.x, start.y,
                                    start.last_action_rotation ? 1 : 0);
    std::size_t head = 0;
    std::size_t tail = 0;
    queue[tail++] = static_cast<std::uint16_t>(root);
    visited[root] = 1u;

    const auto enqueue = [&](std::size_t from, int rotation, int x, int y,
                             int last, Action action,
                             auto& queue_ref, auto& tail_ref,
                             auto& visited_ref, auto& parent_ref) {
        if (x < kOriginMinX || x >= kBoardWidth + 3 ||
            y < 0 || y >= kBoardHeight)
            return;
        const std::size_t key = encode(rotation, x, y, last);
        if (visited_ref[key] || tail_ref >= kStateCount) return;
        visited_ref[key] = 1u;
        parent_ref[key] = FastParent{static_cast<std::uint16_t>(from), action, true};
        queue_ref[tail_ref++] = static_cast<std::uint16_t>(key);
    };

    while (head < tail) {
        const std::size_t state = queue[head++];
        int rotation = 0, x = 0, y = 0, last = 0;
        decode(state, rotation, x, y, last);

        int drop_y = y;
        while (fits(board, piece, rotation, x, drop_y + 1)) ++drop_y;
        const PieceState dropped{piece, rotation, x, drop_y, last != 0};
        if (target_equal(dropped, target.state, piece)) {
            std::vector<Action> path;
            std::size_t current = state;
            while (current != root && parents[current].has_parent) {
                path.push_back(parents[current].action);
                current = parents[current].previous;
            }
            std::reverse(path.begin(), path.end());
            return path;
        }

        if (fits(board, piece, rotation, x - 1, y))
            enqueue(state, rotation, x - 1, y, 0, Action::Left,
                    queue, tail, visited, parents);
        if (fits(board, piece, rotation, x + 1, y))
            enqueue(state, rotation, x + 1, y, 0, Action::Right,
                    queue, tail, visited, parents);

        if (piece != Piece::O) {
            for (const auto& pair : {
                    std::make_pair(Action::RotateCW, (rotation + 1) % 4),
                    std::make_pair(Action::RotateCCW, (rotation + 3) % 4)}) {
                const auto kicks = rotation_kicks(piece, rotation, pair.second);
                for (const auto kick : kicks) {
                    const int nx = x + kick.x;
                    const int ny = y + kick.y;
                    if (!fits(board, piece, pair.second, nx, ny)) continue;
                    enqueue(state, pair.second, nx, ny, piece == Piece::T ? 1 : 0,
                            pair.first, queue, tail, visited, parents);
                    break;
                }
            }
        }
    }
    return std::nullopt;
}

std::vector<Placement> harddrop_reachable_placements(const Board& board, Piece piece,
                                                      const PieceState& start) {
    std::vector<Placement> out;
    if (start.piece!=piece || !fits(board,piece,start.rotation,start.x,start.y)) return out;
    StateKey root{start.rotation,start.x,start.y,0};
    std::deque<StateKey> queue{root};
    std::set<StateKey> seen{root};
    std::map<StateKey,Parent> parents;
    parents[root]=Parent{};
    std::map<std::tuple<int,int,int,int>,std::size_t> dedup;
    while(!queue.empty()) {
        const auto state=queue.front(); queue.pop_front();
        const auto [r,x,y,last]=state;
        int drop_y=y;
        while(fits(board,piece,r,x,drop_y+1)) ++drop_y;
        PieceState drop{piece,r,x,drop_y,last!=0};
        auto key=std::make_tuple(r,x,drop_y,(piece==Piece::T && last!=0)?1:0);
        if (dedup.find(key)==dedup.end()) {
            Placement p{drop,reconstruct(state,parents),static_cast<std::uint32_t>(out.size())};
            dedup[key]=out.size(); out.push_back(std::move(p));
        }
        struct Next { Action action; StateKey key; };
        std::vector<Next> next;
        if (fits(board,piece,r,x-1,y)) next.push_back({Action::Left,{r,x-1,y,0}});
        if (fits(board,piece,r,x+1,y)) next.push_back({Action::Right,{r,x+1,y,0}});
        if (piece!=Piece::O) {
            for (const auto& pair : {std::make_pair(Action::RotateCW,(r+1)%4),
                                    std::make_pair(Action::RotateCCW,(r+3)%4)}) {
                const auto kicks=rotation_kicks(piece,r,pair.second);
                for (const auto kick:kicks) {
                    const int nx=x+kick.x,ny=y+kick.y;
                    if (fits(board,piece,pair.second,nx,ny)) {
                        next.push_back({pair.first,{pair.second,nx,ny,piece==Piece::T?1:0}});
                        break;
                    }
                }
            }
        }
        for(const auto& candidate:next) if(seen.insert(candidate.key).second) {
            parents[candidate.key]=Parent{state,candidate.action,true}; queue.push_back(candidate.key);
        }
    }
    return out;
}

int detect_tspin(const Board& board, Piece piece, const PieceState& placement) noexcept {
    if (piece!=Piece::T || !placement.last_action_rotation) return 0;
    const int cx=placement.x+1, cy=placement.y+1;
    const bool tl=board.occupied(cx-1,cy-1), tr=board.occupied(cx+1,cy-1);
    const bool bl=board.occupied(cx-1,cy+1), br=board.occupied(cx+1,cy+1);
    const int count=static_cast<int>(tl)+static_cast<int>(tr)+static_cast<int>(bl)+static_cast<int>(br);
    if(count<3) return 0;
    switch((placement.rotation%4+4)%4) {
    case 0: return tl&&tr?2:1;
    case 1: return tr&&br?2:1;
    case 2: return bl&&br?2:1;
    default:return tl&&bl?2:1;
    }
}

Transition apply_transition(const Board& board, Piece piece, const Placement& placement,
                            bool back_to_back, int combo) {
    const auto locked=lock_piece_no_clear(board,piece,placement.state.rotation,
                                          placement.state.x,placement.state.y);
    const int spin=detect_tspin(board,piece,placement.state);
    std::array<bool,kBoardHeight> full{};
    int lines=0;
    for(int y=0;y<kBoardHeight;++y) {
        full[static_cast<std::size_t>(y)]=locked.row_full(y);
        if(full[static_cast<std::size_t>(y)]) ++lines;
    }
    const int eroded=lines*count_cells_in_rows(placement.state,piece,full);
    auto cleared=clear_full_lines(locked);
    static constexpr int tspin_full[5]={400,800,1200,1600,1600};
    static constexpr int tspin_mini[5]={100,200,400,400,400};
    static constexpr int normal[5]={0,100,300,500,800};
    const bool special=spin!=0 ? lines>0 : lines==4;
    int points=spin==2?tspin_full[lines]:(spin==1?tspin_mini[lines]:normal[lines]);
    if(lines>0) {
        if(special && back_to_back) points=static_cast<int>(points*1.5);
        back_to_back=special;
        ++combo;
        points+=50*combo;
    } else combo=-1;
    int bottom_y=placement.state.y;
    for(const auto p:shape(piece,placement.state.rotation)) bottom_y=std::max(bottom_y,placement.state.y+p.y);
    const int drop_height=kBoardHeight-bottom_y-1;
    constexpr double reward_scale=10.0, landing_height_weight=3.0, eroded_weight=3.4;
    constexpr double special_points_weight=2.0;
    const double reward=reward_scale*(-landing_height_weight*drop_height+eroded_weight*eroded)
        + special_points_weight*(special?points:0);
    return Transition{cleared.first,lines,points,back_to_back,combo,reward,spin};
}

} // namespace topbot