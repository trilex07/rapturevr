// N1 offline check (L1) of the sampling profiler: a worker thread alternates a known
// busy function (called through a known outer function) with kernel waits. The
// sampler must attribute the busy time to that function, unwind to the outer
// caller, and classify the waits as waiting, with bounded suspension cost.
#include "sampler.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

namespace {
std::atomic<bool> running{true};
std::atomic<bool> measuring{false};
std::atomic<long long> busyTicks{0}, waitTicks{0};
HANDLE never{};
volatile double sink;

__declspec(noinline) void BusyLeaf(double milliseconds)
{
    LARGE_INTEGER frequency{}, start{}, now{};
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&start);
    double x = 1.0;
    do {
        for (int i = 0; i < 200; ++i) x = std::sqrt(x + i);
        QueryPerformanceCounter(&now);
    } while ((now.QuadPart - start.QuadPart) * 1000.0 / frequency.QuadPart < milliseconds);
    sink = x;
}

__declspec(noinline) void BusyOuter(double milliseconds)
{
    BusyLeaf(milliseconds);
    sink = sink + 1.0;   // keeps this a real frame (no tail call)
}

__declspec(noinline) void WaitOuter(DWORD milliseconds)
{
    WaitForSingleObject(never, milliseconds);
    sink = sink + 1.0;
}

DWORD WINAPI Worker(LPVOID)
{
    LARGE_INTEGER a{}, b{}, c{};
    while (running) {
        QueryPerformanceCounter(&a);
        BusyOuter(6.0);
        QueryPerformanceCounter(&b);
        WaitOuter(4);
        QueryPerformanceCounter(&c);
        if (measuring) { busyTicks += b.QuadPart - a.QuadPart; waitTicks += c.QuadPart - b.QuadPart; }
    }
    return 0;
}

int Fail(const char* what)
{
    printf("FAIL: %s\n", what);
    return 1;
}
}  // namespace

int wmain(int argc, wchar_t** argv)
{
    const std::filesystem::path scratch = argc > 1 ? argv[1] : L"sampler_smoke_scratch";
    std::error_code error;
    std::filesystem::create_directories(scratch, error);
    never = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    DWORD id = 0;
    const HANDLE worker = CreateThread(nullptr, 0, Worker, nullptr, 0, &id);
    if (!worker) return Fail("worker thread");
    Sleep(100);

    sampler::Options options;
    options.durationMs = 2000;
    options.intervalUs = 1000;
    options.log = scratch / L"sampler.log";
    options.report = scratch / L"profile.txt";
    std::filesystem::remove(options.log, error);
    const char* roles[2] = {"worker", "self"};
    const DWORD ids[2] = {id, GetCurrentThreadId()};   // own thread must be skipped, not suspended
    sampler::Summary summary;
    measuring = true;
    if (!sampler::Run(options, ids, roles, 2, &summary)) return Fail("Run returned false");
    measuring = false;
    running = false;
    const double trueWait = static_cast<double>(waitTicks) / (busyTicks + waitTicks);
    WaitForSingleObject(worker, 5000);
    CloseHandle(worker);

    const sampler::ThreadSummary& t = summary.thread[0];
    const double n = t.samples ? t.samples : 1;
    const double waitShare = t.waitSamples / n;
    printf("samples=%u failed=%u wait=%.2f exe=%.2f depth=%.1f interval=%.0fus suspend mean=%.1fus max=%.1fus busy=%.1f%% hires=%d\n",
           t.samples, t.failed, waitShare, t.exeSamples / n, t.meanDepth, summary.achievedIntervalUs,
           summary.meanSuspendUs, summary.maxSuspendUs, t.wallMs ? 100 * t.cpuMs / t.wallMs : 0.0, summary.highResolutionTimer);
    if (summary.thread[1].samples) return Fail("sampler sampled its own thread");
    if (t.samples < 900) return Fail("fewer than ~450 samples per second");
    printf("ground truth wait share=%.2f, sampled=%.2f\n", trueWait, waitShare);
    if (std::fabs(waitShare - trueWait) > 0.10) return Fail("sampled wait share differs from ground truth by more than 10 points");
    if (summary.meanSuspendUs > 500) return Fail("suspension too long per sample");

    const std::string busyName = sampler::KeyName(sampler::FunctionKey(reinterpret_cast<std::uint64_t>(&BusyLeaf)));
    const std::string outerName = sampler::KeyName(sampler::FunctionKey(reinterpret_cast<std::uint64_t>(&BusyOuter)));
    const std::string waitOuterName = sampler::KeyName(sampler::FunctionKey(reinterpret_cast<std::uint64_t>(&WaitOuter)));
    std::ifstream file(options.report);
    std::stringstream buffer;
    buffer << file.rdbuf();
    const std::string report = buffer.str();
    if (report.empty()) return Fail("no report written");
    // The busy leaf must lead the self table among executable functions, and the outer
    // caller must appear in the inclusive table (proves unwinding through the frame).
    const auto selfAt = report.find("### self");
    const auto inclusiveAt = report.find("### inclusive");
    const auto nearestAt = report.find("### nearest executable frame\n");
    const auto waitersAt = report.find("### nearest executable frame of waiting samples");
    if (selfAt == std::string::npos || inclusiveAt == std::string::npos || waitersAt == std::string::npos) return Fail("report sections missing");
    const auto busyInSelf = report.find(busyName, selfAt);
    if (busyInSelf == std::string::npos || busyInSelf > inclusiveAt) return Fail("busy leaf missing from self table");
    const auto outerInInclusive = report.find(outerName, inclusiveAt);
    if (outerInInclusive == std::string::npos || outerInInclusive > nearestAt) return Fail("outer caller missing from inclusive table");
    if (report.find(waitOuterName, waitersAt) == std::string::npos) return Fail("wait caller missing from waiting table");
    // Share of BusyOuter in inclusive should be close to the busy share (~60%).
    const auto lineStart = report.rfind('\n', outerInInclusive) + 1;
    const unsigned outerCount = std::stoul(report.substr(lineStart, 6));
    printf("busy=%s outer=%s outerInclusive=%.2f\n", busyName.c_str(), outerName.c_str(), outerCount / n);
    if (outerCount / n < 0.4 || outerCount / n > 0.8) return Fail("outer inclusive share not near 60%");
    printf("PASS: sampler attributes busy and waiting time and unwinds through callers\n");
    return 0;
}
