// E057: per-phase GPU/CPU frame profile. See gpu_prof.h.
#include "gpu_prof.h"
#include <Windows.h>
#include <cstdarg>
#include <cstdio>

namespace gpuprof {
namespace {
constexpr int kRing = 8;
struct Frame {
    ID3D11Query* disjoint{};
    ID3D11Query* stamp[Count]{};
    bool used[Count]{};
    LONGLONG cpu[Count]{};
    bool open{}, pending{};
};
struct State {
    bool enabled{};
    std::filesystem::path log;
    ID3D11Device* device{};
    Frame ring[kRing];
    int current{-1};
    int next{};
    // previous finished frame: its last GPU mark (for the GPU gap to the next SceneStart)
    bool havePrevEnd{};
    UINT64 prevEnd{}, prevStart{};
    // sums over the report window
    double sum[Count + 3]{}, max[Count + 3]{};
    long n[Count + 3]{};
    double cpuSum[Count]{}, cpuMax[Count]{};
    long cpuN[Count]{};
    long frames{}, lost{}, disjointFrames{};
    long over10{}, over11{}, over22{}, intervals{}, intervalOver11{};   // E059 (over22: E060 Quality budget)
    DWORD lastReport{};
    LARGE_INTEGER qpf{};
} s;

void Log(const char* format, ...)
{
    FILE* file{};
    if (_wfopen_s(&file, s.log.c_str(), L"a") || !file) return;
    va_list arguments;
    va_start(arguments, format);
    vfprintf(file, format, arguments);
    va_end(arguments);
    fclose(file);
}

void Add(int k, double ms)
{
    if (ms < 0 || ms > 500) return;
    s.sum[k] += ms; ++s.n[k]; if (ms > s.max[k]) s.max[k] = ms;
}

void Collect(ID3D11DeviceContext* context)
{
    for (int step = 0; step < kRing; ++step) {
        Frame& f = s.ring[(s.next + step) % kRing];   // oldest first (s.next is the slot written next)
        if (!f.pending) continue;
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};
        if (context->GetData(f.disjoint, &d, sizeof d, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) break;   // keep order
        f.pending = false;
        if (d.Disjoint || !d.Frequency) { ++s.disjointFrames; s.havePrevEnd = false; continue; }
        UINT64 t[Count]{}; bool ok[Count]{};
        bool all = true;
        for (int m = 0; m < Count; ++m) {
            if (!f.used[m]) continue;
            if (context->GetData(f.stamp[m], &t[m], sizeof t[m], D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) { all = false; break; }
            ok[m] = true;
        }
        if (!all) { ++s.lost; s.havePrevEnd = false; continue; }
        const double toMs = 1000.0 / static_cast<double>(d.Frequency);
        auto span = [&](int a, int b) { return ok[a] && ok[b] && t[b] >= t[a] ? static_cast<double>(t[b] - t[a]) * toMs : -1.0; };
        // Phase k = from mark k to the next mark present in this frame.
        for (int m = 0; m < Count - 1; ++m) {
            if (!ok[m]) continue;
            int b = m + 1; while (b < Count && !ok[b]) ++b;
            if (b < Count) Add(m, span(m, b));
        }
        int last = Count - 1; while (last >= 0 && !ok[last]) --last;
        int first = 0; while (first < Count && !ok[first]) ++first;
        if (first < Count && last >= first) {
            const double whole = span(first, last);
            Add(Count, whole);             // whole frame on the GPU timeline
            if (whole > 10.0) ++s.over10;   // E059: frames over the 90 Hz budget
            if (whole > 11.1) ++s.over11;
            if (whole > 22.2) ++s.over22;
        }
        if (ok[SceneStart] && s.havePrevEnd && t[SceneStart] >= s.prevEnd)
            Add(Count + 1, static_cast<double>(t[SceneStart] - s.prevEnd) * toMs);  // gap: previous end -> this scene start
        if (ok[SceneStart] && s.prevStart && t[SceneStart] > s.prevStart) {
            const double interval = static_cast<double>(t[SceneStart] - s.prevStart) * toMs;
            Add(Count + 2, interval);   // scene start to scene start
            ++s.intervals;
            if (interval > 11.1) ++s.intervalOver11;
        }
        if (last >= 0) { s.prevEnd = t[last]; s.havePrevEnd = true; }
        s.prevStart = ok[SceneStart] ? t[SceneStart] : 0;
        for (int m = 0; m < Count - 1; ++m) {
            if (!f.used[m]) continue;
            int b = m + 1; while (b < Count && !f.used[b]) ++b;
            if (b >= Count) continue;
            const double ms = static_cast<double>(f.cpu[b] - f.cpu[m]) * 1000.0 / static_cast<double>(s.qpf.QuadPart);
            if (ms >= 0 && ms < 500) { s.cpuSum[m] += ms; ++s.cpuN[m]; if (ms > s.cpuMax[m]) s.cpuMax[m] = ms; }
        }
        ++s.frames;
    }
}

void Report()
{
    const DWORD now = GetTickCount();
    if (!s.lastReport) s.lastReport = now;
    if (now - s.lastReport < 10000) return;
    s.lastReport = now;
    static const char* names[Count + 3] = {"eye0", "eye1+post", "desk", "xrWait", "copy", "fxaa", "overlays+end", "mirror", "-",
                                           "gpuFrame", "gpuGap", "sceneToScene"};
    char line[2048]; int k = 0;
    k += std::snprintf(line + k, sizeof line - k, "gpu-prof: tick=%llu frames=%ld lost=%ld disjoint=%ld GPU mean/max ms:", GetTickCount64(), s.frames, s.lost, s.disjointFrames);
    for (int i = 0; i < Count + 3; ++i) {
        if (i == Count - 1) continue;
        if (!s.n[i]) continue;
        k += std::snprintf(line + k, sizeof line - k, " %s=%.3f/%.2f", names[i], s.sum[i] / s.n[i], s.max[i]);
    }
    k += std::snprintf(line + k, sizeof line - k, " | over budget: gpuFrame>10.0=%ld >11.1=%ld >22.2=%ld sceneToScene>11.1=%ld/%ld", s.over10, s.over11, s.over22, s.intervalOver11, s.intervals);
    k += std::snprintf(line + k, sizeof line - k, " | CPU mean/max ms:");
    for (int i = 0; i < Count - 1; ++i) {
        if (!s.cpuN[i]) continue;
        k += std::snprintf(line + k, sizeof line - k, " %s=%.3f/%.2f", names[i], s.cpuSum[i] / s.cpuN[i], s.cpuMax[i]);
    }
    Log("%s\n", line);
    for (auto& v : s.sum) v = 0; for (auto& v : s.max) v = 0; for (auto& v : s.n) v = 0;
    for (auto& v : s.cpuSum) v = 0; for (auto& v : s.cpuMax) v = 0; for (auto& v : s.cpuN) v = 0;
    s.frames = s.lost = s.disjointFrames = 0;
    s.over10 = s.over11 = s.over22 = s.intervals = s.intervalOver11 = 0;
}
} // namespace

void Arm(const std::filesystem::path& log)
{
    s.log = log;
    s.enabled = true;
    QueryPerformanceFrequency(&s.qpf);
    Log("gpu-prof: armed (E057; phases eye0, eye1+post, desk (engine desktop compositor/UI), xrWait, copy, fxaa, overlays+end, mirror)\n");
}

bool Enabled() { return s.enabled; }

void Stamp(ID3D11DeviceContext* context, Mark m)
{
    if (!s.enabled || !context || m < 0 || m >= Count) return;
    if (s.current < 0) {
        if (!s.device) { context->GetDevice(&s.device); if (s.device) s.device->Release(); }   // borrowed: lives as long as the game's device
        if (!s.device) return;
        Frame& f = s.ring[s.next];
        if (f.pending) { ++s.lost; f.pending = false; }
        if (!f.disjoint) {
            D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
            if (FAILED(s.device->CreateQuery(&q, &f.disjoint))) { s.enabled = false; Log("gpu-prof: queries unavailable; off\n"); return; }
            D3D11_QUERY_DESC t{D3D11_QUERY_TIMESTAMP, 0};
            for (auto*& q2 : f.stamp) if (FAILED(s.device->CreateQuery(&t, &q2))) { s.enabled = false; Log("gpu-prof: queries unavailable; off\n"); return; }
        }
        for (auto& u : f.used) u = false;
        context->Begin(f.disjoint);
        f.open = true;
        s.current = s.next;
        s.next = (s.next + 1) % kRing;
    }
    Frame& f = s.ring[s.current];
    if (f.used[m]) return;   // first occurrence per frame
    f.used[m] = true;
    LARGE_INTEGER c{}; QueryPerformanceCounter(&c); f.cpu[m] = c.QuadPart;
    context->End(f.stamp[m]);
}

void FrameEnd(ID3D11DeviceContext* context)
{
    if (!s.enabled || !context) return;
    if (s.current >= 0) {
        Frame& f = s.ring[s.current];
        context->End(f.disjoint);
        f.open = false;
        f.pending = true;
        s.current = -1;
    }
    Collect(context);
    Report();
}
} // namespace gpuprof
