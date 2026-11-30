#ifndef ZAICLI_CREDENTIALS_HPP
#define ZAICLI_CREDENTIALS_HPP

#include "common.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace zaicli {

// Owns plaintext key material and clears it (OPENSSL_cleanse) whenever it is released, so no
// key outlives its use in freed heap memory. Not copyable; clone() makes an explicit copy.
class SecretString {
public:
    SecretString() = default;
    explicit SecretString(std::string value);
    SecretString(const SecretString&) = delete;
    SecretString& operator=(const SecretString&) = delete;
    SecretString(SecretString&& other) noexcept;
    SecretString& operator=(SecretString&& other) noexcept;
    ~SecretString();

    [[nodiscard]] std::string_view view() const { return value_; }
    [[nodiscard]] bool empty() const { return value_.empty(); }
    [[nodiscard]] SecretString clone() const;

private:
    std::string value_;
};

// Overwrites the bytes of a std::string that held key material, then empties it.
void cleanse(std::string& text);

// A key goes into an Authorization header, so it must be printable ASCII with no spaces: a CR,
// LF or NUL would split or cut the header.
[[nodiscard]] bool valid_key_text(std::string_view text);

inline constexpr std::chrono::seconds default_creds_timeout{30};

// The program used for encryption: systemd-creds, or a fake in test builds.
struct CredsTool {
    std::filesystem::path program;
    std::chrono::seconds timeout{default_creds_timeout};
};

// Finds `systemd-creds` on PATH and returns its absolute path.
// Exit::config when no usable program exists.
Result<CredsTool> find_creds_tool();

Result<bool> key_stored(const std::filesystem::path& state_dir);

// Reads and decrypts the stored key. Exit::config when none is stored (the message names
// `zai-cli login` or `auth set`), when the file fails check_private_file, or when
// decryption fails.
Result<SecretString> load_key(const CredsTool& tool, const std::filesystem::path& state_dir);

struct StoreOutcome {
    // False when the new file was renamed into place but the directory fsync failed: the key
    // is stored and in use, but its survival across a power loss is unconfirmed.
    bool durable = true;
};

Result<StoreOutcome> store_key(const CredsTool& tool, const std::filesystem::path& state_dir,
                               const SecretString& key, bool replace);

Result<SecretString> active_key(const std::filesystem::path& state_dir);
Result<SecretString> read_key();
Result<bool> remove_key(const std::filesystem::path& state_dir);

} // namespace zaicli

#endif // ZAICLI_CREDENTIALS_HPP
