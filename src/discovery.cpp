#include "catalog.hpp"
#include "chat.hpp"
#include "credentials.hpp"
#include "fsutil.hpp"
#include "session.hpp"
#include "signals.hpp"
#include <cstdlib>
#include <curl/curl.h>
#include <format>
#include <memory>
#include <nlohmann/json.hpp>
#include <set>

namespace zaicli {
namespace {
using json = nlohmann::json;
std::size_t collect(char* bytes, std::size_t size, std::size_t count, void* context) noexcept {
    auto& result = *static_cast<std::string*>(context);
    auto length = size * count;
    if (length > 8U * 1024 * 1024 - result.size())
        return 0;
    try {
        result.append(bytes, length);
        return length;
    } catch (...) {
        return 0;
    }
}

int cancel_refresh(void*, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    return interrupt_requested() ? 1 : 0;
}
} // namespace

Result<void> refresh_models(const std::filesystem::path& state, std::string_view endpoint) {
    auto key = active_key(state);
    if (!key)
        return std::unexpected(key.error());
    auto ua = prepare_user_agent();
    if (!ua)
        return ua;
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl{curl_easy_init(), curl_easy_cleanup};
    if (!curl)
        return fail(Exit::api, "could not initialize the catalog request");
    std::string body, url(endpoint);
    if (curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str()) != CURLE_OK ||
        curl_easy_setopt(curl.get(), CURLOPT_HTTPAUTH, CURLAUTH_BEARER) != CURLE_OK ||
        curl_easy_setopt(curl.get(), CURLOPT_XOAUTH2_BEARER, key->view().data()) != CURLE_OK ||
        curl_easy_setopt(curl.get(), CURLOPT_USERAGENT, std::getenv("USER_AGENT")) != CURLE_OK ||
        curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, 20L) != CURLE_OK ||
        curl_easy_setopt(curl.get(), CURLOPT_NOPROGRESS, 0L) != CURLE_OK ||
        curl_easy_setopt(curl.get(), CURLOPT_XFERINFOFUNCTION, cancel_refresh) != CURLE_OK ||
        curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, collect) != CURLE_OK ||
        curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &body) != CURLE_OK)
        return fail(Exit::api, "could not configure the model catalog request");
    const auto result = curl_easy_perform(curl.get());
    if (interrupt_requested())
        return fail(Exit::interrupted, "catalog refresh interrupted");
    if (result != CURLE_OK)
        return fail(Exit::api,
                    std::format("catalog refresh failed: {}", curl_easy_strerror(result)));
    long status = 0;
    curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status);
    if (status != 200)
        return fail(Exit::api, std::format("Z.AI model catalog returned HTTP {}", status));

    const auto doc = json::parse(body, nullptr, false);
    if (!doc.is_object() || !doc.contains("data") || !doc.at("data").is_array())
        return fail(Exit::api, "invalid response from the Z.AI models API");
    std::set<std::string> ids;
    for (const auto& row : doc.at("data")) {
        if (!row.is_object() || !row.contains("id") || !row.at("id").is_string())
            return fail(Exit::api, "missing model ID in the Z.AI catalog");
        const auto& id = row.at("id").get_ref<const std::string&>();
        if (!valid_session_name(id))
            return fail(Exit::api, "invalid model ID in the Z.AI catalog");
        ids.insert(id);
    }
    const auto saved =
        json{{"source", "models_api"}, {"checked", utc_now_iso()}, {"ids", ids}}.dump(2) + "\n";
    if (saved.size() > max_catalog_bytes)
        return fail(Exit::api, "model catalog exceeds cache size limit");
    return atomic_write(state / "catalog.json", saved);
}
} // namespace zaicli
