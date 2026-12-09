cmake_minimum_required(VERSION 3.20)
project(TO_P_Bot_CPP VERSION 0.2.0 LANGUAGES CXX)

if(MSVC)
    # Ship a self-contained native executable without requiring a separate
    # Visual C++ runtime installer on the Windows 10 test machine.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

# Repository policy keeps tests/fixtures/probes under the ignored .local tree.
# Normal GitHub builds therefore compile only the production application.
option(TOPBOT_BUILD_TESTS "Build deterministic native tests from .local/tests" OFF)
option(TOPBOT_BUILD_VALIDATION_TOOLS "Build local Python differential probes from .local/tools" OFF)

add_library(topbot_core
    src/types.cpp
    src/board.cpp
    src/rules.cpp
    src/evaluator.cpp
    src/planner.cpp
    src/state_manager.cpp
    src/pipeline.cpp
    src/diagnostics.cpp
    src/module_runtime.cpp
    src/calibration_module.cpp
    src/async_lanes.cpp
    src/vision.cpp
    src/live_runtime.cpp
    platform/win32/win32_input.cpp
    platform/win32/win32_capture.cpp
)
target_include_directories(topbot_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(topbot_core PUBLIC cxx_std_17)
set_target_properties(topbot_core PROPERTIES CXX_EXTENSIONS OFF)
if(MSVC)
    target_compile_options(topbot_core PRIVATE /W4 /permissive- /EHsc)
    target_compile_definitions(topbot_core PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)
else()
    target_compile_options(topbot_core PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
endif()
if(WIN32)
    target_link_libraries(topbot_core PUBLIC user32 gdi32)
endif()

find_package(Threads REQUIRED)
target_link_libraries(topbot_core PUBLIC Threads::Threads)

add_library(topbot_input SHARED modules/input/input.cpp)
if(WIN32)
    target_link_libraries(topbot_input PRIVATE winmm)
endif()
add_library(topbot_movement SHARED modules/movement/movement.cpp)
add_library(topbot_reflex SHARED modules/reflex/reflex.cpp)
add_library(topbot_lifecycle SHARED modules/lifecycle/lifecycle.cpp)
add_library(topbot_calibration SHARED
    modules/calibration/calibration.cpp
    src/types.cpp
    src/board.cpp
    src/rules.cpp
    src/vision.cpp
)

foreach(module_target IN ITEMS topbot_input topbot_movement topbot_reflex topbot_lifecycle topbot_calibration topbot_calibration)
    target_include_directories(${module_target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_compile_features(${module_target} PRIVATE cxx_std_17)
    target_compile_definitions(${module_target} PRIVATE TOPBOT_MODULE_BUILD)
    target_link_libraries(${module_target} PRIVATE Threads::Threads)
    set_target_properties(${module_target} PROPERTIES CXX_EXTENSIONS OFF PREFIX "")
    if(MSVC)
        target_compile_options(${module_target} PRIVATE /W4 /permissive- /EHsc)
    else()
        target_compile_options(${module_target} PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
    endif()
endforeach()

set_target_properties(topbot_input PROPERTIES OUTPUT_NAME "TopBot.Input")
set_target_properties(topbot_movement PROPERTIES OUTPUT_NAME "TopBot.Movement")
set_target_properties(topbot_reflex PROPERTIES OUTPUT_NAME "TopBot.Reflex")
set_target_properties(topbot_lifecycle PROPERTIES OUTPUT_NAME "TopBot.Lifecycle")
set_target_properties(topbot_calibration PROPERTIES OUTPUT_NAME "TopBot.Calibration")

add_executable(topbot_live src/live_main.cpp)
target_link_libraries(topbot_live PRIVATE topbot_core)
add_dependencies(topbot_live topbot_input topbot_movement topbot_reflex topbot_lifecycle topbot_calibration)

if(WIN32)
    foreach(module_target IN ITEMS topbot_input topbot_movement topbot_reflex topbot_lifecycle topbot_calibration)
        add_custom_command(TARGET topbot_live POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:${module_target}>
                $<TARGET_FILE_DIR:topbot_live>
        )
    endforeach()
endif()

add_executable(topbot_cli src/main.cpp)
target_link_libraries(topbot_cli PRIVATE topbot_core)


if(WIN32)
    add_executable(topbot_gui WIN32 src/gui_main.cpp)
    target_link_libraries(topbot_gui PRIVATE topbot_core comctl32)
    target_compile_features(topbot_gui PRIVATE cxx_std_17)
    if(MSVC)
        target_compile_options(topbot_gui PRIVATE /W4 /permissive- /EHsc /utf-8)
        target_compile_definitions(topbot_gui PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    add_dependencies(topbot_gui topbot_input topbot_movement topbot_reflex topbot_lifecycle topbot_calibration)
endif()


if(TOPBOT_BUILD_TESTS)
    set(TOPBOT_TEST_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/.local/tests/test_main.cpp")
    if(NOT EXISTS "${TOPBOT_TEST_SOURCE}")
        message(FATAL_ERROR "TOPBOT_BUILD_TESTS=ON, but .local/tests/test_main.cpp is missing. Use the development bundle or keep local tests under .local/.")
    endif()
    enable_testing()
    add_executable(topbot_tests "${TOPBOT_TEST_SOURCE}")
    target_link_libraries(topbot_tests PRIVATE topbot_core)
    add_test(NAME topbot_native_tests COMMAND topbot_tests)
endif()

if(TOPBOT_BUILD_VALIDATION_TOOLS)
    foreach(tool IN ITEMS eval placement planner)
        if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.local/tools/${tool}_probe.cpp")
            message(FATAL_ERROR "Missing .local validation probe: ${tool}_probe.cpp")
        endif()
    endforeach()
    add_executable(topbot_eval_probe .local/tools/eval_probe.cpp)
    target_link_libraries(topbot_eval_probe PRIVATE topbot_core)
    add_executable(topbot_placement_probe .local/tools/placement_probe.cpp)
    target_link_libraries(topbot_placement_probe PRIVATE topbot_core)
    add_executable(topbot_planner_probe .local/tools/planner_probe.cpp)
    target_link_libraries(topbot_planner_probe PRIVATE topbot_core)
endif()
