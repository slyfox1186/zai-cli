#pragma once

#include "common.hpp"
#include <filesystem>
#include <vector>

namespace zaicli {

struct Ask {
    std::string model, group, session, query, system, role, effort;
    std::vector<std::string> files;
    std::optional<long long> max_tokens;
};
template <class T> T checked(Result<T> result) {
    if (!result)
        throw std::move(result.error());
    if constexpr (!std::is_void_v<T>)
        return std::move(*result);
}
int ask(const Ask& options, const std::filesystem::path& state, std::string_view url);
int run_cli(int argc, char** argv, std::string_view url, std::string_view catalog_url);
void show_spend(const std::filesystem::path& state, const std::string& period);
} // namespace zaicli
