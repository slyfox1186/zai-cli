cmake_minimum_required(VERSION 3.30)
project(zai_cli VERSION 0.1.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

find_package(CURL REQUIRED)
find_package(OpenSSL REQUIRED COMPONENTS Crypto)
find_package(Threads REQUIRED)
find_path(JSON_INCLUDE_DIR nlohmann/json.hpp REQUIRED)
find_path(CLI11_INCLUDE_DIR CLI/CLI.hpp REQUIRED)

add_library(zai_core STATIC
    src/ask.cpp src/catalog.cpp src/chat.cpp src/cli.cpp src/context.cpp
    src/credentials.cpp src/discovery.cpp src/display.cpp src/fsutil.cpp src/key_input.cpp src/registry.cpp
    src/session.cpp src/signals.cpp src/spend.cpp src/sse.cpp)
target_include_directories(zai_core PUBLIC src)
target_include_directories(zai_core SYSTEM PRIVATE "${JSON_INCLUDE_DIR}" "${CLI11_INCLUDE_DIR}")
target_compile_options(zai_core PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(zai_core PUBLIC CURL::libcurl OpenSSL::Crypto Threads::Threads)
target_compile_definitions(zai_core PRIVATE ZAI_CLI_VERSION="${PROJECT_VERSION}")
add_executable(zai-cli src/main.cpp)
target_link_libraries(zai-cli PRIVATE zai_core)
install(TARGETS zai-cli RUNTIME DESTINATION bin)

option(ZAI_TESTS "Build the loopback-only test entry point" OFF)
if(ZAI_TESTS)
    add_executable(zai-cli-local-test tests/local_main.cpp)
    target_link_libraries(zai-cli-local-test PRIVATE zai_core)
endif()
