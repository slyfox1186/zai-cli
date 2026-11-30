#include "cli.hpp"
#include <charconv>
#include <cstdlib>

int main(int argc, char** argv) {
    const char* value = std::getenv("ZAI_TEST_PORT");
    if (!value)
        return 2;
    std::string_view input(value);
    unsigned port = 0;
    auto [end, error] = std::from_chars(input.data(), input.data() + input.size(), port);
    if (error != std::errc{} || end != input.data() + input.size() || !port || port > 65535)
        return 2;
    const auto models = "http://127.0.0.1:" + std::to_string(port) + "/api/paas/v4/models";
    return zaicli::run_cli(
        argc, argv, "http://127.0.0.1:" + std::to_string(port) + "/api/paas/v4/chat/completions",
        models);
}
