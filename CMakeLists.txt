cmake_minimum_required(VERSION 3.20)
project(brn LANGUAGES CXX)

set(TREEPARSEPP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/treeparsepp" CACHE PATH "treeparsepp source directory")
if(NOT EXISTS "${TREEPARSEPP_DIR}/include/treeparsepp/treeparsepp.hpp")
    message(FATAL_ERROR "Missing dependency header: ${TREEPARSEPP_DIR}/include/treeparsepp/treeparsepp.hpp")
endif()

find_package(SQLite3 REQUIRED)

add_executable(brn
    src/main.cpp
    src/bar.cpp
    src/config.cpp
    src/git.cpp
    src/process.cpp
    src/start.cpp
    src/state.cpp)
target_compile_features(brn PRIVATE cxx_std_20)
target_include_directories(brn SYSTEM PRIVATE "${TREEPARSEPP_DIR}/include")
target_link_libraries(brn PRIVATE SQLite::SQLite3)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(brn PRIVATE -Wall -Wextra -Wpedantic)
endif()

install(TARGETS brn RUNTIME DESTINATION bin)
