cmake_minimum_required(VERSION 3.21)
project(TOP_Official_AI_Takeover LANGUAGES CXX RC)

if(NOT WIN32)
  message(FATAL_ERROR "This controller is Windows-only.")
endif()
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
  message(FATAL_ERROR "Build as Win32/x86; the verified TOP client is PE32/i386.")
endif()

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_executable(TOP_Official_AI_Takeover WIN32
  src/main.cpp
  app.rc
)
target_compile_features(TOP_Official_AI_Takeover PRIVATE cxx_std_17)
target_compile_definitions(TOP_Official_AI_Takeover PRIVATE
  UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0601
)
target_compile_options(TOP_Official_AI_Takeover PRIVATE /W4 /permissive- /EHsc /utf-8)
target_include_directories(TOP_Official_AI_Takeover PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(TOP_Official_AI_Takeover PRIVATE bcrypt)
set_target_properties(TOP_Official_AI_Takeover PROPERTIES OUTPUT_NAME "TOP_Official_AI_Takeover")
