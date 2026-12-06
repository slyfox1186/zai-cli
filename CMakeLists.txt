cmake_minimum_required(VERSION 3.30)
project(zai_cli VERSION 0.1.1 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

find_package(CURL REQUIRED)
find_package(OpenSSL REQUIRED COMPONENTS Crypto)
find_package(Threads REQUIRED)
include(FetchContent)
function(zai_find_headers variable header dependency url sha256)
    if(NOT EXISTS "${${variable}}/${header}")
        unset(${variable} CACHE)
    endif()
    find_path(${variable} NAMES "${header}")
    if(${variable})
        return()
    endif()

    set(user_agent "$ENV{USER_AGENT}")
    if(user_agent STREQUAL "")
        execute_process(COMMAND bash -ic [=[printf '%s' "$USER_AGENT"]=]
            OUTPUT_VARIABLE user_agent ERROR_QUIET COMMAND_ERROR_IS_FATAL ANY)
    endif()
    if(user_agent STREQUAL "" OR user_agent MATCHES "[\r\n]")
        message(FATAL_ERROR "Set USER_AGENT to a browser User-Agent to download ${dependency}")
    endif()
    message(STATUS "Using build-local ${dependency} headers")
    file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/_deps")
    set(archive "${CMAKE_BINARY_DIR}/_deps/${dependency}-${sha256}.tar.gz")
    # Pass the header directly so semicolons in the browser identity stay in one HTTP header.
    file(DOWNLOAD "${url}" "${archive}" EXPECTED_HASH "SHA256=${sha256}"
        TLS_VERIFY ON HTTPHEADER "User-Agent: ${user_agent}" SHOW_PROGRESS)
    FetchContent_Declare(${dependency}
        URL "${archive}" URL_HASH "SHA256=${sha256}"
        SOURCE_SUBDIR include)
    FetchContent_MakeAvailable(${dependency})
    set(${variable} "${${dependency}_SOURCE_DIR}/include" PARENT_SCOPE)
endfunction()

zai_find_headers(JSON_INCLUDE_DIR nlohmann/json.hpp nlohmann_json
    https://codeload.github.com/nlohmann/json/tar.gz/refs/tags/v3.12.0
    4b92eb0c06d10683f7447ce9406cb97cd4b453be18d7279320f7b2f025c10187)
zai_find_headers(CLI11_INCLUDE_DIR CLI/CLI.hpp cli11
    https://codeload.github.com/CLIUtils/CLI11/tar.gz/refs/tags/v2.7.2
    46eef3101da70852ec7af026e09d485ccee81813331c8c6052d39344443b83da)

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
