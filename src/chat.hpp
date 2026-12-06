#pragma once

#include "common.hpp"
#include "sse.hpp"

#include <functional>
#include <span>

namespace zaicli {

class SecretString;

inline constexpr std::string_view chat_url = "https://api.z.ai/api/paas/v4/chat/completions";

struct ChatOptions {
    std::string effort;
    std::optional<long long> max_tokens;
    std::optional<double> temperature, top_p;
    bool no_sample = false;
    bool json_output = false;
};

Result<void> prepare_user_agent();
Result<std::string> chat_body(std::string_view model, std::span<const Message> messages,
                              const ChatOptions& options);

// The caller owns the outcome so partial answers and usage survive a transfer error.
Result<void> post_chat(std::string_view url, const SecretString& key, std::string_view body,
                       ChatStream& stream, const std::function<void(std::string_view)>& on_text);

} // namespace zaicli
