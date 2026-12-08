#pragma once
#include "topbot/types.hpp"
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>

namespace topbot {

class DiagnosticLog {
public:
    explicit DiagnosticLog(const std::filesystem::path& path);
    void event(const std::string& code, const GameState& state,
               const std::string& message);
private:
    std::mutex mutex_;
    std::ofstream stream_;
};

} // namespace topbot
