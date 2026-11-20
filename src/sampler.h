// N1: read-only sampling profiler for the game's own threads.
// A helper thread suspends each target thread about every millisecond for a
// bounded window, reads RIP/RSP, unwinds with the modules' own unwind tables
// (looked up without loader locks, nothing allocated while a thread is
// suspended) and resumes it. Writes a histogram report; changes no game state.
#pragma once
#include <Windows.h>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace sampler {
constexpr int maxThreads = 16;
constexpr int maxDepth = 24;

struct Options {
    unsigned durationMs{10000};    // clamped to 1..30 s
    unsigned intervalUs{1000};     // clamped to 250..20000 us
    std::filesystem::path log;     // summary lines are appended here
    std::filesystem::path report;  // full ranked tables and stacks (overwritten)
};

struct ThreadSummary {
    DWORD id{};
    const char* role{""};
    std::uint64_t startAddress{};  // Win32 start address (identity of the thread's purpose)
    unsigned samples{};            // successful samples (unwind may be shallow)
    unsigned waitSamples{};        // leaf in a kernel wait / delay / yield
    unsigned exeSamples{};         // leaf in the main executable
    unsigned driverSamples{};      // leaf in d3d11/dxgi/GPU user-mode driver
    unsigned failed{};             // suspend/context failures
    double cpuMs{}, wallMs{};      // GetThreadTimes delta and window length
    double meanDepth{};
    std::uint64_t topSelfKey{};    // (module index + 1) << 40 | function start RVA
    unsigned topSelfCount{};
};
struct Summary {
    int threads{};
    ThreadSummary thread[maxThreads]{};
    double meanSuspendUs{}, maxSuspendUs{};
    double achievedIntervalUs{};
    bool highResolutionTimer{};
};

// Samples the given threads (role strings are copied by pointer: use literals)
// for one window on the calling thread. Returns false only if no thread could be opened.
bool Run(const Options& options, const DWORD* threads, const char* const* roles, int count, Summary* out);

// Key helpers, exposed for the offline test.
std::uint64_t FunctionKey(std::uint64_t address);
std::string KeyName(std::uint64_t key);

// Game use: a watcher thread polls %LOCALAPPDATA%\RaptureVR\captures\sample-<pid>.req
// (written by the guarded runner once the scene is stable). For each request
// (at most three) it calls onStart (e.g. a pacing-variable dump), picks the
// render thread, the initial thread and up to 14 other threads ranked by CPU, runs
// one window and logs "sampler: done". Request text may hold a duration in seconds.
void Arm(const std::filesystem::path& log, std::function<DWORD()> presentThread, DWORD initialThread,
         std::function<void()> onStart);
}
