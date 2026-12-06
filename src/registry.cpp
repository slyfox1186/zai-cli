#include "registry.hpp"

#include "catalog.hpp"
#include "common.hpp"
#include "fsutil.hpp"

#include "session.hpp"

#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>

#include <algorithm>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace zaicli {
namespace {

namespace fs = std::filesystem;
using nlohmann::json;

constexpr std::string_view groups_file_name = "groups.json";
constexpr std::string_view groups_lock_name = "groups.lock";
constexpr std::string_view group_sessions_dir_name = "group-sessions";
constexpr int json_indent = 2;

std::string encode(const json& document) {
    // Replacing invalid UTF-8 keeps dump() from throwing on malformed command-line text.
    return document.dump(json_indent, ' ', false, json::error_handler_t::replace) + "\n";
}

// The text of a registry file, or nothing when it does not exist.
Result<std::optional<std::string>> read_registry(const fs::path& file) {
    const auto present = file_present(file);
    if (!present) {
        return std::unexpected(present.error());
    }
    if (!*present) {
        return std::optional<std::string>{};
    }
    auto text = read_private_file(file);
    if (!text) {
        return std::unexpected(text.error());
    }
    return std::optional<std::string>{std::move(*text)};
}

// A non-empty array of non-empty strings, or nothing.
std::optional<std::vector<std::string>> string_list(const json& value) {
    if (!value.is_array() || value.empty()) {
        return std::nullopt;
    }
    std::vector<std::string> items;
    for (const json& item : value) {
        if (!item.is_string() || item.get_ref<const std::string&>().empty()) {
            return std::nullopt;
        }
        items.push_back(item.get<std::string>());
    }
    return items;
}

std::optional<std::string> saved_time(const json& entry) {
    const auto found = entry.find("saved");
    if (found == entry.end() || !found->is_string()) {
        return std::nullopt;
    }
    return found->get<std::string>();
}

// ----- groups -------------------------------------------------------------------------------

Error corrupt_groups(const fs::path& file, std::string_view name) {
    const std::string which = name.empty() ? std::string() : std::format(" (group {})", name);
    return Error{
        .code = Exit::config,
        .message = std::format("group file {} is corrupt{}; fix or remove that entry",
                               file.string(), which),
    };
}

Result<Groups> decode_groups(std::string_view text, const fs::path& file) {
    const json document = json::parse(text, nullptr, false);
    if (!document.is_object() || !document.contains("groups") ||
        !document.at("groups").is_object()) {
        return std::unexpected(corrupt_groups(file, ""));
    }
    Groups groups;
    for (const auto& [name, entry] : document.at("groups").items()) {
        if (name.empty() || !entry.is_object() || !entry.contains("members")) {
            return std::unexpected(corrupt_groups(file, name));
        }
        auto members = string_list(entry.at("members"));
        auto saved = saved_time(entry);
        if (!members.has_value() || members->size() > max_group_members || !saved.has_value()) {
            return std::unexpected(corrupt_groups(file, name));
        }
        groups.emplace(name, Group{.members = std::move(*members), .saved = std::move(*saved)});
    }
    return groups;
}

std::string encode_groups(const Groups& groups) {
    json entries = json::object();
    for (const auto& [name, group] : groups) {
        entries.emplace(name, json{{"members", group.members}, {"saved", group.saved}});
    }
    return encode(json{{"groups", std::move(entries)}});
}

} // namespace

Result<Groups> load_groups(const fs::path& state_dir) {
    const fs::path file = state_dir / groups_file_name;
    const auto text = read_registry(file);
    if (!text) {
        return std::unexpected(text.error());
    }
    if (!text->has_value()) {
        return Groups{};
    }
    return decode_groups(**text, file);
}

Result<Groups> update_groups(const fs::path& state_dir,
                             const std::function<Result<void>(Groups&)>& edit) {
    const auto lock = lock_state_file(state_dir, groups_lock_name);
    if (!lock) {
        return std::unexpected(lock.error());
    }
    auto groups = load_groups(state_dir);
    if (!groups) {
        return std::unexpected(groups.error());
    }
    if (auto edited = edit(*groups); !edited) {
        return std::unexpected(edited.error());
    }
    if (const auto written = atomic_write(state_dir / groups_file_name, encode_groups(*groups));
        !written) {
        return std::unexpected(written.error());
    }
    return std::move(*groups);
}

Result<std::optional<GroupMarker>> read_group_marker(const fs::path& state_dir,
                                                     std::string_view name) {
    if (!valid_session_name(name)) {
        return fail(Exit::usage, "invalid session name; use 1 to 64 letters, digits, '.', '_' or "
                                 "'-'");
    }
    const fs::path file = state_dir / group_sessions_dir_name / (std::string(name) + ".json");
    const auto text = read_registry(file);
    if (!text) {
        return std::unexpected(text.error());
    }
    if (!text->has_value()) {
        return std::optional<GroupMarker>{};
    }
    const json document = json::parse(**text, nullptr, false);
    const auto group = document.is_object() ? document.find("group") : document.end();
    auto models = document.is_object() && document.contains("models")
                      ? string_list(document.at("models"))
                      : std::nullopt;
    const auto rounds = document.is_object() ? document.find("rounds") : document.end();
    if (!document.is_object() || group == document.end() || !group->is_string() ||
        group->get_ref<const std::string&>().empty() || !models.has_value() ||
        (rounds != document.end() &&
         (!rounds->is_number_unsigned() ||
          !std::in_range<std::size_t>(rounds->get<std::uint64_t>())))) {
        return fail(Exit::config,
                    std::format("group session marker {} is corrupt; start a new session name",
                                file.string()));
    }
    return std::optional<GroupMarker>{GroupMarker{
        .group = group->get<std::string>(),
        .models = std::move(*models),
        .rounds = rounds == document.end() ? std::nullopt
                                           : std::optional{rounds->get<std::size_t>()},
        .started = document.contains("started") && document.at("started").is_string()
                       ? document.at("started").get<std::string>()
                       : std::string{}}};
}

Result<void> mark_group_session(const fs::path& state_dir, std::string_view name,
                                const GroupMarker& marker, std::size_t rounds) {
    if (!valid_session_name(name)) {
        return fail(Exit::usage, "invalid session name; use 1 to 64 letters, digits, '.', '_' or "
                                 "'-'");
    }
    const fs::path dir = state_dir / group_sessions_dir_name;
    if (const auto made = ensure_private_dir(dir); !made) {
        return std::unexpected(made.error());
    }
    const json record{{"group", marker.group}, {"models", marker.models},
                      {"started", marker.started}, {"rounds", rounds}};
    return atomic_write(dir / (std::string(name) + ".json"), encode(record));
}

} // namespace zaicli
