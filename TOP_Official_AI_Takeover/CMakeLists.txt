cmake_minimum_required(VERSION 3.21)
project(TOP_Official_AI_Takeover LANGUAGES C CXX)

if(NOT WIN32)
  message(FATAL_ERROR "This project is Windows-only.")
endif()
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
  message(FATAL_ERROR "Build as Win32/x86; the verified TOP client is PE32/i386.")
endif()

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_executable(TOP_Official_AI_Takeover WIN32
  src/main.cpp
)
target_compile_features(TOP_Official_AI_Takeover PRIVATE cxx_std_17)
target_compile_definitions(TOP_Official_AI_Takeover PRIVATE
  UNICODE _UNICODE _WIN32_WINNT=0x0601
)
target_compile_options(TOP_Official_AI_Takeover PRIVATE /W4 /permissive- /EHsc /utf-8)
target_link_libraries(TOP_Official_AI_Takeover PRIVATE bcrypt)
set_target_properties(TOP_Official_AI_Takeover PROPERTIES OUTPUT_NAME "TOP_Official_AI_Takeover")

# Static local-file inspector. It reads only the selected PE file; it never
# opens the TOP process and does not use or export any live memory table.
# HDE32 is used only for x86 instruction-boundary candidates in the offline report.
add_executable(TOP_Client_Inspector WIN32
  src/pe_inspector.cpp
  src/hde/hde32.c
)
target_compile_features(TOP_Client_Inspector PRIVATE cxx_std_17)
target_compile_definitions(TOP_Client_Inspector PRIVATE
  UNICODE _UNICODE _WIN32_WINNT=0x0601
)
target_compile_options(TOP_Client_Inspector PRIVATE
  /W4 /utf-8
  $<$<COMPILE_LANGUAGE:CXX>:/permissive->
  $<$<COMPILE_LANGUAGE:CXX>:/EHsc>
)
target_link_libraries(TOP_Client_Inspector PRIVATE bcrypt comdlg32)
set_target_properties(TOP_Client_Inspector PROPERTIES OUTPUT_NAME "TOP_Client_Inspector")
