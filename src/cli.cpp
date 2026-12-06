#include "cli.hpp"
#include "catalog.hpp"
#include "chat.hpp"
#include "credentials.hpp"
#include "display.hpp"
#include "fsutil.hpp"
#include "registry.hpp"
#include "session.hpp"
#include "signals.hpp"
#include <CLI/CLI.hpp>
#include <algorithm>
#include <cstdlib>
#include <curl/curl.h>
#include <format>
#include <iostream>
#include <ranges>
#include <set>
#include <sstream>
#include <sys/prctl.h>
#include <unistd.h>

namespace zaicli {
namespace {
namespace fs = std::filesystem;
bool color_help() {
    const auto env = [](const char* name) -> std::string_view {
        const char* value = std::getenv(name);
        return value ? value : "";
    };
    if (!env("NO_COLOR").empty())
        return false;
    const auto force = env("CLICOLOR_FORCE");
    if (!force.empty() && force != "0")
        return true;
    const auto term = env("TERM");
    return ::isatty(STDOUT_FILENO) && !term.empty() && term != "dumb";
}

// Add color after CLI11 wraps and aligns the plain text so escape sequences never affect widths.
class ColorHelp final : public CLI::Formatter {
public:
    std::string make_help(const CLI::App* app, std::string name,
                          CLI::AppFormatMode mode) const override {
        std::istringstream input{CLI::Formatter::make_help(app, name, mode)};
        std::string result;
        for (std::string line; std::getline(input, line);) {
            const auto first = line.find_first_not_of(' ');
            if (first == 0 && (line == name || line.starts_with(name + " ")))
                line = std::format("\x1b[1m{}\x1b[0m", line);
            else if (first == 0 && line.ends_with(':'))
                line = std::format("\x1b[1;32m{}\x1b[0m", line);
            else if (first > 0 && first < get_column_width()) {
                auto end = line.find(' ', first);
                if (end != std::string::npos && line[end - 1] == ',') {
                    const auto next = line.find_first_not_of(' ', end);
                    if (next != std::string::npos && line.compare(next, 2, "--") == 0)
                        end = line.find(' ', next);
                }
                if (end == std::string::npos)
                    end = line.size();
                line.insert(end, "\x1b[0m");
                line.insert(first, "\x1b[1;36m");
            }
            result += line + '\n';
        }
        return result;
    }
};

fs::path state_dir() {
    auto path = [](const char* env) -> fs::path {
        auto* value = std::getenv(env);
        return value ? value : "";
    };
    auto root = path("XDG_STATE_HOME");
    if (!root.is_absolute()) {
        root = path("HOME");
        if (!root.is_absolute())
            throw Error{Exit::config, "set HOME or XDG_STATE_HOME to an absolute path"};
        root /= ".local/state";
    }
    return root / "zai-cli";
}
void edit_group(const fs::path& state, const std::string& name, const std::string& csv, bool add) {
    if (!valid_session_name(name))
        throw Error{Exit::usage, "invalid group name"};
    std::vector<std::string> selectors;
    if (!csv.empty()) {
        for (auto part : csv | std::views::split(',')) {
            std::string item(part.begin(), part.end());
            const auto begin = item.find_first_not_of(" \t");
            if (begin == std::string::npos)
                throw Error{Exit::usage, "group member is empty"};
            selectors.emplace_back(item.substr(begin, item.find_last_not_of(" \t") - begin + 1));
        }
    }
    const auto aliases = selectors.empty() ? Aliases{} : checked(load_aliases(state));
    checked(update_groups(state, [&](Groups& groups) -> Result<void> {
        auto existing = groups.find(name);
        if (!add && existing == groups.end())
            return fail(Exit::model, "unknown group");
        std::vector<std::string> ids;
        for (const auto& item : selectors) {
            std::string id = item;
            if (add || !std::ranges::contains(existing->second.members, item)) {
                auto resolved = resolve_model(item, aliases);
                if (!resolved)
                    return std::unexpected(resolved.error());
                id = (*resolved)->id;
            }
            if (std::ranges::contains(ids, id))
                return fail(Exit::usage, "duplicate group member");
            ids.push_back(std::move(id));
        }
        if (add) {
            if (ids.empty())
                return fail(Exit::usage, "supply one or more model IDs");
            auto& group = groups[name];
            for (const auto& id : ids)
                if (!std::ranges::contains(group.members, id))
                    group.members.push_back(id);
            if (group.members.size() > max_group_members)
                return fail(Exit::usage, "group limit is eight models");
            group.saved = utc_now_iso();
        } else {
            auto group = existing;
            for (const auto& id : ids)
                if (!std::erase(group->second.members, id))
                    return fail(Exit::model, "model is not in this group");
            if (ids.empty() || group->second.members.empty())
                groups.erase(group);
            else
                group->second.saved = utc_now_iso();
        }
        return {};
    }));
}
struct ModelCommands {
    CLI::App *find, *show, *save, *remove, *list;
};
ModelCommands model_commands(CLI::App& parent, std::string& words, std::string& name,
                             std::string& id) {
    auto* find = parent.add_subcommand("find", "Find Z.AI model IDs by name");
    find->add_option("words", words, "Search terms (optional)");
    auto* show = parent.add_subcommand("show", "List models, or show details for one model");
    show->add_option("model", id, "Model ID, alias or unique search (optional)");
    auto* save = parent.add_subcommand("save", "Save a model alias");
    save->add_option("alias", name)->required();
    save->add_option("model", id)->required();
    auto* remove = parent.add_subcommand("remove", "Remove an alias");
    remove->add_option("alias", name)->required();
    return {find, show, save, remove, parent.add_subcommand("list", "List saved aliases")};
}
int run(int argc, char** argv, std::string_view url, std::string_view catalog_url) {
    Ask options;
    std::string words, name, id, group_name, members, since = "all";
    bool replace = false;
    bool refresh = false;
    CLI::App app{"Ask Z.AI models through the standard, usage-billed API.", "zai-cli"};
    if (color_help())
        app.formatter(std::make_shared<ColorHelp>());
    app.set_version_flag("-v,--version", "zai-cli " ZAI_CLI_VERSION);
    app.require_subcommand(0, 1);
    app.add_option("-m,--model", options.model, "Model ID, alias or unique search");
    app.add_option("-g,--group", options.group, "Ask every member of a saved group")
        ->excludes("--model");
    app.add_option("-f,--file", options.files, "Attach a file or quoted glob; repeat as needed")
        ->type_size(1)
        ->expected(1)
        ->take_all();
    app.add_option("-s,--system-prompt", options.system, "System instructions or @FILE");
    app.add_option("--role", options.role, "plain or review")
        ->check(CLI::IsMember({"plain", "review"}));
    app.add_option("-e,--effort", options.chat.effort, "Model-specific reasoning effort");
    auto* temperature =
        app.add_option("--temperature", options.chat.temperature, "Sampling temperature (0 to 1)");
    auto* top_p = app.add_option("--top-p", options.chat.top_p, "Nucleus sampling (0.01 to 1)");
    app.add_flag("--no-sample", options.chat.no_sample, "Disable sampling")
        ->excludes(temperature)
        ->excludes(top_p);
    app.add_flag("--json", options.chat.json_output, "Return a validated JSON object")
        ->excludes("--group");
    long long max_tokens = default_output;
    auto* budget = app.add_option("--max-output-tokens", max_tokens,
                                  "Output budget including reasoning (default depends on model)")
                       ->check(CLI::Range(1LL, output_limit));
    app.add_option("--session", options.session, "Continue a named conversation");
    app.add_option("question", options.query, "Question, or - for stdin");
    auto roots = model_commands(app, words, name, id);
    auto* models = app.add_subcommand("models", "Model catalog and aliases")->require_subcommand(1);
    auto leaves = model_commands(*models, words, name, id);
    for (auto* finder : {roots.find, leaves.find})
        finder->add_flag("--refresh", refresh, "Fetch model IDs for the active Z.AI API key");
    auto* group = app.add_subcommand("group", "Manage named groups")->require_subcommand(1);
    auto* add = group->add_subcommand("add", "Create a group or add models");
    auto* drop = group->add_subcommand("remove", "Remove models or the entire group");
    auto* list = group->add_subcommand("list", "List saved groups");
    for (auto* sub : {add, drop})
        sub->add_option("name", group_name)->required();
    add->add_option("models", members, "Comma-separated models")->required();
    drop->add_option("models", members);
    auto* auth =
        app.add_subcommand("auth", "Manage the encrypted local API key")->require_subcommand(1);
    auto* set = auth->add_subcommand("set", "Store a standard API key from hidden input or stdin");
    auto* login = app.add_subcommand("login", "Store an existing standard API key");
    for (auto* sub : {set, login})
        sub->add_flag("--replace", replace, "Replace a previously stored key");
    auto* logout = app.add_subcommand("logout", "Remove the stored API key from this computer");
    auto* status = app.add_subcommand("status", "Check local credential availability");
    auto* spend = app.add_subcommand("spend", "Summarize estimated local API spending");
    spend->add_option("--since", since, "today, 7d, 30d or all");
    for (const char* retired : {"account", "pin", "unpin"})
        app.add_subcommand(retired, "OpenRouter-specific command")->group("");
    try {
        app.parse(argc, argv);
    } catch (const CLI::ParseError& error) {
        return app.exit(error) == 0 ? 0 : 2;
    }
    const auto state = state_dir();
    if (!app.get_subcommands().empty() &&
        (!options.query.empty() || !options.model.empty() || !options.session.empty() ||
         !options.group.empty() || !options.files.empty() || !options.system.empty() ||
         !options.role.empty() || !options.chat.effort.empty() || options.chat.temperature ||
         options.chat.top_p || options.chat.no_sample || options.chat.json_output ||
         budget->count()))
        throw Error{Exit::usage, "question options cannot be combined with a subcommand"};
    checked(ensure_private_dir(state));
    if (refresh)
        checked(refresh_models(state, catalog_url));
    CatalogSnapshot snapshot;
    if (!options.query.empty() || *roots.find || *roots.show || *roots.save || *leaves.find ||
        *leaves.show || *leaves.save || *add || (*drop && !members.empty()))
        snapshot = checked(load_models(state));
    for (auto commands : {roots, leaves}) {
        if (*commands.find || (*commands.show && id.empty())) {
            auto matches = find_models(words);
            std::cerr << "Catalog: " << snapshot.description() << '\n';
            for (auto* model : matches)
                std::cout << model->id
                          << (snapshot.authenticated && !model->listed ? "  (offline profile only)"
                                                                       : "")
                          << '\n';
            return matches.empty() ? 4 : 0;
        }
        if (*commands.show) {
            auto* m = checked(resolve_model(id, checked(load_aliases(state))));
            std::cout << m->id << "\nContext: " << m->context
                      << "\nMaximum output: " << m->max_output
                      << "\nCatalog: " << snapshot.description() << '\n';
            if (snapshot.authenticated)
                std::cout << "Listed in last authenticated catalog: " << (m->listed ? "yes" : "no")
                          << '\n';
            std::cout << "Default output budget: "
                      << (m->output_budget ? std::to_string(*m->output_budget) : "provider default")
                      << '\n';
            if (m->has_price)
                std::cout << std::format("USD per million tokens: input {}, cached {}, output {}\n",
                                         m->input, m->cached, m->output);
            else
                std::cout << "Standard API price: unknown\n";
            std::cout << "Price source checked " << catalog_date << ": " << pricing_url << '\n';
            return 0;
        }
        if (*commands.list) {
            for (const auto& [alias, model] : checked(load_aliases(state)))
                std::cout << alias << ' ' << model << '\n';
            return 0;
        }
        if (*commands.save || *commands.remove) {
            checked(edit_alias(state, name, *commands.save ? std::optional(id) : std::nullopt));
            return 0;
        }
    }
    if (*add || *drop) {
        edit_group(state, group_name, members, static_cast<bool>(*add));
        return 0;
    }
    if (*list) {
        for (const auto& [label, g] : checked(load_groups(state))) {
            std::cout << label;
            for (const auto& item : g.members)
                std::cout << ' ' << item;
            std::cout << '\n';
        }
        return 0;
    }
    if (*login || *set) {
        auto tool = checked(find_creds_tool());
        if (!replace && checked(key_stored(state)))
            throw Error{Exit::refused, "key already stored; use --replace"};
        auto key = checked(read_key());
        auto saved = checked(store_key(tool, state, key, replace));
        if (!saved.durable)
            throw Error{Exit::persist, "key stored but directory sync failed"};
        std::cout << "API key encrypted and stored.\n";
        return 0;
    }
    if (*logout) {
        std::cout << (checked(remove_key(state)) ? "Stored key removed.\n" : "No stored key.\n");
        return 0;
    }
    if (*status) {
        auto key = checked(active_key(state));
        const char* env = std::getenv("ZAI_API_KEY");
        std::cout << (env && *env ? "ZAI_API_KEY is available in this process.\n"
                                  : "Local API key decrypts successfully.\n");
        return 0;
    }
    if (*spend) {
        show_spend(state, since);
        return 0;
    }
    if (!app.get_subcommands().empty())
        throw Error{Exit::usage,
                    "this service-specific command is unavailable on the Z.AI standard API"};
    if (argc == 1) {
        std::cout << app.help();
        return 0;
    }
    if (options.query.empty())
        throw Error{Exit::usage, "provide a question or - for stdin"};
    if (!options.group.empty() && !valid_session_name(options.group))
        throw Error{Exit::usage, "invalid group name"};
    if (budget->count())
        options.chat.max_tokens = max_tokens;
    return ask(options, state, url);
}
} // namespace
int run_cli(int argc, char** argv, std::string_view url, std::string_view catalog_url) {
    install_signal_handlers();
    if (::prctl(PR_SET_DUMPABLE, 0) != 0) {
        std::cerr << "cannot disable process dumps\n";
        return 7;
    }
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK)
        return 5;
    int code = 1;
    try {
        code = run(argc, argv, url, catalog_url);
    } catch (const Error& error) {
        std::cerr << "zai-cli: " << display_metadata(error.message) << '\n';
        code = static_cast<int>(error.code);
    } catch (const std::exception&) {
        std::cerr << "zai-cli: internal error\n";
    }
    curl_global_cleanup();
    return code;
}
} // namespace zaicli
