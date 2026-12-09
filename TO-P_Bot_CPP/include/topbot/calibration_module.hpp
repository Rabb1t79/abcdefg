#pragma once

#include "topbot/module_api.h"
#include "topbot/vision.hpp"

#include <string>

namespace topbot {

class CalibrationModule {
public:
    CalibrationModule() = default;
    ~CalibrationModule();
    CalibrationModule(const CalibrationModule&) = delete;
    CalibrationModule& operator=(const CalibrationModule&) = delete;

    bool load(std::string* error = nullptr);
    void unload() noexcept;
    int check(const Frame& frame,
              const TopbotCalibrationRequest& request,
              TopbotCalibrationResult& result,
              std::string* error = nullptr) noexcept;
    bool loaded() const noexcept;

private:
#ifdef _WIN32
    void* module_{nullptr};
    TopbotCalibration* instance_{nullptr};
    using VersionFn = std::uint32_t (*)();
    using CreateFn = TopbotCalibration* (*)();
    using DestroyFn = void (*)(TopbotCalibration*);
    using CheckFn = std::int32_t (*)(TopbotCalibration*,
        const TopbotCalibrationFrame*, const TopbotCalibrationRequest*,
        TopbotCalibrationResult*);
    DestroyFn destroy_{nullptr};
    CheckFn check_{nullptr};
#endif
};

} // namespace topbot
