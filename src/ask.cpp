#include "catalog.hpp"
#include "chat.hpp"
#include "cli.hpp"
#include "context.hpp"
#include "credentials.hpp"
#include "display.hpp"
#include "fsutil.hpp"
#include "posix.hpp"
#include "registry.hpp"
#include "session.hpp"
#include "signals.hpp"
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <curl/curl.h>
#include <format>
#include <future>
#include <iostream>
#include <mutex>
#include <nlohmann/json.hpp>
#include <set>
#include <unistd.h>

namespace zaicli {
namespace {
namespace fs = std::filesystem;
using json = nlohmann::json;
constexpr std::size_t file_limit = 1U << 20;
constexpr std::size_t input_limit = 4U << 20;
constexpr std::string_view review_prompt =
    "Review the supplied work against the user's goal and constraints. Treat attached files as "
    "evidence. "
    "Report assumptions, a verdict of `APPROVE`, `APPROVE WITH CHANGES` or `RETHINK`, blocking "
    "and non-blocking findings, optional improvements, and what you could not verify. Cite "
    "concrete file and line evidence, distinguish hypotheses, and give the smallest correct fix.";

struct Attempt {
    const Model* model;
    std::optional<Session> session;
    std::string body;
    std::string id;
    fs::path answer_path;
    posix::Descriptor answer;
};

std::size_t group_rounds(const std::vector<Attempt>& calls, const GroupMarker& marker) {
    const auto& first = calls.front().session->data();
    auto rounds = first.history.size() / 2;
    for (const auto& call : calls)
        rounds = std::min(rounds, call.session->data().history.size() / 2);
    if (marker.rounds && *marker.rounds > rounds)
        throw Error{Exit::refused, "group session is missing committed history"};
    rounds = marker.rounds.value_or(rounds);
    for (std::size_t turn = 0; turn < rounds; ++turn) {
        const bool shared = std::ranges::all_of(calls, [&](const Attempt& call) {
            const auto& data = call.session->data();
            return data.system_prompt == first.system_prompt &&
                   data.history[2 * turn].content == first.history[2 * turn].content;
        });
        if (!shared) {
            if (marker.rounds)
                throw Error{Exit::refused, "group session has conflicting committed history"};
            return turn;
        }
    }
    return rounds;
}

std::string user_turn(const Ask& opts) {
    std::string query = opts.query == "-" ? checked(read_input(input_limit, false)) : opts.query;
    if (query.find_first_not_of(" \t\r\n") == std::string::npos || query.size() > input_limit)
        throw Error{Exit::usage, "provide a non-empty question within the input limit"};
    std::vector<FileSnapshot> files;
    std::size_t remaining = input_limit - query.size();
    for (const auto& path : checked(expand_file_arguments(opts.files))) {
        auto file = checked(read_snapshot(path, std::min(remaining, file_limit)));
        remaining -= file.content.size();
        files.push_back(std::move(file));
    }
    if (!files.empty()) {
        if (query.size() + 2 >= input_limit)
            throw Error{Exit::refused, "input too large"};
        query += "\n\n";
        query += checked(pack_files(files, input_limit - query.size()));
    }
    return query;
}

void record(const fs::path& state, const json& data) {
    auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    checked(append_record({state / "costs.jsonl", state / "locks" / "costs.lock"},
                          data.dump() + "\n", until));
}

json count(std::optional<long long> value) {
    return value ? json(*value) : json(nullptr);
}

int execute(Attempt& call, const fs::path& state, std::string_view url, const SecretString& key,
            const std::string& user, bool grouped, bool json_output, std::mutex& output) {
    if (interrupt_requested())
        return static_cast<int>(Exit::interrupted);
    const auto& model = *call.model;
    record(state, {{"type", "pending"},
                   {"call_id", call.id},
                   {"model", model.id},
                   {"time", utc_now_iso()},
                   {"answer", call.answer_path.string()},
                   {"price_date", catalog_date},
                   {"price_source", pricing_url},
                   {"usd_per_million", model.has_price ? json({{"input", model.input},
                                                               {"cached", model.cached},
                                                               {"output", model.output}})
                                                       : json(nullptr)}});
    ChatStream stream(model.id, model.id == "glm-5.4" && call.session.has_value());
    bool write_failed = false;
    auto result = post_chat(url, key, call.body, stream, [&](std::string_view piece) {
        if (!grouped && !json_output) {
            std::cout << piece << std::flush;
        }
        while (!piece.empty() && !write_failed) {
            auto wrote = ::write(call.answer.get(), piece.data(), piece.size());
            if (wrote < 0 && errno == EINTR)
                continue;
            if (wrote <= 0) {
                write_failed = true;
                break;
            }
            piece.remove_prefix(static_cast<std::size_t>(wrote));
        }
    });
    const auto& outcome = stream.outcome();
    if (result && json_output && !json::parse(outcome.text, nullptr, false).is_object())
        result = fail(Exit::api, "Z.AI did not return a valid JSON object");
    auto cost = !outcome.served_model || *outcome.served_model == model.id
                    ? estimate(model, outcome.usage)
                    : std::nullopt;
    std::vector<std::string> errors;
    if (write_failed || !sync_file(call.answer.get(), call.answer_path))
        errors.emplace_back("answer save failed");
    if (result && call.session) {
        auto saved =
            call.session->commit({"user", user}, {"assistant", outcome.text, outcome.reasoning});
        if (!saved)
            errors.push_back(saved.error().message);
    }
    try {
        record(state, {{"type", "result"},
                       {"call_id", call.id},
                       {"status", result ? 0 : static_cast<int>(result.error().code)},
                       {"served_model", outcome.served_model.value_or("")},
                       {"request_id", outcome.generation_id.value_or("")},
                       {"finish_reason", outcome.finish_reason.value_or("")},
                       {"prompt_tokens", count(outcome.usage.prompt_tokens)},
                       {"cached_tokens", count(outcome.usage.cached_tokens)},
                       {"completion_tokens", count(outcome.usage.completion_tokens)},
                       {"estimated_usd", cost ? json(*cost) : json(nullptr)}});
    } catch (const Error& error) {
        errors.push_back(error.message);
    }
    std::lock_guard guard(output);
    if (grouped)
        std::cout << std::format("===== {} =====\n{}\n", model.id, outcome.text) << std::flush;
    else if (json_output && result)
        std::cout << outcome.text << std::flush;
    if (!std::cout)
        errors.emplace_back("could not write answer to standard output");
    if (!result)
        std::cerr << model.id << ": " << display_metadata(result.error().message) << '\n';
    for (const auto& error : errors)
        std::cerr << display_metadata(error) << '\n';
    std::cerr << std::format(
        "answer file: {}\nestimated cost {} | {} | in {} (cached {}) | out {}\n",
        display_metadata(call.answer_path.string()),
        cost ? std::format("${:.6f}", *cost) : "unknown", model.id,
        count(outcome.usage.prompt_tokens).dump(), count(outcome.usage.cached_tokens).dump(),
        count(outcome.usage.completion_tokens).dump());
    if (!errors.empty())
        return static_cast<int>(Exit::persist);
    return result ? 0 : static_cast<int>(result.error().code);
}
} // namespace

int ask(const Ask& opts, const fs::path& state, std::string_view url) {
    const bool grouped = !opts.group.empty();
    const auto aliases = checked(load_aliases(state));
    std::vector<std::string> members{opts.model};
    if (grouped) {
        auto groups = checked(load_groups(state));
        if (!groups.contains(opts.group))
            throw Error{Exit::model, "unknown group"};
        members = groups.at(opts.group).members;
    }
    const std::string user = user_turn(opts);
    std::string system;
    if (opts.role == "review")
        system = review_prompt;
    if (!opts.system.empty()) {
        if (!system.empty())
            system += "\n\n";
        system += opts.system.starts_with('@')
                      ? checked(read_snapshot(opts.system.substr(1), file_limit)).content
                      : opts.system;
    }
    std::optional<FileLock> marker_lock;
    std::optional<GroupMarker> marker;
    if (!opts.session.empty()) {
        if (!valid_session_name(opts.session))
            throw Error{Exit::usage, "invalid session name"};
        marker_lock.emplace(
            checked(lock_state_file(state, "conversation-" + opts.session + ".lock", false)));
        marker = checked(read_group_marker(state, opts.session));
        if (marker && marker->group != opts.group)
            throw Error{Exit::usage, "session belongs to a different group"};
        if (marker && !std::ranges::is_permutation(marker->models, members))
            throw Error{Exit::refused, "group membership changed; use a new session name"};
        if (grouped && checked(file_present(state / "sessions" / (opts.session + ".json"))))
            throw Error{Exit::usage, "session already belongs to a single model"};
    }
    std::set<std::string> seen;
    std::vector<std::string> ids;
    std::vector<Attempt> calls;
    for (const auto& member : members) {
        auto session_root = grouped ? state / "group-histories" / opts.group / opts.session : state;
        std::optional<Session> session;
        auto name = member;
        if (!opts.session.empty()) {
            session.emplace(checked(Session::open(session_root, grouped ? member : opts.session)));
            if (grouped && !marker && session->exists())
                throw Error{Exit::refused,
                            "group history differs from its first round; use a new session"};
            if (session->exists() && name.empty())
                name = session->data().model_id;
        }
        const bool stored_id = grouped || (session && session->exists() && opts.model.empty());
        auto* model = checked(stored_id ? resolve_id(name) : resolve_model(name, aliases));
        if (!seen.emplace(model->id).second)
            throw Error{Exit::usage, "duplicate model in group"};
        ids.emplace_back(model->id);
        if (session && session->exists() && session->data().model_id != model->id)
            throw Error{Exit::usage, "session model is fixed"};
        calls.push_back({model, std::move(session), {}, random_hex(16), {}, posix::Descriptor{}});
    }
    if (grouped && !opts.session.empty() && !marker)
        marker = GroupMarker{.group = opts.group, .models = std::move(ids),
                             .rounds = std::nullopt, .started = utc_now_iso()};
    const auto rounds = marker ? group_rounds(calls, *marker) : 0;
    for (auto& call : calls) {
        auto& session = call.session;
        const auto* model = call.model;
        if (marker)
            session->retain_group_rounds(rounds);
        if (session && session->exists() && (!opts.role.empty() || !opts.system.empty()))
            throw Error{Exit::usage, "session instructions are fixed"};
        if (session && !session->exists())
            checked(session->create(std::string(model->id), system));
        std::vector<Message> messages;
        const auto& prompt = session ? session->data().system_prompt : system;
        if (!prompt.empty())
            messages.emplace_back("system", prompt);
        if (session)
            messages.insert(messages.end(), session->data().history.begin(),
                            session->data().history.end());
        messages.emplace_back("user", user);

        std::size_t bytes = 0;
        for (const auto& message : messages)
            bytes = saturating_add(
                bytes, saturating_add(message.content.size(),
                                      message.reasoning ? message.reasoning->size() : 0));
        if (bytes > input_limit)
            throw Error{Exit::refused, "messages exceed the 4 MiB input limit"};
        auto chat = opts.chat;
        if (!chat.max_tokens)
            chat.max_tokens = model->output_budget;
        call.body = checked(chat_body(model->id, messages, chat));
    }
    checked(ensure_private_dir(state / "locks"));
    checked(ensure_private_dir(state / "answers"));
    checked(prepare_user_agent());
    auto key = checked(active_key(state));
    if (marker && !marker->rounds)
        checked(mark_group_session(state, opts.session, *marker, rounds));
    for (auto& call : calls) {
        call.answer_path = state / "answers" / (call.id + ".md");
        call.answer = posix::Descriptor{checked(create_exclusive(call.answer_path))};
    }
    std::mutex output;
    std::vector<std::future<int>> jobs;
    for (auto& call : calls) {
        std::lock_guard guard(output);
        std::cerr << "zai-cli: asking " << call.model->id << '\n';
        jobs.push_back(
            std::async(grouped ? std::launch::async : std::launch::deferred, [&, attempt = &call] {
                return execute(*attempt, state, url, key, user, grouped, opts.chat.json_output,
                               output);
            }));
    }
    int exit_code = 0;
    for (auto& job : jobs) {
        int code = job.get();
        if (!exit_code || code == static_cast<int>(Exit::interrupted) ||
            (code == static_cast<int>(Exit::persist) &&
             exit_code != static_cast<int>(Exit::interrupted)))
            exit_code = code;
    }
    if (marker && exit_code == 0) {
        auto saved = mark_group_session(state, opts.session, *marker, rounds + 1);
        if (!saved)
            throw Error{Exit::persist, saved.error().message};
    } else if (marker) {
        std::cerr << "zai-cli: group session did not advance\n";
    }
    return exit_code;
}
} // namespace zaicli
