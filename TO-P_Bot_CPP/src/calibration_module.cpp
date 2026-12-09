#include "topbot/calibration_module.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <filesystem>
#endif

namespace topbot {

CalibrationModule::~CalibrationModule() { unload(); }

bool CalibrationModule::load(std::string* error) {
#ifdef _WIN32
    unload();
    std::wstring path(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, path.data(),
                                             static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size()) {
        if (error) *error = "Cannot resolve executable directory for Calibration.dll.";
        return false;
    }
    path.resize(length);
    const auto dll_path = std::filesystem::path(path).parent_path() / L"TopBot.Calibration.dll";
    HMODULE module = LoadLibraryW(dll_path.c_str());
    if (!module) {
        if (error) *error = "Cannot load TopBot.Calibration.dll from the executable directory.";
        return false;
    }

    const auto version = reinterpret_cast<VersionFn>(
        GetProcAddress(module, "topbot_calibration_abi_version"));
    const auto create = reinterpret_cast<CreateFn>(
        GetProcAddress(module, "topbot_calibration_create"));
    destroy_ = reinterpret_cast<DestroyFn>(
        GetProcAddress(module, "topbot_calibration_destroy"));
    check_ = reinterpret_cast<CheckFn>(
        GetProcAddress(module, "topbot_calibration_check"));
    if (!version || !create || !destroy_ || !check_ ||
        version() != TOPBOT_MODULE_ABI_VERSION) {
        if (error) *error = "Calibration.dll exports or ABI version are invalid.";
        FreeLibrary(module);
        destroy_ = nullptr;
        check_ = nullptr;
        return false;
    }
    instance_ = create();
    if (!instance_) {
        if (error) *error = "Calibration.dll could not create its recognizer instance.";
        FreeLibrary(module);
        destroy_ = nullptr;
        check_ = nullptr;
        return false;
    }
    module_ = module;
    return true;
#else
    if (error) *error = "Calibration.dll execution requires Windows.";
    return false;
#endif
}

void CalibrationModule::unload() noexcept {
#ifdef _WIN32
    if (instance_ && destroy_) destroy_(instance_);
    instance_ = nullptr;
    destroy_ = nullptr;
    check_ = nullptr;
    if (module_) FreeLibrary(static_cast<HMODULE>(module_));
    module_ = nullptr;
#endif
}

int CalibrationModule::check(const Frame& frame,
                             const TopbotCalibrationRequest& request,
                             TopbotCalibrationResult& result,
                             std::string* error) noexcept {
#ifdef _WIN32
    if (!loaded() || !frame.valid()) {
        if (error) *error = "Calibration module is not loaded or the frame is invalid.";
        return -1;
    }
    TopbotCalibrationFrame input{};
    input.struct_size = sizeof(input);
    input.pixels = frame.pixels.data();
    input.pixel_bytes = static_cast<std::uint64_t>(frame.pixels.size());
    input.width = static_cast<std::uint32_t>(frame.width);
    input.height = static_cast<std::uint32_t>(frame.height);
    input.channels = frame.channels;
    input.bgra32 = frame.bgra32 ? 1u : 0u;
    input.sequence = frame.sequence;

    result = {};
    result.struct_size = sizeof(result);
    const int status = check_(instance_, &input, &request, &result);
    if (status < 0 && error) *error = "Calibration.dll rejected the frame/request.";
    return status;
#else
    (void)frame; (void)request; (void)result;
    if (error) *error = "Calibration.dll execution requires Windows.";
    return -1;
#endif
}

bool CalibrationModule::loaded() const noexcept {
#ifdef _WIN32
    return module_ != nullptr && instance_ != nullptr && check_ != nullptr;
#else
    return false;
#endif
}

} // namespace topbot
