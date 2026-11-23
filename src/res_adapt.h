// E062 res-adapt: start resolution per mode (Performance = full headset rate, Quality = half rate) that holds the
// frame rate on the user's GPU. The engine takes its eye size only at start (E059), so every decision applies at the
// next start. Pure functions (no Windows); state text in %LOCALAPPDATA%\RaptureVR\res-adapt.txt; L1 test
// tests/res_adapt_smoke.cpp.
//
// Signal: new eye images that came late (wall gap >= 1.5 display periods in Performance, >= 2.5 in Quality) in 10 s
// windows of running gameplay. GPU timestamps and xrWaitFrame are not used to go up: at headset pacing they include
// time the GPU waits for the paced CPU (L2 e61-v100a: "busy" 11.2 ms and 6 ms xrWaitFrame wait at a real cost of
// 8.1 ms), so they do not tell the headroom. Instead (AIMD with memory):
//   down at once: >= 3 counted windows, >= 2 of them late and >= 20 % -> scale - DownStep (- 2x at >= 50 % late windows)
//     (E070: was >= 6 / >= 3; L4 play8 needed 60 s to see what the first 20 s showed);
//   good session: >= 18 counted windows (3 min) with <= 0.5 % late images overall -> good + 1;
//   up (probe): after GoodNeeded good sessions -> scale + UpStep, unless that size failed before (failCeiling) and
//   fewer than RetryAfter good sessions passed since; a failed probe sets failCeiling = the failed scale.
//
// E070 GPU budget (L4 play8: Quality 130 % + overscan = 3872x3952 on an RTX 5070 used 21-25 ms of real GPU work
// per engine frame + 1.9 ms txfg against a 22.2 ms budget; only 2-3 % of the new images counted as late, so the
// late rule alone took 60 s and chose 110 %, still ~18-20 ms). Each counted window also carries the GPU busy time
// per engine frame (gpu_prof phases without the CPU-wait phases, plus the frame-generation pass; the SteamVR
// compositor's preemption is inside those phases). With GpuTargetMs > 0:
//   down: >= 3 windows with GPU data, the 75th percentile window above the target AND > 1 % late new images (L2
//     e70-ext1: at an even 450/450 cadence the busy time still read 22 ms of 22.2 - the GPU waits for the paced CPU
//     inside the frame span, so busy near the frame time alone is not overload) -> the scale whose predicted
//     cost (fixed part + pixel part x (scale/now)^2) meets the target, rounded down to 5 %, at least 5 % lower;
//   good/up: a session is good only when that percentile is within the target, and a probe goes up only when the
//     predicted cost at the probe size is within the target.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace resadapt {
struct ModeState { int scale{0}; int good{0}; int failCeiling{0}; int sinceFail{0}; };
struct State { ModeState perf, quality; int profile{0}; };
struct Limits { int min{70}, max{100}, upStep{10}, downStep{10}, goodNeeded{2}, retryAfter{5}; double gpuTargetMs{0}, gpuFixedMs{3.0}; };
constexpr int kMaxGpuWindows = 64;
struct Session {
    int windows{0}, lateWindows{0}; unsigned long long images{0}, late{0};
    int gpuN{0}; double gpuMs[kMaxGpuWindows]{};   // E070: GPU busy ms per engine frame, one value per counted window
    void AddGpu(double ms) { if (ms > 0 && gpuN < kMaxGpuWindows) gpuMs[gpuN++] = ms; }
};
enum class Kind { None, Down, Good, Up, AtFloor, Blocked, GpuDown, GpuHold };

// 75th percentile of the window values (nearest rank); 0 without data.
inline double GpuP75(const Session& s)
{
    if (s.gpuN <= 0) return 0;
    double v[kMaxGpuWindows];
    std::copy(s.gpuMs, s.gpuMs + s.gpuN, v);
    std::sort(v, v + s.gpuN);
    const int rank = static_cast<int>(std::ceil(0.75 * s.gpuN)) - 1;
    return v[rank < 0 ? 0 : rank];
}
// Predicted GPU ms at scale `to` from `ms` measured at scale `from`: the fixed part stays, the rest follows the pixels.
inline double PredictGpu(double ms, int from, int to, double fixedMs)
{
    if (from <= 0) return ms;
    const double fixed = std::min(fixedMs, ms), r = static_cast<double>(to) / from;
    return fixed + (ms - fixed) * r * r;
}
// Largest scale (multiple of 5, < now) whose predicted cost is within the target; `min` when none.
inline int GpuScale(double ms, int now, double targetMs, double fixedMs, int min)
{
    int s = (now - 1) / 5 * 5;
    while (s > min && PredictGpu(ms, now, s, fixedMs) > targetMs) s -= 5;
    return s < min ? min : s;
}
struct Decision { Kind kind{Kind::None}; ModeState next{}; };

inline int Clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

// Down is checked on every window; Good/Up only once the session has >= 18 windows (the caller stops after the first
// non-None decision of a session).
inline Decision Decide(const ModeState& cur, const Session& s, const Limits& l)
{
    Decision d{Kind::None, cur};
    const bool gpuOn = l.gpuTargetMs > 0 && s.gpuN >= 3;
    const double p75 = gpuOn ? GpuP75(s) : 0;
    if (gpuOn && p75 > l.gpuTargetMs && s.late * 100 > s.images) {   // E070: no GPU headroom and frames really missed
        if (cur.scale <= l.min) { d.kind = Kind::AtFloor; return d; }
        d.kind = Kind::GpuDown;
        d.next.scale = Clamp(GpuScale(p75, cur.scale, l.gpuTargetMs, l.gpuFixedMs, l.min), l.min, l.max);
        d.next.good = 0;
        d.next.failCeiling = cur.scale; d.next.sinceFail = 0;
        return d;
    }
    if (s.windows >= 3 && s.lateWindows >= 2 && s.lateWindows * 5 >= s.windows) {
        if (cur.scale <= l.min) { d.kind = Kind::AtFloor; return d; }
        const int step = s.lateWindows * 2 >= s.windows ? 2 * l.downStep : l.downStep;
        d.kind = Kind::Down;
        d.next.scale = Clamp(cur.scale - step, l.min, l.max);
        d.next.good = 0;
        d.next.failCeiling = cur.scale; d.next.sinceFail = 0;   // this size missed: probes up to it wait RetryAfter good sessions
        return d;
    }
    if (s.windows < 18 || s.images == 0) return d;
    if (s.late * 200 > s.images) return d;   // > 0.5 % late: not a good session (nothing changes)
    if (l.gpuTargetMs > 0 && s.gpuN < 3) return d;   // E070: no GPU data, no verdict
    ModeState n = cur;
    ++n.good;
    if (n.failCeiling) ++n.sinceFail;
    d.kind = Kind::Good;
    if (n.good >= l.goodNeeded && cur.scale < l.max) {
        const int up = Clamp(cur.scale + l.upStep, l.min, l.max);
        if (n.failCeiling && up >= n.failCeiling && n.sinceFail < l.retryAfter) {
            d.kind = Kind::Blocked;   // that size missed before; wait for more good sessions
        } else if (gpuOn && PredictGpu(p75, cur.scale, up, l.gpuFixedMs) > l.gpuTargetMs) {
            d.kind = Kind::GpuHold;   // E070: the probe size would not fit the GPU budget
        } else {
            n.scale = up; n.good = 0; d.kind = Kind::Up;
        }
    }
    d.next = n;
    return d;
}

inline void ParseMode(const std::string& text, const char* key, ModeState& m)
{
    const std::string k = std::string(key) + "=";
    const auto at = text.find(k);
    if (at == std::string::npos) return;
    int a = 0, b = 0, c = 0, e = 0;
    const int got = sscanf_s(text.c_str() + at + k.size(), "%d %d %d %d", &a, &b, &c, &e);
    if (got >= 1) m.scale = a;
    if (got >= 2) m.good = b;
    if (got >= 3) m.failCeiling = c;
    if (got >= 4) m.sinceFail = e;
}

// "perf=S G F N", "quality=S G F N", "profile=P". Missing/garbage fields stay 0 (= use the INI start).
inline State Parse(const std::string& text)
{
    State s;
    ParseMode(text, "perf", s.perf);
    ParseMode(text, "quality", s.quality);
    const auto at = text.find("profile=");
    if (at != std::string::npos) s.profile = std::atoi(text.c_str() + at + 8);
    return s;
}

inline std::string Format(const State& s)
{
    char buf[256];
    std::snprintf(buf, sizeof buf, "perf=%d %d %d %d\r\nquality=%d %d %d %d\r\nprofile=%d\r\n", s.perf.scale, s.perf.good, s.perf.failCeiling,
                  s.perf.sinceFail, s.quality.scale, s.quality.good, s.quality.failCeiling, s.quality.sinceFail, s.profile);
    return buf;
}

// Start scale for a mode: the saved one inside the limits, else `start` (INI) clamped.
inline int StartScale(const ModeState& m, int start, const Limits& l)
{
    return m.scale >= l.min && m.scale <= l.max ? m.scale : Clamp(start, l.min, l.max);
}
}
