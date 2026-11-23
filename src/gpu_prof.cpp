// E057: per-phase GPU/CPU frame profile. See gpu_prof.h.
#include "gpu_prof.h"
#include <atomic>
#include <Windows.h>
#include <cstdarg>
#include <cstdio>
#include <algorithm>
#include <map>
#include <tuple>
#include <vector>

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
    std::atomic<double> busySum{0}; std::atomic<long> busyN{0};   // E070: since the last TakeBusy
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
            // E070: GPU busy = the whole frame without the two phases that contain CPU waits (xrWaitFrame; the
            // overlays/xrEndFrame phase, which in Quality also holds the second period's xrWaitFrame).
            double busy = whole;
            const double wait = span(PresentEntry, AfterWait), tail = span(AfterAa, AfterSubmit);
            if (wait > 0) busy -= wait;
            if (tail > 0) busy -= tail;
            if (busy > 0 && busy < 500) { s.busySum.store(s.busySum.load() + busy); s.busyN.fetch_add(1); }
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

// E061 segment census -------------------------------------------------------------------------------------------
namespace {
constexpr int kSeg = 320;
struct Segment {
    unsigned w{}, h{}, fmt{}, mips{}; int eye{}; bool back{}, depthOnly{}, afterBack{};
    void* ps{};
    long ops[OpCount]{};
};
struct Census {
    bool enabled{}, sampling{}, pending{}, afterBack{};
    ID3D11Query* disjoint{};
    ID3D11Query* stamp[kSeg + 1]{};
    Segment seg[kSeg];
    int count{};          // segments opened in the sampled frame
    bool overflow{};
    DWORD lastSample{};
    // aggregate by signature over the 10 s window
    using Key = std::tuple<int, int, int, unsigned, unsigned, unsigned>;   // afterBack, eye, back, w, h, fmt
    struct Agg { double ms{}; long draws{}, dispatches{}, copies{}, clears{}, segs{}; };
    std::map<Key, Agg> agg;
    long frames{}, overflows{};
    std::vector<std::pair<Segment, double>> last;   // last collected frame, listed in full
    double lastTotal{}, lastAfterBack{};
} cen;

void CensusCollect(ID3D11DeviceContext* context)
{
    if (!cen.pending) return;
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};
    if (context->GetData(cen.disjoint, &d, sizeof d, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) return;
    std::vector<UINT64> t(cen.count + 1);
    for (int i = 0; i <= cen.count; ++i)
        if (context->GetData(cen.stamp[i], &t[i], sizeof(UINT64), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) return;
    cen.pending = false;
    if (d.Disjoint || !d.Frequency) return;
    const double toMs = 1000.0 / static_cast<double>(d.Frequency);
    cen.last.clear();
    cen.lastTotal = cen.lastAfterBack = 0;
    for (int i = 0; i < cen.count; ++i) {
        const double ms = t[i + 1] >= t[i] ? static_cast<double>(t[i + 1] - t[i]) * toMs : 0.0;
        const Segment& g = cen.seg[i];
        auto& a = cen.agg[Census::Key{g.afterBack, g.eye, g.back, g.w, g.h, g.fmt}];
        a.ms += ms; a.draws += g.ops[OpDraw]; a.dispatches += g.ops[OpDispatch]; a.copies += g.ops[OpCopy]; a.clears += g.ops[OpClear]; ++a.segs;
        cen.last.emplace_back(g, ms);
        cen.lastTotal += ms;
        if (g.afterBack) cen.lastAfterBack += ms;
    }
    ++cen.frames;
    if (cen.overflow) ++cen.overflows;
}

void CensusReport()
{
    if (!cen.frames) return;
    Log("gpu-census: frames=%ld overflow=%ld (one stereo frame per second, eye-0 scene start -> Present; ms per frame)\n", cen.frames, cen.overflows);
    std::vector<std::pair<Census::Key, Census::Agg>> rows(cen.agg.begin(), cen.agg.end());
    std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.second.ms > b.second.ms; });
    double afterBack = 0, total = 0;
    for (const auto& [k, a] : rows) { total += a.ms; if (std::get<0>(k)) afterBack += a.ms; }
    Log("gpu-census:   total=%.3f afterBackBufferBind=%.3f\n", total / cen.frames, afterBack / cen.frames);
    int shown = 0;
    for (const auto& [k, a] : rows) {
        if (++shown > 40) break;
        Log("gpu-census:   %s eye%d %s %ux%u f%u ms=%.3f segs=%.1f draws=%.1f disp=%.1f copies=%.1f clears=%.1f\n",
            std::get<0>(k) ? "AFTER-BB" : "scene   ", std::get<1>(k), std::get<2>(k) ? "BACKBUF" : "target ", std::get<3>(k), std::get<4>(k),
            std::get<5>(k), a.ms / cen.frames, double(a.segs) / cen.frames, double(a.draws) / cen.frames, double(a.dispatches) / cen.frames,
            double(a.copies) / cen.frames, double(a.clears) / cen.frames);
    }
    // Last frame: every segment from the eye-1 scene start on (consecutive equal targets merged).
    Log("gpu-census: last frame total=%.3f afterBB=%.3f, segments of eye 1 and after:\n", cen.lastTotal, cen.lastAfterBack);
    int idx = 0;
    for (size_t i = 0; i < cen.last.size();) {
        const Segment& g = cen.last[i].first;
        if (g.eye != 1) { ++i; ++idx; continue; }
        double ms = 0; long ops[OpCount]{}; size_t j = i; void* ps = g.ps;
        while (j < cen.last.size() && cen.last[j].first.afterBack == g.afterBack && cen.last[j].first.w == g.w && cen.last[j].first.h == g.h &&
               cen.last[j].first.fmt == g.fmt && cen.last[j].first.back == g.back) {
            ms += cen.last[j].second; for (int o = 0; o < OpCount; ++o) ops[o] += cen.last[j].first.ops[o];
            if (!ps) ps = cen.last[j].first.ps;
            ++j;
        }
        Log("gpu-census:   #%d..%d %s %s %ux%u f%u mips%u%s ms=%.3f draws=%ld disp=%ld copies=%ld clears=%ld ps=%p\n", idx, idx + int(j - i) - 1,
            g.afterBack ? "AFTER-BB" : "eye1    ", g.back ? "BACKBUF" : "target ", g.w, g.h, g.fmt, g.mips, g.depthOnly ? " depth-only" : "", ms,
            ops[OpDraw], ops[OpDispatch], ops[OpCopy], ops[OpClear], ps);
        idx += int(j - i);
        i = j;
    }
    cen.agg.clear();
    cen.frames = cen.overflows = 0;
}

void CensusClose(ID3D11DeviceContext* context)
{
    if (!cen.sampling) return;
    context->End(cen.stamp[cen.count]);
    context->End(cen.disjoint);
    cen.sampling = false;
    cen.pending = true;
}
} // namespace

bool CensusEnabled() { return cen.enabled && s.enabled; }

void CensusTargets(ID3D11DeviceContext* context, ID3D11RenderTargetView* const* views, unsigned count, ID3D11DepthStencilView* depth,
                   int eye, bool backBuffer)
{
    if (!cen.enabled || !s.enabled || !context) return;
    if (!cen.sampling) {
        if (eye != 0 || cen.pending) return;
        const DWORD now = GetTickCount();
        if (now - cen.lastSample < 1000) return;
        if (!cen.disjoint) {
            ID3D11Device* device{}; context->GetDevice(&device);
            if (!device) return;
            D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
            D3D11_QUERY_DESC t{D3D11_QUERY_TIMESTAMP, 0};
            bool ok = SUCCEEDED(device->CreateQuery(&q, &cen.disjoint));
            for (auto*& q2 : cen.stamp) ok = ok && SUCCEEDED(device->CreateQuery(&t, &q2));
            device->Release();
            if (!ok) { cen.enabled = false; Log("gpu-census: queries unavailable; off\n"); return; }
        }
        cen.lastSample = now;
        cen.sampling = true; cen.count = 0; cen.overflow = false; cen.afterBack = false;
        context->Begin(cen.disjoint);
    }
    if (cen.count >= kSeg) { cen.overflow = true; return; }   // the last segment absorbs the rest
    if (backBuffer) cen.afterBack = true;
    Segment& g = cen.seg[cen.count];
    g = Segment{};
    g.eye = eye; g.back = backBuffer; g.afterBack = cen.afterBack;
    const bool colour = count && views && views[0];
    ID3D11View* v = colour ? static_cast<ID3D11View*>(views[0]) : static_cast<ID3D11View*>(depth);
    g.depthOnly = !colour && depth;
    if (v) {
        ID3D11Resource* r{}; v->GetResource(&r);
        if (r) {
            D3D11_RESOURCE_DIMENSION dim{}; r->GetType(&dim);
            if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
                D3D11_TEXTURE2D_DESC td{}; static_cast<ID3D11Texture2D*>(r)->GetDesc(&td);
                g.w = td.Width; g.h = td.Height; g.fmt = td.Format; g.mips = td.MipLevels;
            }
            r->Release();
        }
    }
    context->End(cen.stamp[cen.count]);
    ++cen.count;
}

void CensusCount(int op)
{
    if (cen.sampling && cen.count > 0 && op >= 0 && op < OpCount) ++cen.seg[cen.count - 1].ops[op];
}

void CensusShader(void* pixelShader)
{
    if (cen.sampling && cen.count > 0 && !cen.seg[cen.count - 1].ps) cen.seg[cen.count - 1].ps = pixelShader;
}

void Arm(const std::filesystem::path& log, const std::filesystem::path& ini)
{
    s.log = log;
    s.enabled = true;
    QueryPerformanceFrequency(&s.qpf);
    cen.enabled = GetPrivateProfileIntW(L"RaptureVR", L"GpuProfileCensus", 0, ini.c_str()) != 0;
    if (cen.enabled) Log("gpu-census: armed (E061; segment census, one stereo frame per second)\n");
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
    if (m == PresentEntry) CensusClose(context);
    if (f.used[m]) return;   // first occurrence per frame
    f.used[m] = true;
    LARGE_INTEGER c{}; QueryPerformanceCounter(&c); f.cpu[m] = c.QuadPart;
    context->End(f.stamp[m]);
}

bool TakeBusy(double& sumMs, long& frames)
{
    frames = s.busyN.exchange(0);
    sumMs = s.busySum.exchange(0);
    return frames > 0;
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
    CensusCollect(context);
    const DWORD before = s.lastReport;
    Report();
    if (s.lastReport != before) CensusReport();
}
} // namespace gpuprof
