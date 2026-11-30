#include "signals.hpp"
#include "posix.hpp"
#include <atomic>
#include <signal.h>
namespace zaicli {
namespace {
std::atomic<bool>& interrupt_flag() noexcept {
    static constinit std::atomic<bool> flag{false};
    return flag;
}
static_assert(std::atomic<bool>::is_always_lock_free, "signal handlers need a lock-free flag");

void on_terminate_signal(int /*signal*/) {
    interrupt_flag().store(true);
}

} // namespace
void install_signal_handlers() {
    struct sigaction ignore_action{};
    ignore_action.sa_handler = SIG_IGN;
    sigemptyset(&ignore_action.sa_mask);
    sigaction(SIGPIPE, &ignore_action, nullptr);
    // A write past RLIMIT_FSIZE then fails with EFBIG, which the save paths report as exit 9,
    // instead of killing a call that may already be billed.
    sigaction(SIGXFSZ, &ignore_action, nullptr);

    struct sigaction stop_action{};
    stop_action.sa_handler = on_terminate_signal;
    sigemptyset(&stop_action.sa_mask);
    for (const int signal_number : {SIGINT, SIGTERM, SIGHUP}) {
        sigaction(signal_number, &stop_action, nullptr);
    }
    // A group parent starts its members with these blocked, so one that arrives before the
    // handlers exist stays pending and is handled here instead of killing the process.
    const auto stop_signals = posix::stop_signals();
    pthread_sigmask(SIG_UNBLOCK, &stop_signals, nullptr);
}

bool interrupt_requested() {
    return interrupt_flag().load();
}

} // namespace zaicli
