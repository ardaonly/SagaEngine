// SPDX-License-Identifier: MPL-2.0
/// @file CrashHandler.cpp
/// @brief Async-signal-safe crash dump writer.
///
/// Implementation notes:
///   - On POSIX, record the interrupted PC without invoking an unwinder.
///     Only bounded writes and async-signal-safe operations run there.
///   - The config is captured into static storage at Install time so
///     the handler does not have to chase a pointer that might be
///     freed before the crash.
///   - On Windows we install `SetUnhandledExceptionFilter`; the POSIX
///     path uses `sigaction` with `SA_SIGINFO | SA_RESETHAND` so the
///     default disposition is restored automatically, which covers
///     our re-raise-on-return semantics.

#include "SagaEngine/Core/Log/CrashHandler.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <ctime>

#if defined(_WIN32)
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
    #include <dbghelp.h>
    #include <csignal>
    #include <cstdio>
    #include <cstdlib>
    #include <cwchar>
#else
    #include <csignal>
    #include <fcntl.h>
    #include <unistd.h>
    #include <cerrno>
    #include <memory>
    #include <new>
    #include <pthread.h>
    #if defined(__APPLE__)
        #include <sys/ucontext.h>
    #else
        #include <ucontext.h>
    #endif
#endif

namespace SagaEngine::Core::Log {

// ─── Global probe ───────────────────────────────────────────────────────────

FrameTagProbe g_frameTagProbe;

namespace {

// ─── Static state ───────────────────────────────────────────────────────────

/// Whole config copied into BSS so the handler sees a stable pointer
/// even if the caller's config object was a temporary.  Using inline
/// statics keeps the allocation lifetime tied to the translation unit
/// without a named file-scope object.
struct ResolvedConfig
{
    char dumpDirectory[256]{};
    char fileStem[64]{};
    char logFile[512]{};
    bool reRaiseAfterDump = true;
    std::uint32_t maxDumpBytes = 8 * 1024;
};

ResolvedConfig               g_config{};
#if defined(_WIN32)
wchar_t                      g_dumpDirectoryWide[1024]{};
wchar_t                      g_fileStemWide[64]{};
LPTOP_LEVEL_EXCEPTION_FILTER g_previousFilter = nullptr;
#endif
std::atomic<bool>            g_installed{false};
std::atomic<bool>            g_alreadyHandling{false};

/// Async-signal-safe copy of a C string up to `destSize - 1` bytes,
/// guaranteed NUL-terminated.  `strncpy` is close but the trailing NUL
/// behaviour is subtle on overflow, and some POSIX variants warn on it.
void SafeCopyString(char* dest, std::size_t destSize, const char* src) noexcept
{
    if (destSize == 0)
        return;
    std::size_t i = 0;
    for (; i + 1 < destSize && src != nullptr && src[i] != '\0'; ++i)
        dest[i] = src[i];
    dest[i] = '\0';
}

/// Formats an unsigned integer in base 10 into `out`.  Returns the
/// number of bytes written, never more than `outSize`.  Hand-rolled
/// because `snprintf` is explicitly NOT on the POSIX async-signal-safe
/// list, and we need this to compose the filename inside the handler.
std::size_t WriteUint(char* out, std::size_t outSize, std::uint64_t value) noexcept
{
    char scratch[24];
    std::size_t len = 0;
    do
    {
        scratch[len++] = static_cast<char>('0' + (value % 10));
        value /= 10;
    } while (value != 0 && len < sizeof(scratch));

    const std::size_t writeLen = (len <= outSize) ? len : outSize;
    for (std::size_t i = 0; i < writeLen; ++i)
        out[i] = scratch[len - 1 - i];
    return writeLen;
}

/// Append a literal to the end of a buffer.  Returns the new length.
/// Silently truncates on overflow — at the point we are running this,
/// losing the last few bytes of the dump is much better than aborting.
std::size_t AppendLiteral(char* buf, std::size_t bufSize, std::size_t len, const char* text) noexcept
{
    while (*text != '\0' && len + 1 < bufSize)
        buf[len++] = *text++;
    buf[len] = '\0';
    return len;
}


#if defined(_WIN32)

/// Composes `<dir>\\<stem>.<pid>.<epochSecs><extension>` into `out`.
/// Uses only the stack: the heap may be what broke.
void ComposeWindowsDumpPath(wchar_t* out, std::size_t outSize, unsigned long long epochSeconds,
                            const wchar_t* extension) noexcept
{
    std::swprintf(out, outSize, L"%ls\\%ls.%lu.%llu%ls", g_dumpDirectoryWide, g_fileStemWide,
                  static_cast<unsigned long>(::GetCurrentProcessId()), epochSeconds, extension);
}

unsigned long long CurrentEpochSeconds() noexcept
{
    FILETIME now{};
    ::GetSystemTimeAsFileTime(&now);
    ULARGE_INTEGER ticks{};
    ticks.LowPart = now.dwLowDateTime;
    ticks.HighPart = now.dwHighDateTime;
    // FILETIME counts 100 ns steps since 1601-01-01.
    return (ticks.QuadPart - 116444736000000000ULL) / 10000000ULL;
}

/// Text of the stack walk. Static so a crash on a nearly full stack
/// does not need another 16 KiB of it.
char g_stackText[16384];
alignas(SYMBOL_INFO) char g_symbolStorage[sizeof(SYMBOL_INFO) + 512];

/// Name of the module that holds `address` (file name only, UTF-8) and
/// its load address.
DWORD64 ModuleOf(DWORD64 address, char* name, std::size_t nameSize) noexcept
{
    SafeCopyString(name, nameSize, "?");
    HMODULE module = nullptr;
    if (!::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                  GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                              reinterpret_cast<LPCWSTR>(address), &module))
        return 0;
    wchar_t path[MAX_PATH]{};
    const DWORD length = ::GetModuleFileNameW(module, path, MAX_PATH);
    if (length > 0)
    {
        const wchar_t* file = path;
        for (const wchar_t* at = path; *at != L'\0'; ++at)
            if (*at == L'\\' || *at == L'/') file = at + 1;
        if (::WideCharToMultiByte(CP_UTF8, 0, file, -1, name, static_cast<int>(nameSize),
                                  nullptr, nullptr) == 0)
            SafeCopyString(name, nameSize, "?");
    }
    return reinterpret_cast<DWORD64>(module);
}

/// Walks the crashing thread's stack from `source` and returns the text,
/// one frame per line: module+offset, then the function and source line
/// when Saga's .pdb files are next to the program or where it was built.
/// Module+offset alone is enough to find the line later with the .pdb.
int DescribeWindowsStack(const CONTEXT* source, DWORD exceptionCode) noexcept
{
    int length = 0;
    const auto append = [&length](const char* format, auto... values) noexcept {
        if (length < 0 || length >= static_cast<int>(sizeof(g_stackText))) return;
        const int added = std::snprintf(g_stackText + length,
                                        sizeof(g_stackText) - static_cast<std::size_t>(length),
                                        format, values...);
        if (added > 0)
            length = std::min(length + added, static_cast<int>(sizeof(g_stackText)) - 1);
    };
    append("%s", "stack:\r\n");
    // A stack overflow leaves no room to walk; the minidump still has it.
    if (source == nullptr || exceptionCode == EXCEPTION_STACK_OVERFLOW)
    {
        append("%s", "  (not walked; see the .dmp file)\r\n");
        return length;
    }

    const HANDLE process = ::GetCurrentProcess();
    const HANDLE thread = ::GetCurrentThread();
    ::SymSetOptions(SYMOPT_DEFERRED_LOADS | SYMOPT_UNDNAME | SYMOPT_LOAD_LINES |
                    SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_NO_PROMPTS);
    // Fails harmlessly when a profiler already initialised DbgHelp.
    (void)::SymInitialize(process, nullptr, TRUE);
    (void)::SymRefreshModuleList(process);

    CONTEXT context = *source; // StackWalk64 changes it as it goes.
    STACKFRAME64 frame{};
    DWORD machine = 0;
#if defined(_M_X64) || defined(__x86_64__)
    machine = IMAGE_FILE_MACHINE_AMD64;
    frame.AddrPC.Offset = context.Rip;
    frame.AddrStack.Offset = context.Rsp;
    frame.AddrFrame.Offset = context.Rbp;
#elif defined(_M_ARM64) || defined(__aarch64__)
    machine = IMAGE_FILE_MACHINE_ARM64;
    frame.AddrPC.Offset = context.Pc;
    frame.AddrStack.Offset = context.Sp;
    frame.AddrFrame.Offset = context.Fp;
#else
    append("%s", "  (not walked on this processor)\r\n");
    return length;
#endif
    frame.AddrPC.Mode = AddrModeFlat;
    frame.AddrStack.Mode = AddrModeFlat;
    frame.AddrFrame.Mode = AddrModeFlat;

    for (int index = 0; index < 64; ++index)
    {
        if (!::StackWalk64(machine, process, thread, &frame, &context, nullptr,
                           ::SymFunctionTableAccess64, ::SymGetModuleBase64, nullptr))
            break;
        const DWORD64 pc = frame.AddrPC.Offset;
        if (pc == 0) break;

        char module[160];
        const DWORD64 base = ModuleOf(pc, module, sizeof(module));
        append("  #%02d %s+0x%llx", index, module,
               static_cast<unsigned long long>(base != 0 ? pc - base : pc));

        auto* symbol = reinterpret_cast<SYMBOL_INFO*>(g_symbolStorage);
        std::memset(g_symbolStorage, 0, sizeof(g_symbolStorage));
        symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
        symbol->MaxNameLen = 511;
        DWORD64 symbolOffset = 0;
        if (::SymFromAddr(process, pc, &symbolOffset, symbol))
            append(" %s+0x%llx", symbol->Name, static_cast<unsigned long long>(symbolOffset));

        IMAGEHLP_LINE64 line{};
        line.SizeOfStruct = sizeof(line);
        DWORD lineOffset = 0;
        if (::SymGetLineFromAddr64(process, pc, &lineOffset, &line) && line.FileName != nullptr)
            append(" (%s:%lu)", line.FileName, static_cast<unsigned long>(line.LineNumber));
        append("%s", "\r\n");
    }
    return length;
}

/// Writes the text summary and a minidump for `info`. Runs once per process.
void WriteWindowsCrash(EXCEPTION_POINTERS* info, const char* reason) noexcept
{
    bool expected = false;
    if (!g_alreadyHandling.compare_exchange_strong(expected, true, std::memory_order_acq_rel))
        return;

    const unsigned long long epochSeconds = CurrentEpochSeconds();
    const EXCEPTION_RECORD* record = info != nullptr ? info->ExceptionRecord : nullptr;

    char text[2048];
    const char* subsystem = g_frameTagProbe.CurrentSubsystem();
    const int textLength = std::snprintf(
        text, sizeof(text),
        "=== SagaEngine crash dump ===\r\n"
        "reason=%s\r\n"
        "exception=0x%08lX\r\n"
        "address=0x%p\r\n"
        "thread=%lu\r\n"
        "tick=%llu\r\n"
        "subsystem=%s\r\n"
        "log=%s\r\n",
        reason,
        record != nullptr ? static_cast<unsigned long>(record->ExceptionCode) : 0UL,
        record != nullptr ? record->ExceptionAddress : nullptr,
        static_cast<unsigned long>(::GetCurrentThreadId()),
        static_cast<unsigned long long>(g_frameTagProbe.CurrentTick()),
        subsystem != nullptr ? subsystem : "none",
        g_config.logFile[0] != '\0' ? g_config.logFile : "none");

    wchar_t path[1200];
    ComposeWindowsDumpPath(path, sizeof(path) / sizeof(path[0]), epochSeconds, L".dmp");
    HANDLE dump = ::CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (dump != INVALID_HANDLE_VALUE)
    {
        MINIDUMP_EXCEPTION_INFORMATION exceptionInfo{};
        exceptionInfo.ThreadId = ::GetCurrentThreadId();
        exceptionInfo.ExceptionPointers = info;
        exceptionInfo.ClientPointers = FALSE;
        const auto dumpType = static_cast<MINIDUMP_TYPE>(
            MiniDumpWithIndirectlyReferencedMemory | MiniDumpScanMemory | MiniDumpWithThreadInfo);
        ::MiniDumpWriteDump(::GetCurrentProcess(), ::GetCurrentProcessId(), dump, dumpType,
                            info != nullptr ? &exceptionInfo : nullptr, nullptr, nullptr);
        ::CloseHandle(dump);
    }

    // The text file is written last: its presence tells the next launch
    // that a report is on disk. The summary goes in before the stack walk,
    // so a walk that fails still leaves the summary behind.
    ComposeWindowsDumpPath(path, sizeof(path) / sizeof(path[0]), epochSeconds, L".txt");
    HANDLE summary = ::CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
    if (summary != INVALID_HANDLE_VALUE)
    {
        DWORD written = 0;
        const auto limit = static_cast<DWORD>(g_config.maxDumpBytes);
        if (textLength > 0)
        {
            const auto count = static_cast<DWORD>(std::min(textLength, static_cast<int>(sizeof(text)) - 1));
            ::WriteFile(summary, text, std::min(count, limit), &written, nullptr);
        }
        ::FlushFileBuffers(summary);
        const int stackLength = DescribeWindowsStack(
            info != nullptr ? info->ContextRecord : nullptr,
            record != nullptr ? record->ExceptionCode : 0);
        if (stackLength > 0 && written < limit)
        {
            const auto count = std::min(static_cast<DWORD>(stackLength), limit - written);
            ::WriteFile(summary, g_stackText, count, &written, nullptr);
        }
        ::CloseHandle(summary);
    }
}

LONG WINAPI HandleWindowsException(EXCEPTION_POINTERS* info)
{
    WriteWindowsCrash(info, "unhandled exception");
    if (!g_config.reRaiseAfterDump)
        return EXCEPTION_EXECUTE_HANDLER;
    return g_previousFilter != nullptr ? g_previousFilter(info) : EXCEPTION_CONTINUE_SEARCH;
}

/// abort(), std::terminate and qFatal end here; they never reach the
/// unhandled exception filter, so capture the current context by hand.
void HandleWindowsAbort(int /*signal*/)
{
    CONTEXT context{};
    ::RtlCaptureContext(&context);
    EXCEPTION_RECORD record{};
    record.ExceptionCode = 0xE0000ABBUL; // Saga: abort
#if defined(_M_X64)
    record.ExceptionAddress = reinterpret_cast<void*>(context.Rip);
#elif defined(_M_ARM64)
    record.ExceptionAddress = reinterpret_cast<void*>(context.Pc);
#endif
    EXCEPTION_POINTERS pointers{&record, &context};
    WriteWindowsCrash(&pointers, "abort");
    if (g_config.reRaiseAfterDump)
    {
        std::signal(SIGABRT, SIG_DFL);
        ::TerminateProcess(::GetCurrentProcess(), 3);
    }
}

void HandleWindowsPureCall()
{
    std::abort();
}

void HandleWindowsInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned int,
                                   uintptr_t)
{
    std::abort();
}

#endif // _WIN32

#if !defined(_WIN32)

constexpr int crashSignals[] = { SIGSEGV, SIGILL, SIGFPE, SIGABRT, SIGBUS };
constexpr std::size_t signalCount = sizeof(crashSignals) / sizeof(crashSignals[0]);
struct sigaction previousActions[signalCount]{};
static_assert(std::atomic<bool>::is_always_lock_free);

// sigaltstack is thread-local. Respect stacks provided by a host or sanitizer.
thread_local std::unique_ptr<unsigned char[]> crashStack;

bool PrepareCrashStack()
{
    stack_t current{};
    if (::sigaltstack(nullptr, &current) != 0) return false;
    if ((current.ss_flags & SS_DISABLE) == 0) return true;
    stack_t stack{};
    stack.ss_size = 64 * 1024;
    crashStack.reset(new (std::nothrow) unsigned char[stack.ss_size]);
    if (!crashStack) return false;
    stack.ss_sp = crashStack.get();
    if (::sigaltstack(&stack, nullptr) == 0) return true;
    crashStack.reset();
    return false;
}

void ReleaseCrashStack()
{
    if (!crashStack) return;
    stack_t current{};
    if (::sigaltstack(nullptr, &current) != 0) return;
    if (current.ss_sp == crashStack.get())
    {
        stack_t disabled{};
        disabled.ss_flags = SS_DISABLE;
        if (::sigaltstack(&disabled, nullptr) != 0) return;
    }
    crashStack.reset();
}

std::uintptr_t InterruptedPc(void* context) noexcept
{
    if (!context) return 0;
#if defined(__linux__) && defined(__x86_64__) && defined(REG_RIP)
    return static_cast<std::uintptr_t>(static_cast<ucontext_t*>(context)->uc_mcontext.gregs[REG_RIP]);
#elif defined(__linux__) && defined(__aarch64__)
    return static_cast<ucontext_t*>(context)->uc_mcontext.pc;
#elif defined(__APPLE__) && defined(__x86_64__)
    return static_cast<ucontext_t*>(context)->uc_mcontext->__ss.__rip;
#elif defined(__APPLE__) && defined(__aarch64__)
    return static_cast<ucontext_t*>(context)->uc_mcontext->__ss.__pc;
#else
    return 0;
#endif
}

/// Synchronous, async-signal-safe crash handler.  Runs in the context
/// of the crashing thread; it MUST return or re-raise so the kernel
/// can continue the termination sequence.
[[noreturn]] void HandlePosixCrash(int signo, siginfo_t* info, void* context)
{
    // Re-entrancy guard: a crash inside the handler is pathological.
    // Abort immediately so we don't corrupt any half-written dump.
    bool expected = false;
    if (!g_alreadyHandling.compare_exchange_strong(
            expected, true, std::memory_order_acq_rel))
    {
        _exit(128 + signo);
    }

    // The one-shot guard also gives this thread exclusive use of the buffer.
    static char buf[8192];
    std::size_t len = 0;

    len = AppendLiteral(buf, sizeof(buf), len, "=== SagaEngine crash dump ===\n");
    len = AppendLiteral(buf, sizeof(buf), len, "signal=");
    len += WriteUint(buf + len, sizeof(buf) - len, static_cast<std::uint64_t>(signo));
    len = AppendLiteral(buf, sizeof(buf), len, " code=");
    len += WriteUint(buf + len, sizeof(buf) - len,
                     static_cast<std::uint64_t>(info != nullptr ? info->si_code : 0));
    len = AppendLiteral(buf, sizeof(buf), len, "\n");

    // Publish the tick counter.  Relaxed ordering is fine — the probe
    // is a hint, not a consistency point.
    len = AppendLiteral(buf, sizeof(buf), len, "tick=");
    len += WriteUint(buf + len, sizeof(buf) - len, g_frameTagProbe.CurrentTick());
    len = AppendLiteral(buf, sizeof(buf), len, "\n");

    const char* sub = g_frameTagProbe.CurrentSubsystem();
    if (sub != nullptr)
    {
        len = AppendLiteral(buf, sizeof(buf), len, "subsystem=");
        len = AppendLiteral(buf, sizeof(buf), len, sub);
        len = AppendLiteral(buf, sizeof(buf), len, "\n");
    }

    if (g_config.logFile[0] != '\0')
    {
        len = AppendLiteral(buf, sizeof(buf), len, "log=");
        len = AppendLiteral(buf, sizeof(buf), len, g_config.logFile);
        len = AppendLiteral(buf, sizeof(buf), len, "\n");
    }

    const auto pc = InterruptedPc(context);
    if (pc != 0)
    {
        len = AppendLiteral(buf, sizeof(buf), len, "stack:\n  #00 pc=0x");
        for (std::size_t digit = sizeof(pc) * 2; digit && len + 1 < sizeof(buf); --digit)
            buf[len++] = "0123456789abcdef"[(pc >> ((digit - 1) * 4)) & 15];
        len = AppendLiteral(buf, sizeof(buf), len, "\n");
    }
    if (len > g_config.maxDumpBytes) len = g_config.maxDumpBytes;

    // Compose the dump file path in a second static buffer.  Opening
    // the file is the one syscall sequence we cannot elide, and it is
    // on the POSIX async-signal-safe list.
    char path[512];
    std::size_t pathLen = 0;
    pathLen = AppendLiteral(path, sizeof(path), pathLen, g_config.dumpDirectory);
    pathLen = AppendLiteral(path, sizeof(path), pathLen, "/");
    pathLen = AppendLiteral(path, sizeof(path), pathLen, g_config.fileStem);
    pathLen = AppendLiteral(path, sizeof(path), pathLen, ".");
    pathLen += WriteUint(path + pathLen, sizeof(path) - pathLen,
                         static_cast<std::uint64_t>(::getpid()));
    pathLen = AppendLiteral(path, sizeof(path), pathLen, ".");
    pathLen += WriteUint(path + pathLen, sizeof(path) - pathLen,
                         static_cast<std::uint64_t>(::time(nullptr)));
    pathLen = AppendLiteral(path, sizeof(path), pathLen, ".txt");

    const int fd = ::open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd >= 0)
    {
        ssize_t written = 0;
        while (written < static_cast<ssize_t>(len))
        {
            const ssize_t n = ::write(fd, buf + written, len - written);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0)
                break;
            written += n;
        }
        ::close(fd);
    }

    // Re-raise so the kernel still sees the signal.  `SA_RESETHAND`
    // set in Install means the default action is already restored, so
    // raising again will produce a core dump and the expected exit
    // status observed by the parent init.
    if (g_config.reRaiseAfterDump)
    {
        sigset_t unblock;
        sigemptyset(&unblock);
        sigaddset(&unblock, signo);
        if (::pthread_sigmask(SIG_UNBLOCK, &unblock, nullptr) == 0)
            ::raise(signo);
    }
    _exit(128 + signo);
}

#endif // !_WIN32

} // namespace

// ─── Install ────────────────────────────────────────────────────────────────

bool InstallCrashHandler(const CrashHandlerConfig& config)
{
    // Copy the config into static storage BEFORE wiring the signal
    // handler.  Otherwise a crash between these two lines would read
    // a zero-initialised config and produce an unreadable dump.
    SafeCopyString(g_config.dumpDirectory,
                   sizeof(g_config.dumpDirectory),
                   config.dumpDirectory.c_str());
    SafeCopyString(g_config.fileStem,
                   sizeof(g_config.fileStem),
                   config.fileStem.c_str());
    SafeCopyString(g_config.logFile,
                   sizeof(g_config.logFile),
                   config.logFile.c_str());
    g_config.reRaiseAfterDump = config.reRaiseAfterDump;
    g_config.maxDumpBytes     = config.maxDumpBytes;

#if defined(_WIN32)
    // Paths are converted to UTF-16 here, outside the handler, so a
    // user folder with non-ASCII characters still receives the dump.
    if (::MultiByteToWideChar(CP_UTF8, 0, config.dumpDirectory.c_str(), -1, g_dumpDirectoryWide,
                              static_cast<int>(sizeof(g_dumpDirectoryWide) / sizeof(wchar_t))) == 0)
        return false;
    if (::MultiByteToWideChar(CP_UTF8, 0, config.fileStem.c_str(), -1, g_fileStemWide,
                              static_cast<int>(sizeof(g_fileStemWide) / sizeof(wchar_t))) == 0)
        return false;

    g_previousFilter = ::SetUnhandledExceptionFilter(&HandleWindowsException);
    std::signal(SIGABRT, &HandleWindowsAbort);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _set_purecall_handler(&HandleWindowsPureCall);
    _set_invalid_parameter_handler(&HandleWindowsInvalidParameter);
    g_installed.store(true, std::memory_order_release);
    return true;
#else
    if (g_installed.load(std::memory_order_acquire)) return true;
    if (!PrepareCrashStack()) return false;
    struct sigaction action{};
    action.sa_sigaction = &HandlePosixCrash;
    action.sa_flags     = SA_SIGINFO | SA_RESETHAND | SA_ONSTACK;
    sigemptyset(&action.sa_mask);

    for (std::size_t i = 0; i < signalCount; ++i)
    {
        if (::sigaction(crashSignals[i], &action, &previousActions[i]) == 0) continue;
        while (i > 0)
        {
            --i;
            ::sigaction(crashSignals[i], &previousActions[i], nullptr);
        }
        ReleaseCrashStack();
        return false;
    }

    g_installed.store(true, std::memory_order_release);
    return true;
#endif
}

// ─── Uninstall ──────────────────────────────────────────────────────────────

void UninstallCrashHandler()
{
#if defined(_WIN32)
    if (g_installed.load(std::memory_order_acquire))
    {
        ::SetUnhandledExceptionFilter(g_previousFilter);
        std::signal(SIGABRT, SIG_DFL);
        _set_purecall_handler(nullptr);
        _set_invalid_parameter_handler(nullptr);
        g_previousFilter = nullptr;
    }
    g_alreadyHandling.store(false, std::memory_order_release);
    g_installed.store(false, std::memory_order_release);
#else
    if (!g_installed.exchange(false, std::memory_order_acq_rel)) return;
    for (std::size_t i = 0; i < signalCount; ++i)
        ::sigaction(crashSignals[i], &previousActions[i], nullptr);
    ReleaseCrashStack();
    g_alreadyHandling.store(false, std::memory_order_release);
#endif
}

// ─── State query ────────────────────────────────────────────────────────────

bool IsCrashHandlerInstalled() noexcept
{
    return g_installed.load(std::memory_order_acquire);
}

} // namespace SagaEngine::Core::Log
