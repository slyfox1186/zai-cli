#ifndef ZAICLI_REGISTRY_HPP
#define ZAICLI_REGISTRY_HPP

#include "common.hpp"

#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace zaicli {

// ----- groups (groups.json) ---------------------------------------------------------------

inline constexpr std::size_t max_group_members = 8;

struct Group {
    std::vector<std::string> members; // canonical model IDs, 1 to max_group_members
    std::string saved;                // ISO 8601 UTC
};

using Groups = std::map<std::string, Group>;

Result<Groups> load_groups(const std::filesystem::path& state_dir);

// Runs edit on the current groups under locks/groups.lock and writes the result atomically
// when edit succeeds; an error from edit leaves the file unchanged. Returns the written state.
Result<Groups> update_groups(const std::filesystem::path& state_dir,
                             const std::function<Result<void>(Groups&)>& edit);

// ----- group sessions (group-sessions/NAME.json) ------------------------------------------

// The marker that a group conversation named `name` has started: which group owns it and the
// concrete models its first round asked. It is written before any member is asked and never
// changed, so a later round can insist on the same group, those models, and their history.
struct GroupMarker {
    std::string group;
    std::vector<std::string> models;
};

// Nothing when no marker exists; Exit::config when the marker is malformed.
Result<std::optional<GroupMarker>> read_group_marker(const std::filesystem::path& state_dir,
                                                     std::string_view name);
Result<void> mark_group_session(const std::filesystem::path& state_dir, std::string_view name,
                                const std::vector<std::string>& model_ids, std::string_view group);

} // namespace zaicli

#endif // ZAICLI_REGISTRY_HPP
