#include "catalog.hpp"
#include "fsutil.hpp"
#include "session.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <format>
#include <nlohmann/json.hpp>
#include <sstream>

namespace zaicli {
namespace {
const std::vector<Model> published = {{"glm-5.4", "1M", 1.4, .26, 4.4, true, false, std::nullopt},
                                      {"glm-5.3", "1M", 1.4, .26, 4.4},
                                      {"glm-5.3-flash", "1M", .15, .03, .50},
                                      {"glm-5.3-flashx", "1M", .37, .075, 1.25},
                                      {"glm-5.3-flashx-legal", "1M", .37, .075, 1.25},
                                      {"glm-5.2", "1M", 1.4, .26, 4.4},
                                      {"glm-5.1", "200K", 1.4, .26, 4.4},
                                      {"glm-5", "200K", 1, .2, 3.2},
                                      {"glm-4.7", "200K", .6, .11, 2.2},
                                      {"glm-4.6", "200K", .6, .11, 2.2}};
std::vector<Model> models = published;
const Model* exact(std::string_view id) {
    auto it = std::ranges::find(models, id, &Model::id);
    return it == std::end(models) ? nullptr : std::addressof(*it);
}
} // namespace
std::string CatalogSnapshot::description() const {
    if (checked.empty())
        return "offline profiles; run find --refresh for account membership";
    if (!authenticated)
        return "legacy public schema from " + checked +
               "; run find --refresh for account membership";
    return std::format("authenticated models API at {} ({} model IDs)", checked, count);
}

Result<CatalogSnapshot> load_models(const std::filesystem::path& state) {
    const auto path = state / "catalog.json";
    auto present = file_present(path);
    if (!present)
        return std::unexpected(present.error());
    models = published;
    if (!*present)
        return CatalogSnapshot{};
    auto text = read_private_regular_file(path, max_catalog_bytes);
    if (!text)
        return std::unexpected(text.error());
    auto doc = nlohmann::json::parse(*text, nullptr, false);
    if (!doc.is_object() || !doc.contains("ids") || !doc.at("ids").is_array() ||
        !doc.contains("checked") || !doc.at("checked").is_string() ||
        (doc.contains("source") && doc.at("source") != "models_api"))
        return fail(Exit::config, "invalid catalog.json; run find --refresh");
    const auto checked = doc.at("checked").get<std::string>();
    std::chrono::sys_seconds timestamp{};
    std::istringstream input{checked};
    input >> std::chrono::parse("%FT%TZ", timestamp);
    if (input.fail() || std::format("{:%FT%TZ}", timestamp) != checked)
        return fail(Exit::config, "invalid catalog timestamp; run find --refresh");
    for (const auto& item : doc.at("ids")) {
        if (!item.is_string() || !valid_session_name(item.get<std::string>()))
            return fail(Exit::config, "invalid ID in catalog.json");
        auto id = item.get<std::string>();
        auto it = std::ranges::find(models, id, &Model::id);
        if (it == models.end())
            models.push_back({id, "unknown", 0, 0, 0, false, true, std::nullopt, "unknown"});
        else
            it->listed = true;
    }
    return CatalogSnapshot{checked, doc.contains("source"), doc.at("ids").size()};
}

std::vector<const Model*> find_models(std::string_view query) {
    std::istringstream input{std::string(query)};
    std::vector<std::string> words;
    for (std::string word; input >> word;) {
        std::ranges::transform(word, word.begin(), [](unsigned char c) { return std::tolower(c); });
        words.push_back(std::move(word));
    }
    std::vector<const Model*> matches;
    for (const auto& model : models) {
        if (std::ranges::all_of(words, [&](const auto& word) { return model.id.contains(word); })) {
            matches.push_back(&model);
        }
    }
    return matches;
}
Result<Aliases> load_aliases(const std::filesystem::path& state) {
    auto file = state / "models.json";
    auto present = file_present(file);
    if (!present)
        return std::unexpected(present.error());
    if (!*present)
        return Aliases{};
    auto text = read_private_regular_file(file, 1024 * 1024);
    if (!text)
        return std::unexpected(text.error());
    auto data = nlohmann::json::parse(*text, nullptr, false);
    if (!data.is_object())
        return fail(Exit::config, "invalid models.json");
    Aliases aliases;
    for (const auto& [name, id] : data.items()) {
        if (!valid_session_name(name) || !id.is_string() ||
            !valid_session_name(id.get<std::string>()))
            return fail(Exit::config, "invalid alias in models.json");
        aliases.emplace(name, id.get<std::string>());
    }
    return aliases;
}
Result<const Model*> resolve_id(std::string_view id) {
    if (auto* model = exact(id))
        return model;
    return fail(
        Exit::model,
        std::format("saved model ID {} is missing from the catalog; run find --refresh", id));
}

Result<const Model*> resolve_model(std::string_view name, const Aliases& aliases) {
    if (name.empty())
        return fail(Exit::usage, "a new question needs -m MODEL or -g GROUP");
    if (auto* model = exact(name))
        return model;
    if (auto it = aliases.find(std::string(name)); it != aliases.end()) {
        if (auto* model = exact(it->second))
            return model;
        return fail(Exit::model,
                    std::format("alias {} refers to missing model ID {}; run find --refresh", name,
                                it->second));
    }
    auto matches = find_models(name);
    if (matches.size() == 1)
        return matches.front();
    return fail(Exit::model, "unknown or ambiguous model; use zai-cli find to see exact IDs");
}
Result<void> edit_alias(const std::filesystem::path& state, const std::string& alias,
                        std::optional<std::string> id) {
    if (!valid_session_name(alias) || (id && exact(alias)))
        return fail(Exit::usage, "invalid or reserved alias");
    auto lock = lock_state_file(state, "models.lock");
    if (!lock)
        return std::unexpected(lock.error());
    auto aliases = load_aliases(state);
    if (!aliases)
        return std::unexpected(aliases.error());
    if (id) {
        if (!exact(*id))
            return fail(Exit::model, "save needs an exact catalog ID");
        std::erase_if(*aliases, [&](const auto& pair) { return pair.second == *id; });
        (*aliases)[alias] = *id;
    } else if (aliases->erase(alias) == 0)
        return fail(Exit::model, "unknown alias");
    return atomic_write(state / "models.json", nlohmann::json(*aliases).dump(2) + "\n");
}
std::optional<double> estimate(const Model& model, const Usage& usage) {
    if (!model.has_price || !usage.prompt_tokens || !usage.cached_tokens ||
        !usage.completion_tokens || *usage.cached_tokens > *usage.prompt_tokens)
        return {};
    return ((*usage.prompt_tokens - *usage.cached_tokens) * model.input +
            *usage.cached_tokens * model.cached + *usage.completion_tokens * model.output) /
           1000000.;
}
std::string utc_now_iso() {
    return std::format("{:%FT%TZ}",
                       std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
}
} // namespace zaicli
