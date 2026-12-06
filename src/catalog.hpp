#pragma once

#include "common.hpp"
#include <filesystem>
#include <map>
#include <span>
#include <vector>

namespace zaicli {

struct Model {
    std::string id;
    std::string_view context;
    double input;
    double cached;
    double output;
    bool has_price = true;
    bool listed = false;
    std::optional<long long> output_budget = 64000;
    std::string_view max_output = "128K";
};

inline constexpr std::string_view catalog_date = "2026-12-05";
inline constexpr std::string_view pricing_url = "https://docs.z.ai/guides/overview/pricing";
inline constexpr long long output_limit = 131072;
inline constexpr long long default_output = 64000;
inline constexpr std::string_view models_url = "https://api.z.ai/api/paas/v4/models";
inline constexpr std::size_t max_catalog_bytes = 1024 * 1024;

struct CatalogSnapshot {
    std::string checked;
    bool authenticated = false;
    std::size_t count = 0;
    std::string description() const;
};
Result<void> refresh_models(const std::filesystem::path& state, std::string_view url);
Result<CatalogSnapshot> load_models(const std::filesystem::path& state);
std::vector<const Model*> find_models(std::string_view query);
using Aliases = std::map<std::string, std::string>;
Result<Aliases> load_aliases(const std::filesystem::path& state);
Result<void> edit_alias(const std::filesystem::path& state, const std::string& alias,
                        std::optional<std::string> id);
Result<const Model*> resolve_id(std::string_view id);
Result<const Model*> resolve_model(std::string_view name, const Aliases& aliases);
std::optional<double> estimate(const Model& model, const Usage& usage);
std::string utc_now_iso();
} // namespace zaicli
