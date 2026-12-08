#include "topbot/evaluator.hpp"
#include <algorithm>
#include <array>
#include <optional>

namespace topbot {
namespace {
using FeatureRow = std::optional<std::array<int,kBoardWidth>>;

std::optional<int> field_cell(const std::array<FeatureRow,kBoardHeight>& field,int y,int x) {
    if(y<0 || y>=kBoardHeight || x<0 || x>=kBoardWidth) return std::nullopt;
    const auto& row=field[static_cast<std::size_t>(y)];
    if(!row) return std::nullopt;
    return (*row)[static_cast<std::size_t>(x)];
}

int score_features(const Features& f, Strategy strategy, ThinkState state, int combo_count) {
    const int h=f.highest_block, ht=f.horizontal_transitions, vt=f.vertical_transitions;
    const int holes=f.blocked_cells, wells=f.wells, lines=f.filled_lines;
    const int shape=f.tetris_shape, blocked_wells=f.blocked_wells;
    if(strategy==Strategy::Tetris || strategy==Strategy::TSpin) {
        int start_score=0;
        if(state==ThinkState::Build) {
            if(lines>0 && lines<3) start_score-=1000;
            else if(lines==3 || lines==4) start_score+=1000;
            return start_score-10*h-10*ht-10*vt-1000*holes-9*wells+lines+10*shape-10*blocked_wells;
        }
        return -100*h-100*ht-100*vt-10*holes-9*wells+100*lines-10*blocked_wells;
    }
    if(strategy==Strategy::Ren) {
        int start_score=0;
        if(state==ThinkState::Build) {
            if(lines>0) {
                if(combo_count>=5) start_score+=5000;
                else if(combo_count>=1) start_score+=2000;
                else start_score-=1000;
            }
            return start_score-10*h-10*ht-10*vt-1000*holes-9*wells+100*shape-10*blocked_wells;
        }
        if(lines>0) {
            if(combo_count>=5) start_score+=5000;
            else if(combo_count>=1) start_score+=2000;
        }
        return start_score-100*h-100*ht-100*vt-10*holes-9*wells+100*lines-10*blocked_wells;
    }
    if(strategy==Strategy::Classic)
        return -100*h-100*ht-100*vt-10*holes-9*wells+100*lines-10*blocked_wells;
    if(strategy==Strategy::Beginner) return -10*h-100*vt+lines;
    if(strategy==Strategy::TetrisBeginner) {
        if(state==ThinkState::Build) {
            const int start_score=(lines>0&&lines<3)?-1000:((lines==3||lines==4)?1000:0);
            return start_score-10*h-10*ht-10*vt+lines+10*shape;
        }
        return -10*h-10*ht-10*vt+lines;
    }
    return 0;
}

int default_block_highest(const Board& board) {
    for(int y=0;y<kBoardHeight;++y) if(board.rows[static_cast<std::size_t>(y)]!=0)
        return kBoardHeight-y;
    return 0;
}
} // namespace

StrategySettings strategy_settings(Strategy strategy) noexcept {
    switch(strategy) {
    case Strategy::Tetris: return {0,0,false,8,-1};
    case Strategy::Ren: return {0,0,false,12,-5000};
    case Strategy::TSpin: return {500,1000,true,4,-1};
    case Strategy::Classic: return {0,0,false,-1,-1};
    case Strategy::Beginner: return {1000,0,false,-1,-1};
    case Strategy::TetrisBeginner: return {10000,0,false,8,-1};
    }
    return {};
}

Features extract_features(const Board& board, ThinkState state, Strategy strategy) {
    std::array<FeatureRow,kBoardHeight> field{};
    int horizontal=0, filled_lines=0;
    int i=kBoardHeight-1;
    // This deliberately mirrors the recovered Lua source's reverse scan and
    // sparse rows. Full rows are counted without advancing the compacted index.
    const int block_highest=default_block_highest(board);
    const int start_height=kBoardHeight-block_highest;
    int highest_block=kBoardHeight;
    for(int y=kBoardHeight-1;y>=0;--y) {
        const auto rowmask=board.rows[static_cast<std::size_t>(y)];
        int btype=1;
        bool full=true,empty=true;
        std::array<int,kBoardWidth> output{};
        for(int x=kBoardWidth-1;x>=0;--x) {
            const int value=(rowmask>>x)&1u;
            output[static_cast<std::size_t>(x)]=value;
            if(value!=0) empty=false;
            if(btype!=value) { btype=value; full=false; ++horizontal; }
        }
        field[static_cast<std::size_t>(i)]=output;
        if(!full) --i;
        else ++filled_lines;
        if(btype==0) ++horizontal;
        if(i<start_height && empty) {
            highest_block=kBoardHeight-(i+2);
            break;
        }
    }

    int vertical=0, blocked_cells=0, wells=0, tetris_shape=0, blocked_wells=0;
    for(int x=0;x<kBoardWidth;++x) {
        std::optional<int> btype=0;
        bool blocked=false;
        int blocked_height=0;
        int y=kBoardHeight-highest_block;
        while(y<kBoardHeight) {
            const auto value=field_cell(field,y,x);
            if(btype!=value) {
                if(!blocked) { blocked=true; blocked_height=y; }
                btype=value;
                ++vertical;
            }
            if(blocked && value && *value==0) {
                ++blocked_cells;
                blocked_wells+=y-blocked_height;
            }
            const std::optional<int> left=(x==0)?std::optional<int>(1):field_cell(field,y,x-1);
            const std::optional<int> right=(x==kBoardWidth-1)?std::optional<int>(1):field_cell(field,y,x+1);

            if((strategy==Strategy::Tetris || strategy==Strategy::TSpin || strategy==Strategy::TetrisBeginner)
               && state==ThinkState::Build) {
                if(!blocked && left==std::optional<int>(1) && right==std::optional<int>(1)) {
                    int scan=y;
                    while(scan<kBoardHeight) {
                        const auto scan_cell=field_cell(field,scan,x);
                        if(scan_cell!=std::optional<int>(0)) break;
                        int empty_count=0;
                        const auto& row=field[static_cast<std::size_t>(scan)];
                        if(row) for(int row_value:*row) if(row_value==0) ++empty_count;
                        if(empty_count==1) ++tetris_shape;
                        ++scan;
                    }
                }
            }
            if(strategy==Strategy::Ren && state==ThinkState::Build) {
                if(!blocked && left==std::optional<int>(1)) {
                    int scan=y;
                    while(scan<kBoardHeight) {
                        int lpos=-1,rpos=kBoardWidth,empty_count=0;
                        const auto& row=field[static_cast<std::size_t>(scan)];
                        if(row) for(int j=0;j<kBoardWidth;++j) {
                            const int row_value=(*row)[static_cast<std::size_t>(j)];
                            if(row_value==0) { if(lpos<0) lpos=j; ++empty_count; }
                            else if(lpos>=0 && rpos>=kBoardWidth) rpos=j;
                        }
                        if(empty_count==3 && rpos-lpos==3 && lpos==x) ++tetris_shape;
                        else break;
                        ++scan;
                    }
                }
            }
            if(left==std::optional<int>(1) && right==std::optional<int>(1)) {
                int scan=y;
                while(scan<kBoardHeight) {
                    if(field_cell(field,scan,x)!=std::optional<int>(0)) break;
                    ++wells; ++scan;
                }
            }
            ++y;
        }
        if(btype==std::optional<int>(0)) ++vertical;
    }
    return Features{highest_block,horizontal,vertical,blocked_cells,wells,filled_lines,
                    tetris_shape,blocked_wells,kBoardHeight,start_height};
}

ThinkState determine_state(const Board& board, Strategy strategy, int combo_count) {
    const int get_height=kBoardHeight;
    const int last_height=kBoardHeight;
    const int block_highest=default_block_highest(board);
    const int lua_height=block_highest-(get_height-last_height);
    if(strategy==Strategy::Tetris || strategy==Strategy::TetrisBeginner)
        return lua_height>=8?ThinkState::Busy:ThinkState::Build;
    if(strategy==Strategy::TSpin) return lua_height>=4?ThinkState::Busy:ThinkState::Build;
    if(strategy==Strategy::Ren) {
        const auto features=extract_features(board,ThinkState::Build,strategy);
        const int build_score=score_features(features,strategy,ThinkState::Build,combo_count);
        if(lua_height>=12 || build_score < -5000) return ThinkState::Busy;
        return ThinkState::Build;
    }
    return ThinkState::Fixed;
}

ScoreResult evaluate_board(const Board& board, Strategy strategy,
                           std::optional<ThinkState> state, int combo_count) {
    const auto selected=state.value_or(determine_state(board,strategy,combo_count));
    const auto features=extract_features(board,selected,strategy);
    return ScoreResult{score_features(features,strategy,selected,combo_count),strategy,selected,features};
}

int legacy_heuristic(const Board& board) noexcept {
    int row_transitions=0;
    for(int y=kHiddenRows;y<kBoardHeight;++y) {
        int prev=1;
        for(int x=0;x<kBoardWidth;++x) {
            const int cell=board.occupied(x,y)?1:0;
            if(cell!=prev) ++row_transitions;
            prev=cell;
        }
        if(prev!=1) ++row_transitions;
    }
    int col_transitions=0,holes=0;
    std::array<int,kBoardWidth> heights{};
    for(int x=0;x<kBoardWidth;++x) {
        int prev=0,top=kBoardHeight;
        for(int y=kHiddenRows;y<kBoardHeight;++y) {
            const int cell=board.occupied(x,y)?1:0;
            if(cell!=prev) ++col_transitions;
            prev=cell;
            if(cell && y<top) top=y;
        }
        if(prev!=1) ++col_transitions;
        heights[static_cast<std::size_t>(x)]=kBoardHeight-top;
        for(int y=top+1;y<kBoardHeight;++y) if(!board.occupied(x,y)) ++holes;
    }
    int wells=0;
    constexpr int sentinel=99;
    for(int x=0;x<kBoardWidth;++x) {
        const int left=x>0?heights[static_cast<std::size_t>(x-1)]:sentinel;
        const int right=x<kBoardWidth-1?heights[static_cast<std::size_t>(x+1)]:sentinel;
        const int depth=std::min(left,right)-heights[static_cast<std::size_t>(x)];
        if(depth>0) wells+=depth*(depth+1)/2;
    }
    return static_cast<int>(10.0*(-3.2*row_transitions-9.3*col_transitions-7.9*holes-3.4*wells));
}

} // namespace topbot