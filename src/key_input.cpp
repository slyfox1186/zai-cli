#include "credentials.hpp"
#include "fsutil.hpp"
#include <cstdio>
#include <termios.h>
#include <unistd.h>
namespace zaicli {
namespace {
constexpr std::size_t max_key_input_bytes = 4096;
constexpr std::string_view blank_chars = " \t\r\n";
void trim_in_place(std::string& text) {
    const std::size_t last = text.find_last_not_of(blank_chars);
    if (last == std::string::npos) {
        text.clear();
        return;
    }
    text.erase(last + 1);
    text.erase(0, text.find_first_not_of(blank_chars));
}

// Clears ECHO for the life of the guard so a pasted key never appears on screen; TCSAFLUSH
// also discards anything typed before the prompt.
class HiddenTerminal {
public:
    explicit HiddenTerminal(int descriptor) : descriptor_(descriptor) {
        if (::tcgetattr(descriptor_, &saved_) != 0) {
            return;
        }
        termios hidden = saved_;
        hidden.c_lflag &= ~static_cast<tcflag_t>(ECHO);
        active_ = ::tcsetattr(descriptor_, TCSAFLUSH, &hidden) == 0;
    }
    HiddenTerminal(HiddenTerminal&&) = delete;
    HiddenTerminal& operator=(HiddenTerminal&&) = delete;
    HiddenTerminal(const HiddenTerminal&) = delete;
    HiddenTerminal& operator=(const HiddenTerminal&) = delete;
    ~HiddenTerminal() {
        if (active_) {
            ::tcsetattr(descriptor_, TCSAFLUSH, &saved_);
        }
    }
    [[nodiscard]] bool active() const { return active_; }

private:
    int descriptor_;
    termios saved_{};
    bool active_ = false;
};

enum class ReadUntil : std::uint8_t {
    newline,
    end_of_input,
};

Result<void> read_bounded(std::string& text, ReadUntil until) {
    auto input = read_input(max_key_input_bytes, until == ReadUntil::newline);
    if (!input) {
        return std::unexpected(input.error());
    }
    text.swap(*input);
    cleanse(*input);
    return {};
}

// Echo goes off before the prompt appears, so a key pasted the moment the prompt shows is
// never echoed.
Result<void> read_hidden_line(std::string& text) {
    const HiddenTerminal hidden(STDIN_FILENO);
    if (!hidden.active()) {
        return fail(Exit::config, "cannot turn off terminal echo; pipe the key on standard input "
                                  "instead");
    }
    if (std::fputs("Paste the Z.AI standard API key (input hidden): ", stderr) < 0) {
        return fail(Exit::config, "cannot write the key prompt");
    }
    const auto read = read_bounded(text, ReadUntil::newline);
    std::fputs("\n", stderr);
    if (!read) {
        return std::unexpected(read.error());
    }
    return {};
}

} // namespace
Result<SecretString> read_key() {
    std::string text;
    const auto read = ::isatty(STDIN_FILENO) == 1 ? read_hidden_line(text)
                                                  : read_bounded(text, ReadUntil::end_of_input);
    if (!read) {
        cleanse(text);
        return std::unexpected(read.error());
    }
    trim_in_place(text);
    if (text.empty()) {
        cleanse(text);
        return fail(Exit::usage, "no key was given");
    }
    if (!valid_key_text(text)) {
        cleanse(text);
        return fail(Exit::usage, "the key contains spaces or control characters");
    }
    // read_bounded reserved a heap buffer, so the move hands that buffer to SecretString and
    // leaves no second copy behind.
    return SecretString(std::move(text));
}

} // namespace zaicli
