#include "topbot/diagnostics.hpp"
#include <chrono>
#include <ctime>
#include <iomanip>
#include <sstream>

namespace topbot {
namespace {
std::string now_text() {
    const auto now=std::chrono::system_clock::now();
    const auto time=std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm,&time);
#else
    localtime_r(&time,&tm);
#endif
    std::ostringstream out;
    out<<std::put_time(&tm,"%Y-%m-%d %H:%M:%S");
    return out.str();
}
std::string escape_json(const std::string& in) {
    std::string out;
    for(char c:in) {
        if(c=='\\' || c=='"') { out.push_back('\\'); out.push_back(c); }
        else if(c=='\n') out+="\\n";
        else if(c=='\r') out+="\\r";
        else out.push_back(c);
    }
    return out;
}
}

DiagnosticLog::DiagnosticLog(const std::filesystem::path& path):stream_(path,std::ios::out|std::ios::app) {}

void DiagnosticLog::event(const std::string& code,const GameState& state,const std::string& message) {
    std::lock_guard<std::mutex> guard(mutex_);
    if(!stream_) return;
    stream_<<"{\"time\":\""<<now_text()<<"\",\"code\":\""<<escape_json(code)
           <<"\",\"version\":"<<state.version<<",\"board_hash\":"<<state.board.hash()
           <<",\"board_cells\":"<<state.board.occupied_count()
           <<",\"current\":\""<<(state.current_piece?to_char(*state.current_piece):'?')
           <<"\",\"hold\":\""<<(state.hold?to_char(*state.hold):'-')
           <<"\",\"message\":\""<<escape_json(message)<<"\"}\n";
    stream_.flush();
}

} // namespace topbot
