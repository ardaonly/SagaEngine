// SPDX-License-Identifier: MPL-2.0
//
// A small mutation fuzzer for Saga's decoders, so they can be fuzzed with the
// GCC and MSVC builds Saga already has (libFuzzer needs Clang).
//
// Each fuzz target defines LLVMFuzzerTestOneInput, the libFuzzer entry point,
// so the same target can later be linked with -fsanitize=fuzzer unchanged.
//
// Usage:
//   <target> [corpus files or folders...]         replays them once (CTest)
//   <target> --seconds N [--seed S] [--crash-dir D] [corpus...]
//       mutates the corpus inputs for N seconds. A crash (sanitizer report,
//       segfault, abort) leaves the input that caused it in D, ready to be
//       replayed and added to the corpus as a regression test.

#include "SagaEngine/Core/Log/Log.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <string_view>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size);

namespace
{
namespace fs = std::filesystem;

std::vector<std::uint8_t> g_current;
std::string g_crashPath = "fuzz-crash.bin";

// Writes the input being run when the process dies. Only async-signal-safe
// calls: the buffer and path are prepared before each run.
void DumpCurrentInput()
{
    std::FILE* file = std::fopen(g_crashPath.c_str(), "wb");
    if (file == nullptr)
        return;
    if (!g_current.empty())
        std::fwrite(g_current.data(), 1, g_current.size(), file);
    std::fclose(file);
    std::fprintf(stderr, "\nfuzz: input that crashed written to %s (%zu bytes)\n",
                 g_crashPath.c_str(), g_current.size());
}

void OnSignal(int signal)
{
    DumpCurrentInput();
    std::signal(signal, SIG_DFL);
    std::raise(signal);
}

} // namespace

#if defined(__GNUC__)
// Sanitizers call this before they end the process; absent without them.
extern "C" void __sanitizer_set_death_callback(void (*callback)()) __attribute__((weak));
#endif

namespace
{
std::vector<std::uint8_t> ReadFile(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::vector<std::vector<std::uint8_t>> LoadCorpus(const std::vector<std::string>& paths)
{
    std::vector<std::vector<std::uint8_t>> corpus;
    for (const auto& path : paths)
    {
        if (fs::is_directory(path))
        {
            std::vector<fs::path> files;
            for (const auto& entry : fs::recursive_directory_iterator(path))
                if (entry.is_regular_file())
                    files.push_back(entry.path());
            std::sort(files.begin(), files.end());
            for (const auto& file : files)
                corpus.push_back(ReadFile(file));
        }
        else if (fs::is_regular_file(path))
        {
            corpus.push_back(ReadFile(path));
        }
        else
        {
            std::printf("fuzz: no corpus at %s yet; starting from the empty input\n", path.c_str());
        }
    }
    return corpus;
}

int Run(const std::vector<std::uint8_t>& input)
{
    g_current = input;
    return LLVMFuzzerTestOneInput(g_current.data(), g_current.size());
}

constexpr std::array<std::uint8_t, 8> kInteresting{0x00, 0x01, 0x7F, 0x80, 0xFF, 0xFE, 0x10, 0x40};

void Mutate(std::vector<std::uint8_t>& data,
            const std::vector<std::vector<std::uint8_t>>& corpus,
            std::mt19937_64& rng)
{
    auto pick = [&](std::size_t bound) {
        return static_cast<std::size_t>(rng() % std::max<std::size_t>(bound, 1));
    };
    const int steps = 1 + static_cast<int>(rng() % 4);
    for (int step = 0; step < steps; ++step)
    {
        switch (rng() % 8)
        {
        case 0: // flip a bit
            if (!data.empty())
                data[pick(data.size())] ^= static_cast<std::uint8_t>(1u << (rng() % 8));
            break;
        case 1: // set a byte to a boundary value
            if (!data.empty())
                data[pick(data.size())] = kInteresting[pick(kInteresting.size())];
            break;
        case 2: // random byte
            if (!data.empty())
                data[pick(data.size())] = static_cast<std::uint8_t>(rng());
            break;
        case 3: // insert bytes
        {
            const std::size_t at = pick(data.size() + 1);
            const std::size_t count = 1 + pick(8);
            for (std::size_t i = 0; i < count; ++i)
                data.insert(data.begin() + static_cast<std::ptrdiff_t>(at),
                            static_cast<std::uint8_t>(rng()));
            break;
        }
        case 4: // erase bytes
            if (!data.empty())
            {
                const std::size_t at = pick(data.size());
                const std::size_t count = std::min(data.size() - at, 1 + pick(8));
                data.erase(data.begin() + static_cast<std::ptrdiff_t>(at),
                           data.begin() + static_cast<std::ptrdiff_t>(at + count));
            }
            break;
        case 5: // overwrite a 32-bit field with a boundary value (sizes, counts)
            if (data.size() >= 4)
            {
                const std::size_t at = pick(data.size() - 3);
                const std::uint32_t values[] = {0u, 1u, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFFu,
                                                static_cast<std::uint32_t>(data.size())};
                const std::uint32_t value = values[pick(std::size(values))];
                std::memcpy(data.data() + at, &value, sizeof(value));
            }
            break;
        case 6: // duplicate a chunk
            if (!data.empty() && data.size() < 1 << 16)
            {
                const std::size_t at = pick(data.size());
                const std::size_t count = std::min(data.size() - at, 1 + pick(32));
                std::vector<std::uint8_t> chunk(data.begin() + static_cast<std::ptrdiff_t>(at),
                                                data.begin() + static_cast<std::ptrdiff_t>(at + count));
                data.insert(data.begin() + static_cast<std::ptrdiff_t>(pick(data.size() + 1)),
                            chunk.begin(), chunk.end());
            }
            break;
        default: // splice with another corpus input
            if (!corpus.empty())
            {
                const auto& other = corpus[pick(corpus.size())];
                if (!other.empty())
                {
                    const std::size_t cut = pick(data.size() + 1);
                    const std::size_t from = pick(other.size());
                    data.resize(cut);
                    data.insert(data.end(), other.begin() + static_cast<std::ptrdiff_t>(from), other.end());
                }
            }
            break;
        }
    }
    if (data.size() > (1u << 20))
        data.resize(1u << 20);
}

} // namespace

int main(int argc, char** argv)
{
    double seconds = 0.0;
    std::uint64_t seed = 1;
    fs::path crashDir = ".";
    std::vector<std::string> paths;
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view arg = argv[i];
        if (arg == "--seconds" && i + 1 < argc)
            seconds = std::atof(argv[++i]);
        else if (arg == "--seed" && i + 1 < argc)
            seed = std::strtoull(argv[++i], nullptr, 10);
        else if (arg == "--crash-dir" && i + 1 < argc)
            crashDir = argv[++i];
        else
            paths.emplace_back(arg);
    }

    // Almost every input is rejected with a warning. Printing them all takes
    // most of the time and writes gigabytes over a nightly run.
    SagaEngine::Core::Log::SetLevel(SagaEngine::Core::Log::Level::Fatal);

    fs::create_directories(crashDir);
    g_crashPath = (crashDir / (fs::path(argv[0]).stem().string() + "-crash.bin")).string();
    std::signal(SIGSEGV, OnSignal);
    std::signal(SIGABRT, OnSignal);
    std::signal(SIGFPE, OnSignal);
    std::signal(SIGILL, OnSignal);
#if defined(__GNUC__)
    if (__sanitizer_set_death_callback != nullptr)
        __sanitizer_set_death_callback(DumpCurrentInput);
#endif

    auto corpus = LoadCorpus(paths);
    corpus.push_back({}); // the empty input is always worth trying

    for (const auto& input : corpus)
        Run(input);
    std::printf("fuzz: replayed %zu corpus inputs\n", corpus.size());
    if (seconds <= 0.0)
        return 0;

    std::mt19937_64 rng(seed);
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::duration<double>(seconds);
    std::uint64_t runs = 0;
    std::vector<std::uint8_t> input;
    while (std::chrono::steady_clock::now() < deadline)
    {
        for (int batch = 0; batch < 256; ++batch)
        {
            input = corpus[static_cast<std::size_t>(rng() % corpus.size())];
            Mutate(input, corpus, rng);
            Run(input);
            ++runs;
            // Some mutated inputs become new starting points, so mutations
            // build on each other instead of staying one step from a seed.
            if (runs % 997 == 0 && corpus.size() < 4096)
                corpus.push_back(input);
        }
    }
    std::printf("fuzz: %llu inputs in %.0f s, no crash (seed %llu)\n",
                static_cast<unsigned long long>(runs), seconds,
                static_cast<unsigned long long>(seed));
    return 0;
}
