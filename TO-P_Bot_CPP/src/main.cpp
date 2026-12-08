#include "topbot/diagnostics.hpp"
#include "topbot/planner.hpp"
#include "topbot/state_manager.hpp"
#include <iostream>
#include <string>

using namespace topbot;

int main(int argc,char** argv) {
    if(argc>1 && std::string(argv[1])!="--demo" && std::string(argv[1])!="--self-test") {
        std::cout << "TO-P Bot C++ native core 0.2\n"
                  << "Usage: topbot_cli [--demo|--self-test]\n"
                  << "Use topbot_live.exe for the Windows live runtime; this executable is the offline planner/demo.\n";
        return 0;
    }
    if(argc>1 && std::string(argv[1])=="--self-test") {
        std::cout << "Run topbot_tests for the native test suite.\n";
        return 0;
    }

    GameState game;
    game.current_piece=Piece::T;
    game.next_queue={Piece::I,Piece::O,Piece::L,Piece::Z,Piece::S};
    SearchConfig config;
    config.depth=2;
    config.beam_width=2;
    config.strategy=Strategy::Tetris;
    config.hold_enabled=true;
    config.require_direct_harddrop_for_root=true;
    config.use_top_evaluator=true;

    Planner planner(config);
    const auto result=planner.plan(game);
    std::cout << "TO-P Bot C++ native core 0.2\n";
    std::cout << "Board hash: " << game.board.hash() << "\n";
    std::cout << "Current: " << to_char(*game.current_piece)
              << " Hold: " << (game.hold?to_char(*game.hold):'-') << " Next: ";
    for(auto piece:game.next_queue) std::cout<<to_char(piece);
    std::cout << "\n";
    if(!result) {
        std::cout << "No legal plan found.\n";
        return 2;
    }
    std::cout << "Decision: " << (result->use_hold?"HOLD ":"KEEP ")
              << "play " << to_char(result->action_piece)
              << " at rotation=" << result->placement.state.rotation
              << " x=" << result->placement.state.x
              << " y=" << result->placement.state.y
              << " route=";
    for(auto action:result->placement.route) std::cout<<to_string(action)<<' ';
    std::cout << "\nScore: " << result->score
              << " normal=" << (result->normal_score?std::to_string(*result->normal_score):"n/a")
              << " hold=" << (result->hold_score?std::to_string(*result->hold_score):"n/a")
              << " predicted lines=" << result->predicted_transition.lines_cleared << "\n";
    std::cout << "Predicted board:\n" << result->predicted_transition.board_after_clear.render() << "\n";
    return 0;
}