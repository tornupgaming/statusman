cmake_minimum_required(VERSION 3.25)
project(Statusman LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Static CRT
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Compiler flags
add_compile_options(/W4 /WX /permissive- /utf-8)
add_compile_definitions(_CRT_SECURE_NO_WARNINGS)

# Release optimization
add_compile_options($<$<CONFIG:Release>:/O2> $<$<CONFIG:Release>:/GL> $<$<CONFIG:Release>:/GS->)
add_link_options($<$<CONFIG:Release>:/LTCG> $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>)

# Third-party (nlohmann/json)
add_library(third_party INTERFACE)
target_include_directories(third_party INTERFACE ${CMAKE_SOURCE_DIR}/third_party)

# Main executable
add_executable(statusman src/main.cpp)
target_link_libraries(statusman PRIVATE third_party winhttp)
