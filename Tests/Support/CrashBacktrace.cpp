// SPDX-License-Identifier: MPL-2.0
// Linked into every module test program. When a test crashes, ctest only
// reports SEGFAULT; this prints where it happened before the program dies,
// so a crash on a CI runner can be traced without reproducing it there.

#if defined(__linux__) && defined(__GLIBC__)

#include <csignal>
#include <initializer_list>
#include <execinfo.h>
#include <unistd.h>

namespace
{
void PrintBacktrace(int number)
{
    static constexpr char header[] = "\n*** Test program stopped by a signal. Backtrace:\n";
    (void)!write(STDERR_FILENO, header, sizeof(header) - 1);
    void* frames[128];
    const int count = backtrace(frames, 128);
    backtrace_symbols_fd(frames, count, STDERR_FILENO);
    // SA_RESETHAND restored the default action: end the way ctest expects.
    raise(number);
}

[[maybe_unused]] const bool kInstalled = []
{
    struct sigaction action{};
    action.sa_handler = PrintBacktrace;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESETHAND | SA_NODEFER;
    for (const int number : {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT})
        sigaction(number, &action, nullptr);
    return true;
}();
} // namespace

#endif
