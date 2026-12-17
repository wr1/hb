cmake_minimum_required(VERSION 3.20)
project(harnessbar LANGUAGES CXX)

set(TREEPARSEPP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/treeparsepp" CACHE PATH "treeparsepp source directory")
if(NOT EXISTS "${TREEPARSEPP_DIR}/include/treeparsepp/treeparsepp.hpp")
    message(FATAL_ERROR "Missing dependency header: ${TREEPARSEPP_DIR}/include/treeparsepp/treeparsepp.hpp")
endif()

find_package(SQLite3 REQUIRED)

add_executable(hb
    src/main.cpp
    src/bar.cpp
    src/config.cpp
    src/git.cpp
    src/process.cpp
    src/start.cpp
    src/state.cpp)
target_compile_features(hb PRIVATE cxx_std_20)
target_include_directories(hb SYSTEM PRIVATE "${TREEPARSEPP_DIR}/include")
target_link_libraries(hb PRIVATE SQLite::SQLite3)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(hb PRIVATE -Wall -Wextra -Wpedantic)
endif()

install(TARGETS hb RUNTIME DESTINATION bin)
install(CODE "execute_process(COMMAND \"\${CMAKE_COMMAND}\" -E create_symlink hb \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/bin/harnessbar\")")
