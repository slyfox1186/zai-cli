#include "chat.hpp"
#include "credentials.hpp"
#include "signals.hpp"
#include <cstdio>

#include <curl/curl.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <memory>

namespace zaicli {
namespace {

struct Transfer {
    CURL* curl;
    ChatStream& stream;
    const std::function<void(std::string_view)>& on_text;
    SseParser parser;
    std::string error_body;
    std::optional<Error> error;
};

int check_interrupt(void*, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    return interrupt_requested() ? 1 : 0;
}

std::size_t receive(char* data, std::size_t size, std::size_t count, void* user) noexcept {
    auto& transfer = *static_cast<Transfer*>(user);
    const std::string_view bytes{data, size * count};
    try {
        long status = 0;
        char* type = nullptr;
        curl_easy_getinfo(transfer.curl, CURLINFO_RESPONSE_CODE, &status);
        curl_easy_getinfo(transfer.curl, CURLINFO_CONTENT_TYPE, &type);
        if (status != 200 || type == nullptr ||
            !std::string_view(type).starts_with("text/event-stream")) {
            constexpr std::size_t error_limit = 8192;
            transfer.error_body.append(bytes.substr(0, error_limit - transfer.error_body.size()));
            return bytes.size();
        }

        std::vector<std::string> events;
        auto parsed = transfer.parser.feed(bytes, events);
        for (const auto& event : events) {
            auto text = transfer.stream.on_data(event);
            if (!text) {
                transfer.error = text.error();
                return 0;
            }
            if (!text->empty()) {
                transfer.on_text(*text);
            }
        }
        if (!parsed) {
            transfer.error = parsed.error();
            return 0;
        }
        return bytes.size();
    } catch (...) {
        return 0;
    }
}

} // namespace

Result<void> prepare_user_agent() {
    const char* current = std::getenv("USER_AGENT");
    if (!current || !*current) {
        FILE* pipe =
            popen(R"shell(/bin/bash -ic 'printf "\0%s" "$USER_AGENT"' 2>/dev/null)shell", "r");
        if (!pipe)
            return fail(Exit::config, "could not read USER_AGENT");
        std::string output;
        for (int c; (c = std::fgetc(pipe)) != EOF;)
            output.push_back(static_cast<char>(c));
        const int status = pclose(pipe);
        const auto marker = output.rfind(char(0));
        if (status != 0 || marker == std::string::npos || marker + 1 == output.size() ||
            setenv("USER_AGENT", output.c_str() + marker + 1, 1) != 0)
            return fail(Exit::config, "set USER_AGENT in your interactive shell");
        current = std::getenv("USER_AGENT");
    }
    if (std::string_view(current).find_first_of("\r\n") != std::string_view::npos)
        return fail(Exit::config, "invalid USER_AGENT");
    return {};
}

Result<std::string> chat_body(std::string_view model, std::span<const Message> messages,
                              const ChatOptions& options) {
    using nlohmann::json;
    if (model.empty() || messages.empty()) {
        return fail(Exit::usage, "a model and a message are required");
    }
    json body{{"model", model}, {"stream", true}, {"messages", json::array()}};
    for (const auto& message : messages) {
        json item = {{"role", message.role}, {"content", message.content}};
        if (message.reasoning)
            item["reasoning_content"] = *message.reasoning;
        body["messages"].push_back(std::move(item));
    }
    if (options.max_tokens) {
        if (*options.max_tokens <= 0) {
            return fail(Exit::usage, "--max-output-tokens must be positive");
        }
        body["max_tokens"] = *options.max_tokens;
    }
    if (const auto temperature = options.temperature) {
        if (!(*temperature >= 0.0 && *temperature <= 1.0))
            return fail(Exit::usage, "--temperature must be between 0 and 1");
        body["temperature"] = *temperature;
    }
    if (const auto top_p = options.top_p) {
        if (!(*top_p >= 0.01 && *top_p <= 1.0))
            return fail(Exit::usage, "--top-p must be between 0.01 and 1");
        body["top_p"] = *top_p;
    }
    if (options.no_sample)
        body["do_sample"] = false;
    const bool glm54_or_glm53 = model == "glm-5.4" || model == "glm-5.3" ||
                               model == "glm-5.3-flash" || model == "glm-5.3-flashx" ||
                               model == "glm-5.3-flashx-legal";
    if (options.json_output) {
        if (!glm54_or_glm53)
            return fail(Exit::usage, "--json requires GLM-5.4 or a GLM-5.3 series model");
        body["response_format"] = {{"type", "json_object"}};
    }
    const auto& effort = options.effort;
    if (!effort.empty()) {
        constexpr std::array<std::string_view, 7> levels{"none", "minimal", "low", "medium",
                                                         "high", "xhigh",   "max"};
        if (!std::ranges::contains(levels, effort)) {
            return fail(Exit::usage, "unknown reasoning effort");
        }
        if (glm54_or_glm53 && effort != "low" && effort != "high" && effort != "max") {
            return fail(Exit::usage, std::string(model) + " supports low, high and max effort");
        }
        if (model == "glm-5.2" || glm54_or_glm53) {
            body["thinking"] = {{"type", "enabled"}};
            body["reasoning_effort"] = effort;
        } else if (effort == "none" && (model == "glm-5.1" || model == "glm-5" ||
                                        model == "glm-4.7" || model == "glm-4.6")) {
            body["thinking"] = {{"type", "disabled"}};
        } else {
            return fail(Exit::usage, std::string(model) +
                                         " has no documented mapping for that effort; omit "
                                         "--effort to use the provider default");
        }
    }
    try {
        return body.dump();
    } catch (const json::exception&) {
        return fail(Exit::usage, "chat input must be valid UTF-8");
    }
}

Result<void> post_chat(std::string_view url, const SecretString& key, std::string_view body,
                       ChatStream& stream, const std::function<void(std::string_view)>& on_text) {
    const char* user_agent = std::getenv("USER_AGENT");
    if (user_agent == nullptr || *user_agent == '\0') {
        return fail(Exit::config, "set USER_AGENT in your shell before sending a question");
    }
    if (!valid_key_text(key.view())) {
        return fail(Exit::config, "a valid Z.AI API key is required");
    }
    using Easy = std::unique_ptr<CURL, decltype(&curl_easy_cleanup)>;
    Easy curl{curl_easy_init(), curl_easy_cleanup};
    if (!curl) {
        return fail(Exit::api, "could not initialize libcurl");
    }
    using Headers = std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)>;
    Headers headers{nullptr, curl_slist_free_all};
    for (const char* value :
         {"Content-Type: application/json", "Accept: text/event-stream", "Expect:"}) {
        auto* next = curl_slist_append(headers.get(), value);
        if (next == nullptr) {
            return fail(Exit::api, "could not allocate request headers");
        }
        headers.release();
        headers.reset(next);
    }
    Transfer transfer{curl.get(), stream, on_text, SseParser{}, {}, {}};
    const std::string url_string(url);
    const std::array options{
        curl_easy_setopt(curl.get(), CURLOPT_URL, url_string.c_str()),
        curl_easy_setopt(curl.get(), CURLOPT_HTTPHEADER, headers.get()),
        curl_easy_setopt(curl.get(), CURLOPT_HTTPAUTH, CURLAUTH_BEARER),
        curl_easy_setopt(curl.get(), CURLOPT_XOAUTH2_BEARER, key.view().data()),
        curl_easy_setopt(curl.get(), CURLOPT_USERAGENT, user_agent),
        curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDSIZE_LARGE,
                         static_cast<curl_off_t>(body.size())),
        curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDS, body.data()),
        curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, receive),
        curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &transfer),
        curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT, 30L),
        curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, 3600L),
        curl_easy_setopt(curl.get(), CURLOPT_NOPROGRESS, 0L),
        curl_easy_setopt(curl.get(), CURLOPT_XFERINFOFUNCTION, check_interrupt),
        curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L)};
    if (std::ranges::any_of(options, [](CURLcode result) { return result != CURLE_OK; })) {
        return fail(Exit::api, "could not configure the HTTP request");
    }
    if (interrupt_requested())
        return fail(Exit::interrupted, "interrupted before transmission");
    const auto result = curl_easy_perform(curl.get());
    if (interrupt_requested())
        return fail(Exit::interrupted, "interrupted");
    if (transfer.error) {
        return std::unexpected(*transfer.error);
    }
    if (result != CURLE_OK) {
        return fail(stream.outcome().text.empty() ? Exit::api : Exit::incomplete,
                    curl_easy_strerror(result));
    }
    long status = 0;
    curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status);
    if (status != 200 || !transfer.error_body.empty()) {
        StreamOutcome error;
        parse_error_body(transfer.error_body, error);
        return fail(Exit::api, "HTTP " + std::to_string(status) + " (" +
                                   error.error_code.value_or("unexpected response") + ")");
    }
    const auto& outcome = stream.outcome();
    if (outcome.error_type) {
        return fail(Exit::api,
                    "Z.AI stream error (" + outcome.error_code.value_or("unknown") + ")");
    }
    if (!stream_complete(outcome)) {
        return fail(Exit::incomplete, "incomplete answer (" +
                                          outcome.finish_reason.value_or("stream ended early") +
                                          ")");
    }
    return {};
}

} // namespace zaicli
