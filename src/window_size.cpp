#include "vr_settings.h"
#include "window_size.h"
#include "render_size.h"
#include "game_cfg.h"
#include "menu_pointer.h"
#include "res_adapt.h"
#include "gpu_prof.h"
#include "foveation.h"
#undef small   // rpcndr.h (via d3d11.h in foveation.h) defines small as char
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace winsize {
namespace {
// IConsole global and ICVar slots (E023, read back in live runs): GetCVar +0xB8, GetIVal +0x10, Set(int) +0x38.
constexpr std::uintptr_t rvaConsoleGlobal = 0x1EBCDA8;
std::filesystem::path logPath;
int wantW{}, wantH{};
// E040/D030: size from the OpenXR runtime's recommendation (query set) instead of fixed INI values.
bool (*runtimeQuery)(unsigned&, unsigned&){};
bool (*aspectQuery)(double&){};   // E050: rendered FOV aspect (null = 16:9)
unsigned long long (*framesQuery)(){};                       // E051: projection frames (xrdiag::ProjectedFrames)
double (*hzQuery)(){};                                       // E051: headset refresh rate
void (*waitQuery)(unsigned long long&, unsigned long long&){}; // E051: xrWaitFrame totals
bool (*eyeQuery)(unsigned&, unsigned&){};                     // E059: real eye image size (xrdiag::EyeImageSize)
bool saveForNextStart{};                                      // E059: EyeSizeAtStart=1 -> eye-size.txt
unsigned liveRecW{}, liveRecH{};
double liveAspect{16.0 / 9.0};
int liveScale{100};
double runtimeScale{1.0};
HWND window{};
HWND earlyWindow{};                 // E062: window subclassed at creation (early max-track)
std::atomic<long> createCalls{0};   // E062: CreateWindowEx calls seen by the import hook
WNDPROC originalProc{};
std::atomic<long> minMaxCalls{0}, sizeMessages{0};
std::atomic<long> lastSizeW{0}, lastSizeH{0};

void Log(const char* format, ...)
{
    FILE* file{};
    if (_wfopen_s(&file, logPath.c_str(), L"a") || !file) return;
    va_list args;
    va_start(args, format);
    vfprintf(file, format, args);
    va_end(args);
    fclose(file);
}

void OuterFor(int w, int h, int& ow, int& oh)
{
    RECT r{0, 0, w, h};
    const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(window, GWL_STYLE));
    const DWORD exStyle = static_cast<DWORD>(GetWindowLongPtrW(window, GWL_EXSTYLE));
    AdjustWindowRectEx(&r, style, FALSE, exStyle);
    ow = r.right - r.left; oh = r.bottom - r.top;
}

LRESULT CALLBACK Proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    menuptr::ParkMouseMessage(hwnd, message, lParam);   // E062 (no-op unless MenuCursorPark and the window is oversized)
    const LRESULT result = CallWindowProcW(originalProc, hwnd, message, wParam, lParam);
    if (message == WM_GETMINMAXINFO) {
        auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
        int ow, oh;
        OuterFor(wantW, wantH, ow, oh);
        if (info->ptMaxTrackSize.x < ow) info->ptMaxTrackSize.x = ow;
        if (info->ptMaxTrackSize.y < oh) info->ptMaxTrackSize.y = oh;
        if (info->ptMaxSize.x < ow) info->ptMaxSize.x = ow;
        if (info->ptMaxSize.y < oh) info->ptMaxSize.y = oh;
        ++minMaxCalls;
        return 0;
    }
    if (message == WM_SIZE) {
        ++sizeMessages;
        lastSizeW = LOWORD(lParam); lastSizeH = HIWORD(lParam);
    }
    return result;
}

struct Find { DWORD pid; HWND best; long area; };
BOOL CALLBACK EnumProc(HWND hwnd, LPARAM param)
{
    auto* f = reinterpret_cast<Find*>(param);
    DWORD pid{};
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != f->pid || !IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER)) return TRUE;
    RECT r{};
    GetClientRect(hwnd, &r);
    const long area = (r.right - r.left) * (r.bottom - r.top);
    if (area > f->area) { f->area = area; f->best = hwnd; }
    return TRUE;
}

void* CVar(const char* name)
{
    auto* exe = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
    void* console{};
    std::memcpy(&console, exe + rvaConsoleGlobal, 8);
    if (!console) return nullptr;
    using GetCVarFn = void*(__fastcall*)(void*, const char*);
    return (*reinterpret_cast<GetCVarFn**>(console))[0xB8 / 8](console, name);
}
int GetI(void* var) { using Fn = int(__fastcall*)(void*); return var ? reinterpret_cast<Fn>((*reinterpret_cast<void***>(var))[0x10 / 8])(var) : -1; }
void SetI(void* var, int v) { using Fn = void(__fastcall*)(void*, int); reinterpret_cast<Fn>((*reinterpret_cast<void***>(var))[0x38 / 8])(var, v); }

// E051 Auto resolution. Once per second in gameplay (>= 30 projection frames/s): below 90 % of the headset rate for 3 s
// -> 10 points lower (min 50); at >= 97 % with >= 3 ms mean xrWaitFrame (GPU/CPU headroom) for 15 s -> 5 points higher
// (max 100). 6 s hold after every change (the eye images are rebuilt; that hitch must not count).
int autoScale{85};
int qualityScale{120};   // E060: VrQualityScale (start size of the half-rate Quality mode)
int PctFor(int choice) { return choice == 0 ? autoScale : choice == vrsettings::RenderScaleQuality ? qualityScale : choice; }
// E069: linear eye-size factor of a panel choice: its percentage times the overscan of that mode (vr_camera widens the
// frustum by the same factor at the next start, so the pixel density stays the mode's).
double ScaleFor(int choice, int pct) { return pct / 100.0 * vrsettings::Overscan(choice); }

// E062 res-adapt (res_adapt.h): the start size of Performance and Quality follows the user's GPU. Each 10 s window of
// running gameplay (>= 80 % of the mode's target frames) counts; it is late when > 2 % of its new eye images came late.
// Decisions (logged "res-adapt:") change res-adapt.txt and eye-size.txt for the NEXT start only; one per session.
void (*paceQuery)(unsigned long long&, unsigned long long&){};
bool (*fgGpuQuery)(double&, unsigned&){};
// E070: GPU busy per engine frame (gpu_prof without the CPU-wait phases + txfg), sampled every 2 s by GpuSample();
// res-adapt takes the 10 s means, the perf guard the 2 s values.
double gWinSum{}; long gWinFrames{};   // res-adapt window accumulators (frames x ms)
double gpuFixedMs{3.0}; int gpuQualityPct{83}, gpuPerfPct{0};
bool guardOn{true}; int guardLevel{}; int guardCalm{}, guardHot{};
double guardHotPct{92}, guardCalmPct{75};
ULONGLONG gLastSample{};
unsigned long long gLastFrames{}, gLastNew{}, gLastLate{};
const float kGuardScale[] = {1.0f, 0.8f, 0.65f, 0.5f};
resadapt::State adaptState;
resadapt::Limits perfLimits{70, 100, 10, 10, 2, 5}, qualityLimits{100, 150, 10, 10, 2, 5};
bool adaptOn{true}, adaptDecided{};
int adaptMode{-1};   // 0 Performance, 1 Quality (the start mode); fixed panel sizes do not adapt
resadapt::Session adaptSession;
unsigned long long aLastNew{}, aLastLate{}, aLastFrames{};
ULONGLONG aLastTick{};
void SaveAdapt(int scale)
{
    gamecfg::SaveResAdaptText(resadapt::Format(adaptState));
    const rsize::Size size = rsize::FromRecommended(liveRecW, liveRecH, ScaleFor(adaptMode == 1 ? vrsettings::RenderScaleQuality : 0, scale), liveAspect);
    if (size.width > 0) gamecfg::SaveEyeSize(size.width, size.height);
}
// E070: every 2 s: GPU busy per engine frame -> res-adapt window sums and the perf guard. The guard reacts inside the
// session without touching the eye size (the engine keeps its start size, E059): over guardHotPct % of the frame
// budget for 2 samples -> foveation rings one step tighter (x0.8 / x0.65 / x0.5); under guardCalmPct % for 5 samples
// (10 s) -> one step back. Only in gameplay (>= 80 % of the target frames) and with foveation on.
void GpuSample()
{
    const ULONGLONG now = GetTickCount64();
    if (gLastSample && now - gLastSample < 2000) return;
    double busySum{}; long busyN{};
    const bool haveBusy = gpuprof::TakeBusy(busySum, busyN);
    double fgSum{}; unsigned fgN{};
    if (fgGpuQuery) fgGpuQuery(fgSum, fgN);
    const unsigned long long frames = framesQuery ? framesQuery() : 0;
    const double secs = gLastSample ? (now - gLastSample) / 1000.0 : 0.0;
    const unsigned long long df = frames - gLastFrames;
    unsigned long long nNew{}, nLate{};
    if (paceQuery) paceQuery(nNew, nLate);
    const unsigned long long dNew = nNew - gLastNew, dLate = nLate - gLastLate;
    gLastNew = nNew; gLastLate = nLate;
    gLastSample = now; gLastFrames = frames;
    if (!haveBusy || busyN <= 0 || secs <= 0) return;
    const double ms = busySum / busyN + fgSum / busyN;   // txfg runs once per engine frame (interp or extrap)
    const double hz = hzQuery ? hzQuery() : 0.0;
    // E070 (L2 e70-q150): with the guard's tighter rings the measured cost is lower than the size's real cost; such a
    // sample counts for res-adapt as at least the guard's trigger level (the size did not fit without help).
    const double forAdapt = guardLevel > 0 && hz > 0 ? std::max(ms, 1000.0 / hz * guardHotPct / 100.0) : ms;
    gWinSum += forAdapt * busyN; gWinFrames += busyN;
    if (!guardOn || hz <= 0) return;
    {   // E073 (L4 play10): a live panel switch Quality <-> Performance changes the budget (22.2 <-> 11.1 ms). The guard had
        // stepped to x0.5 in Performance at the Quality eye size and kept it for the rest of the session in Quality.
        static double guardHz{};
        if (guardHz > 0 && std::fabs(hz - guardHz) > 5.0 && guardLevel > 0) {
            Log("perf-guard: pacing changed %.0f -> %.0f Hz -> foveation rings x1.00 (level %d -> 0)\n", guardHz, hz, guardLevel);
            guardLevel = 0; guardHot = guardCalm = 0;
            fovea::SetZoneScale(kGuardScale[0]);
        }
        guardHz = hz;
    }
    const bool gameplay = df >= 0.5 * hz * secs;   // E070: projection frames running (a slow session still counts)
    const int fovea = fovea::ActiveMode();
    if (!gameplay || !fovea) { guardHot = guardCalm = 0; return; }
    const double budget = 1000.0 / hz;
    const int maxLevel = static_cast<int>(sizeof kGuardScale / sizeof kGuardScale[0]) - 1;
    int next = guardLevel;
    // E070: hot = busy near the frame time AND > 2 % of the new images late in this sample (busy alone reads ~the frame
    // time whenever the paced CPU feeds the GPU, L2 e70-ext1); calm = no late image and busy under guardCalmPct %.
    const bool missed = dNew > 0 && dLate * 50 > dNew;
    if (ms > budget * guardHotPct / 100.0 && missed) { guardCalm = 0; if (++guardHot >= 2 && guardLevel < maxLevel) next = guardLevel + 1; }
    else if (dLate * 100 <= dNew && (ms < budget * guardCalmPct / 100.0 || guardLevel > 0)) { guardHot = 0; if (++guardCalm >= 8 && guardLevel > 0) next = guardLevel - 1; }
    else guardHot = guardCalm = 0;
    if (next == guardLevel) return;
    guardHot = guardCalm = 0;
    Log("perf-guard: GPU %.1f ms per frame of %.1f ms budget (%s, fovea %s) -> foveation rings x%.2f (level %d -> %d)\n", ms, budget,
        hz < 70 ? "Quality" : "Performance", fovea == 2 ? "eye tracked" : "fixed", kGuardScale[next], guardLevel, next);
    guardLevel = next;
    fovea::SetZoneScale(kGuardScale[next]);
}
void AdaptStep()
{
    if (!adaptOn || adaptDecided || adaptMode < 0 || !paceQuery || !framesQuery || !hzQuery || !saveForNextStart) return;
    const ULONGLONG now = GetTickCount64();
    if (aLastTick && now - aLastTick < 10000) return;
    {   // Only a session that really runs at the mode's size is evidence for it (first start after a mode change: the
        // engine still has the previous size). 16 px tolerance (SteamVR's recommendation can move the rounding).
        unsigned ew{}, eh{};
        if (!eyeQuery || !eyeQuery(ew, eh)) return;
        const int dw = static_cast<int>(ew) - wantW, dh = static_cast<int>(eh) - wantH;
        if (dw < -16 || dw > 16 || dh < -16 || dh > 16) {
            adaptDecided = true;
            Log("res-adapt: eye images %ux%u are not this mode's size %dx%d (applies at the next start); no decision this session\n", ew, eh, wantW, wantH);
            return;
        }
    }
    unsigned long long n{}, late{};
    paceQuery(n, late);
    const unsigned long long frames = framesQuery();
    if (aLastTick) {
        const double secs = (now - aLastTick) / 1000.0, hz = hzQuery();   // TargetHz: half in Quality
        const unsigned long long dn = n - aLastNew, dl = late - aLastLate, df = frames - aLastFrames;
        const double gpuMs = gWinFrames > 0 ? gWinSum / gWinFrames : 0.0;
        if (hz > 0) {   // E070: target = % of this mode's frame time (TargetHz is half the headset rate in Quality)
            qualityLimits.gpuTargetMs = gpuQualityPct > 0 ? 1000.0 / hz * gpuQualityPct / 100.0 : 0.0;
            perfLimits.gpuTargetMs = gpuPerfPct > 0 ? 1000.0 / hz * gpuPerfPct / 100.0 : 0.0;
        }
        static int warm = 0;   // E070 (L2 e70-q130c): the first 20 s of gameplay carry scene-start hitches; not counted
        const bool running = hz > 0 && df >= 0.5 * hz * secs && dn > 0;
        if (running && warm < 2) ++warm;
        else if (running) {   // E070: was 0.8; a session far below the rate never counted
            const bool bad = dl * 50 > dn;   // > 2 % of the new images late
            ++adaptSession.windows; adaptSession.images += dn; adaptSession.late += dl;
            if (bad) ++adaptSession.lateWindows;
            adaptSession.AddGpu(gpuMs);
            const resadapt::Limits& l = adaptMode ? qualityLimits : perfLimits;
            const bool heavy = l.gpuTargetMs > 0 && gpuMs > l.gpuTargetMs;
            if (bad || heavy || adaptSession.windows % 6 == 1)
                Log("res-adapt: %s %d %%: window %d: %llu new images, %llu late%s; GPU %.1f ms per frame (target %.1f)%s; late windows %d, late images %.2f %% so far\n",
                    adaptMode ? "Quality" : "Performance", PctFor(liveScale), adaptSession.windows, dn, dl, bad ? " LATE" : "", gpuMs,
                    l.gpuTargetMs, heavy ? " OVER" : "", adaptSession.lateWindows, adaptSession.images ? 100.0 * adaptSession.late / adaptSession.images : 0.0);
        }
    }
    gWinSum = 0; gWinFrames = 0;
    aLastTick = now; aLastNew = n; aLastLate = late; aLastFrames = frames;
    resadapt::ModeState& cur = adaptMode ? adaptState.quality : adaptState.perf;
    const resadapt::Limits& lim = adaptMode ? qualityLimits : perfLimits;
    resadapt::ModeState now0 = cur; now0.scale = PctFor(liveScale);
    const resadapt::Decision d = resadapt::Decide(now0, adaptSession, lim);
    using resadapt::Kind;
    if (d.kind == Kind::None) return;
    adaptDecided = true;
    const char* mode = adaptMode ? "Quality" : "Performance";
    const double latePct = adaptSession.images ? 100.0 * adaptSession.late / adaptSession.images : 0.0;
    cur = d.next;
    // E070 (L4 play8): the panel switch Quality -> Performance -> Quality after the decision saved the old 130 % size
    // again (PctFor still returned it); the decided scale is now this session's value for that mode.
    if (adaptMode) qualityScale = d.next.scale; else autoScale = d.next.scale;
    switch (d.kind) {
    case Kind::GpuDown:
        Log("res-adapt: %s %d %% over the GPU budget (75th percentile %.1f ms per frame > target %.1f ms over %d windows; %.2f %% late images) -> next start %d %% (predicted %.1f ms)\n",
            mode, now0.scale, resadapt::GpuP75(adaptSession), lim.gpuTargetMs, adaptSession.gpuN, latePct, d.next.scale,
            resadapt::PredictGpu(resadapt::GpuP75(adaptSession), now0.scale, d.next.scale, lim.gpuFixedMs));
        break;
    case Kind::GpuHold:
        Log("res-adapt: %s %d %% good session %d (%d windows, %.2f %% late, GPU p75 %.1f ms); probe %d %% held: predicted %.1f ms > target %.1f\n",
            mode, now0.scale, d.next.good, adaptSession.windows, latePct, resadapt::GpuP75(adaptSession), now0.scale + lim.upStep,
            resadapt::PredictGpu(resadapt::GpuP75(adaptSession), now0.scale, now0.scale + lim.upStep, lim.gpuFixedMs), lim.gpuTargetMs);
        break;
    case Kind::Down:
        Log("res-adapt: %s %d %% too slow (%d of %d windows late, %.2f %% late images) -> next start %d %%\n", mode, now0.scale,
            adaptSession.lateWindows, adaptSession.windows, latePct, d.next.scale);
        break;
    case Kind::AtFloor:
        Log("res-adapt: %s %d %% too slow (%d of %d windows late) but at the floor %d %%; nothing lower\n", mode, now0.scale,
            adaptSession.lateWindows, adaptSession.windows, lim.min);
        break;
    case Kind::Up:
        Log("res-adapt: %s %d %% held the rate (%d windows, %.2f %% late images); good sessions reached -> next start %d %% (probe)\n",
            mode, now0.scale, adaptSession.windows, latePct, d.next.scale);
        break;
    case Kind::Blocked:
        Log("res-adapt: %s %d %% good session (%d windows, %.2f %% late); %d %% missed before, retry after %d good sessions (%d so far)\n",
            mode, now0.scale, adaptSession.windows, latePct, now0.scale + lim.upStep, lim.retryAfter, d.next.sinceFail);
        break;
    default:
        Log("res-adapt: %s %d %% good session %d of %d (%d windows, %.2f %% late images)%s\n", mode, now0.scale, d.next.good, lim.goodNeeded,
            adaptSession.windows, latePct, now0.scale >= lim.max ? "; at the maximum" : "");
        break;
    }
    SaveAdapt(d.next.scale);
}
ULONGLONG autoHoldUntil{}, autoLastTick{};
unsigned long long autoLastFrames{}, autoLastWaitUs{}, autoLastWaitN{};
int autoSlow{}, autoFast{};
void AutoStep()
{
    // E059: with EyeSizeAtStart the engine keeps the start size; an in-session Auto step would only cause three refused
    // rebuild hitches. Auto then = the start scale (VrAutoStartScale), chosen by measurement for 90 Hz.
    if (saveForNextStart) return;
    if (!framesQuery || !hzQuery || !waitQuery) return;
    const ULONGLONG now = GetTickCount64();
    if (now - autoLastTick < 1000) return;
    const unsigned long long frames = framesQuery();
    unsigned long long us{}, n{};
    waitQuery(us, n);
    const double secs = autoLastTick ? (now - autoLastTick) / 1000.0 : 0;
    const double rate = secs > 0 ? (frames - autoLastFrames) / secs : 0;
    const double waitMs = n > autoLastWaitN ? (us - autoLastWaitUs) / 1000.0 / static_cast<double>(n - autoLastWaitN) : 0;
    autoLastTick = now; autoLastFrames = frames; autoLastWaitUs = us; autoLastWaitN = n;
    const double hz = hzQuery();
    if (secs <= 0 || hz <= 0 || rate < 30 || now < autoHoldUntil) { autoSlow = autoFast = 0; return; }
    if (rate < 0.9 * hz) { ++autoSlow; autoFast = 0; } else if (rate >= 0.97 * hz && waitMs >= 3.0) { ++autoFast; autoSlow = 0; } else { autoSlow = autoFast = 0; }
    int next = autoScale;
    if (autoSlow >= 3 && autoScale > 50) next = autoScale - 10 < 50 ? 50 : autoScale - 10;
    if (autoFast >= 15 && autoScale < 100) next = autoScale + 5 > 100 ? 100 : autoScale + 5;
    if (next == autoScale) return;
    Log("render-size: Auto %d %% -> %d %% (%.1f fps of %.1f Hz, wait %.2f ms)\n", autoScale, next, rate, hz, waitMs);
    autoScale = next; autoSlow = autoFast = 0; autoHoldUntil = now + 6000;
    const rsize::Size size = rsize::FromRecommended(liveRecW, liveRecH, ScaleFor(0, autoScale), liveAspect);
    wantW = size.width; wantH = size.height;
}

DWORD WINAPI Watch(LPVOID)
{
    Find f{GetCurrentProcessId(), nullptr, 0};
    for (int i = 0; i < 600 && !f.best; ++i) { Sleep(500); EnumWindows(EnumProc, reinterpret_cast<LPARAM>(&f)); }
    if (!f.best) { Log("winsize: game window never appeared\n"); return 0; }
    window = f.best;
    {   // E062: park the real cursor while the window extends past the desktop (needs the GetCursorPos import hook)
        const auto ini = logPath.parent_path() / L"RaptureVR.ini";
        if (GetPrivateProfileIntW(L"RaptureVR", L"MenuCursorPark", 1, ini.c_str())) {
            const bool hooked = menuptr::Arm(logPath);
            menuptr::SetWindow(window);
            menuptr::EnablePark(hooked);
            Log("winsize: menu cursor park %s (MenuCursorPark=1)\n", hooked ? "on" : "refused (GetCursorPos hook unavailable)");
        }
    }
    if (runtimeQuery) {
        // The XR instance/system exist only after the first stereo Present (xr_screen), i.e. after the engine has
        // created its renderer at the game.cfg size; the size is therefore applied as a resize (D030).
        unsigned recW{}, recH{};
        const DWORD start = GetTickCount();
        while (!runtimeQuery(recW, recH) && GetTickCount() - start < 180000) Sleep(250);
        if (!recW || !recH) { Log("render-size: runtime recommendation not available after 180 s; keeping the game's size\n"); return 0; }
        double aspect = 16.0 / 9.0;
        bool fovAspect = false;
        if (aspectQuery) {
            const DWORD a0 = GetTickCount();
            while (!(fovAspect = aspectQuery(aspect)) && GetTickCount() - a0 < 20000) Sleep(250);
            if (!fovAspect) { aspect = 16.0 / 9.0; Log("render-size: FOV aspect not available after 20 s; 16:9\n"); }
        }
        liveRecW = recW; liveRecH = recH; liveAspect = aspect;
        liveScale = vrsettings::RenderScalePercent();
        autoScale = 85;   // E051: Auto starts at 85 %
        {   // E059: VrAutoStartScale (50..100) overrides the Auto start
            const auto ini = logPath.parent_path() / L"RaptureVR.ini";
            const int startPct = static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"VrAutoStartScale", 85, ini.c_str()));
            if (startPct >= 50 && startPct <= 100) autoScale = startPct;
            const int q = static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"VrQualityScale", 120, ini.c_str()));
            if (q >= 50 && q <= 200) qualityScale = q;
            // E062 res-adapt: limits from the INI, saved scales from res-adapt.txt (same profile rule as eye-size.txt).
            auto rd = [&](const wchar_t* key, int def) { return static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", key, def, ini.c_str())); };
            adaptOn = rd(L"ResAdapt", 1) != 0;
            perfLimits = {rd(L"ResAdaptPerfMin", 70), rd(L"ResAdaptPerfMax", 100), rd(L"ResAdaptUpStep", 10), rd(L"ResAdaptDownStep", 10),
                          rd(L"ResAdaptGoodSessions", 2), rd(L"ResAdaptRetryAfter", 5)};
            qualityLimits = perfLimits;
            qualityLimits.min = rd(L"ResAdaptQualityMin", 100); qualityLimits.max = rd(L"ResAdaptQualityMax", 150);
            // E070 GPU budget: % of the mode's frame time (Quality 2 periods); Performance off by default (its GPU
            // timestamps can include the paced CPU, E061; play8 had no Performance session at its own size).
            {
                gpuQualityPct = rd(L"ResAdaptGpuQualityPct", 83); gpuPerfPct = rd(L"ResAdaptGpuPerfPct", 0);
                gpuFixedMs = rd(L"ResAdaptGpuFixedTenthMs", 30) / 10.0;
                qualityLimits.gpuFixedMs = perfLimits.gpuFixedMs = gpuFixedMs;
                guardOn = rd(L"PerfGuard", 1) != 0;
                guardHotPct = rd(L"PerfGuardHotPct", 92); guardCalmPct = rd(L"PerfGuardCalmPct", 75);
                Log("res-adapt: GPU budget Quality %d %% of the frame time (2 periods), Performance %d %% (0 = off), fixed part %.1f ms; perf guard %s (foveation rings over %.0f %% / back under %.0f %% of the frame budget)\n",
                    gpuQualityPct, gpuPerfPct, gpuFixedMs, guardOn ? "on" : "off (PerfGuard=0)", guardHotPct, guardCalmPct);
            }
            if (adaptOn) {
                adaptState = resadapt::Parse(gamecfg::LoadResAdaptText());
                if (adaptState.profile < gamecfg::EyeSizeCacheProfile()) adaptState = resadapt::State{};
                adaptState.profile = gamecfg::EyeSizeCacheProfile();
                autoScale = resadapt::StartScale(adaptState.perf, autoScale, perfLimits);
                qualityScale = resadapt::StartScale(adaptState.quality, qualityScale, qualityLimits);
                adaptState.perf.scale = autoScale; adaptState.quality.scale = qualityScale;
                adaptMode = liveScale == 0 ? 0 : liveScale == vrsettings::RenderScaleQuality ? 1 : -1;
            }
            Log("res-adapt: %s; start Performance %d %% (%d..%d), Quality %d %% (%d..%d); this start: %s\n", adaptOn ? "on" : "off (ResAdapt=0)",
                autoScale, perfLimits.min, perfLimits.max, qualityScale, qualityLimits.min, qualityLimits.max,
                liveScale == 0 ? "Performance" : liveScale == vrsettings::RenderScaleQuality ? "Quality" : "fixed size (no adapt)");
        }
        runtimeScale = ScaleFor(liveScale, PctFor(liveScale));   // E069: x overscan of the mode
        const rsize::Size size = rsize::FromRecommended(recW, recH, runtimeScale, aspect);
        wantW = size.width; wantH = size.height;
        Log("render-size: source=runtime recommended %ux%u per eye, RenderScale=%.2f, aspect %.3f (%s) -> %dx%d (same pixel count x scale^2) after %lu ms\n",
            recW, recH, runtimeScale, aspect, fovAspect ? "rendered FOV, square pixels" : "16:9", wantW, wantH, GetTickCount() - start);
        if (saveForNextStart) { gamecfg::SaveEyeSize(wantW, wantH); Log("eye-size: %dx%d saved for the next start (game.cfg before the engine reads it, E059)\n", wantW, wantH); }
    }
    originalProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(Proc)));
    RECT rc{};
    GetClientRect(window, &rc);
    Log("winsize: window thread %lu, early max-track subclass %s, CreateWindowEx calls seen %ld\n", GetWindowThreadProcessId(window, nullptr), earlyWindow == window ? "on this window" : earlyWindow ? "on another window" : "none", createCalls.load());
    Log("winsize: window %p client %ldx%ld; allowing %dx%d (subclassed=%d)\n", window, rc.right, rc.bottom, wantW, wantH, originalProc != nullptr);
    int lastCw = -1, lastCh = -1, lastVw = -1, lastVh = -1, attempts = 0;
    DWORD lastAttempt = GetTickCount();
    // E047: for the whole process (L4 play2: the old 20-minute loop and 3 attempts per process left the eyes at the
    // game's 1920x1080 after the second visit to the Options menu, which re-applies its own resolution).
    for (;;) {
        Sleep(500);
        // E050: the VR panel changes the resolution live (vrsettings::RenderScalePercent).
        // E053: a panel change is applied only in gameplay (projection frames running). L4 play5: resized in the pause
        // menu, the engine did not rebuild its eye targets there and XR got no eyes (black) after 115 -> 100 %.
        static unsigned long long gateFrames{};
        static ULONGLONG gateTick{};
        bool inGameplay = true;
        if (framesQuery) {
            const ULONGLONG t = GetTickCount64();
            const unsigned long long fr = framesQuery();
            if (!gateTick || t - gateTick >= 1000) { inGameplay = fr - gateFrames >= 30; gateFrames = fr; gateTick = t; }
            else inGameplay = false;
        }
        if (liveRecW && vrsettings::RenderScalePercent() != liveScale && inGameplay) {
            liveScale = vrsettings::RenderScalePercent();
            adaptDecided = true;   // E062: this session's windows belong to the start mode/size; no decision after a change
            const int pct = PctFor(liveScale);
            const rsize::Size size = rsize::FromRecommended(liveRecW, liveRecH, ScaleFor(liveScale, pct), liveAspect);
            wantW = size.width; wantH = size.height; attempts = 0; lastAttempt = 0; autoHoldUntil = GetTickCount64() + 6000;
            Log("render-size: VR panel resolution %s %d %% -> %dx%d\n", liveScale == 0 ? "Performance, starting at" : liveScale == vrsettings::RenderScaleQuality ? "Quality (half rate)" : "", pct, wantW, wantH);
            if (saveForNextStart) { gamecfg::SaveEyeSize(wantW, wantH); Log("eye-size: %dx%d saved for the next start (in-session size changes are rebuilt to the start size, E059)\n", wantW, wantH); }
        }
        if (liveRecW && liveScale == 0) AutoStep();
        if (liveRecW) GpuSample();
        if (liveRecW) AdaptStep();
        GetClientRect(window, &rc);
        void* vw = CVar("r_Width");
        void* vh = CVar("r_Height");
        const int cw = rc.right, ch = rc.bottom, w = GetI(vw), h = GetI(vh);
        if (cw != lastCw || ch != lastCh || w != lastVw || h != lastVh) {
            Log("winsize: client %dx%d r_Width=%d r_Height=%d (WM_SIZE %ld last %ldx%ld, minmax %ld)\n",
                cw, ch, w, h, sizeMessages.load(), lastSizeW.load(), lastSizeH.load(), minMaxCalls.load());
            lastCw = cw; lastCh = ch; lastVw = w; lastVh = h;
        }
        // E059: the real eye image size (what the engine renders and XR submits), logged on every change. The engine
        // keeps its eye targets at the size game.cfg had at start: an r_Width request later is rebuilt back to it
        // (L2 e57-base1, e58-plain1: three requests, three rebuilds at 2560x1440, each a no-eyes hitch). After three
        // refused requests for one wanted size no more are made (no hitches); the size applies at the next start.
        static unsigned lastEw{}, lastEh{};
        static int refusedW{}, refusedH{};
        unsigned ew{}, eh{};
        if (eyeQuery && eyeQuery(ew, eh) && (ew != lastEw || eh != lastEh)) {
            Log("eye-size: real eye images %ux%u, wanted %dx%d (%s) tick=%llu\n", ew, eh, wantW, wantH,
                static_cast<int>(ew) == wantW && static_cast<int>(eh) == wantH ? "match" : "MISMATCH", GetTickCount64());
            lastEw = ew; lastEh = eh;
        }
        const bool realMismatch = ew && eh && (static_cast<int>(ew) != wantW || static_cast<int>(eh) != wantH);
        if (refusedW && (refusedW != wantW || refusedH != wantH)) { refusedW = refusedH = 0; attempts = 0; }
        if (attempts >= 3 && realMismatch && !refusedW && GetTickCount() - lastAttempt > 3000) {
            refusedW = wantW; refusedH = wantH;
            Log("eye-size: engine kept %ux%u after 3 requests for %dx%d; no more requests (applies at the next start%s)\n",
                ew, eh, wantW, wantH, saveForNextStart ? ", saved" : "; EyeSizeAtStart=0");
        }
        // Any difference (also larger: a lower SteamVR slider than the size game.cfg kept from the last run).
        const bool small = (cw != wantW || ch != wantH || (w > 0 && w != wantW) || (h > 0 && h != wantH) || realMismatch) && !refusedW;
        if (!small && !refusedW) attempts = 0;   // reached: the next mismatch (Options applied) gets fresh attempts
        if (small && vw && vh && attempts < 3 && GetTickCount() - lastAttempt > 3000) {
            ++attempts; lastAttempt = GetTickCount();
            int ow, oh;
            OuterFor(wantW, wantH, ow, oh);
            SetWindowPos(window, nullptr, 0, 0, ow, oh, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            SetI(vw, wantW); SetI(vh, wantH);
            GetClientRect(window, &rc);
            Log("winsize: re-request %d: set window %dx%d and r_Width/r_Height -> now client %ldx%ld r_Width=%d r_Height=%d\n",
                attempts, ow, oh, rc.right, rc.bottom, GetI(vw), GetI(vh));
        }
    }
}
}

namespace {
// E062 early max-track hook (see window_size.h).
int earlyW{}, earlyH{};
HHOOK earlyHook{};
WNDPROC earlyOriginal{};
std::atomic<long> earlyMinMax{0};
std::filesystem::path earlyLog;
LRESULT CALLBACK EarlyProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    const LRESULT result = CallWindowProcW(earlyOriginal, hwnd, message, wParam, lParam);
    if (message == WM_GETMINMAXINFO && earlyW > 0) {
        RECT r{0, 0, earlyW, earlyH};
        AdjustWindowRectEx(&r, static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE)), FALSE, static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE)));
        // Style bits may not be set yet during creation: one caption + thick frame of slack.
        const LONG ow = r.right - r.left + 32, oh = r.bottom - r.top + 64;
        auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
        if (info->ptMaxTrackSize.x < ow) info->ptMaxTrackSize.x = ow;
        if (info->ptMaxTrackSize.y < oh) info->ptMaxTrackSize.y = oh;
        if (info->ptMaxSize.x < ow) info->ptMaxSize.x = ow;
        if (info->ptMaxSize.y < oh) info->ptMaxSize.y = oh;
        ++earlyMinMax;
        return 0;
    }
    return result;
}
LRESULT CALLBACK EarlyCbt(int code, WPARAM wParam, LPARAM lParam)
{
    if (code == HCBT_CREATEWND && !earlyWindow) {
        const auto* create = reinterpret_cast<CBT_CREATEWNDW*>(lParam)->lpcs;
        const HWND hwnd = reinterpret_cast<HWND>(wParam);
        if (create && !(create->style & WS_CHILD) && !create->hwndParent && create->cx >= 640) {
            earlyWindow = hwnd;
            earlyOriginal = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(EarlyProc)));
            FILE* file{};
            if (!_wfopen_s(&file, earlyLog.c_str(), L"a") && file) {
                fprintf(file, "winsize: early max-track: window %p created %dx%d style 0x%08lX thread %lu, subclassed=%d (track size raised for %dx%d client)\n",
                        static_cast<void*>(hwnd), create->cx, create->cy, static_cast<unsigned long>(create->style), GetCurrentThreadId(),
                        earlyOriginal != nullptr, earlyW, earlyH);
                fclose(file);
            }
        }
    }
    return CallNextHookEx(earlyHook, code, wParam, lParam);
}
}

void SetFrameGenGpuQuery(bool (*query)(double&, unsigned&)) { fgGpuQuery = query; }
void SetPaceQuery(void (*query)(unsigned long long&, unsigned long long&)) { paceQuery = query; }

namespace {
// e62-q130a: a CBT hook on the initial thread never saw the window (another thread creates it). The exe's imports of
// CreateWindowExW/A are swapped instead (verified original address, as menu_pointer does for GetCursorPos); the wrapper
// puts the CBT hook on the thread that is creating a window, for the duration of the call only.
using CreateWFn = HWND(WINAPI*)(DWORD, LPCWSTR, LPCWSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
using CreateAFn = HWND(WINAPI*)(DWORD, LPCSTR, LPCSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
CreateWFn realCreateW{};
CreateAFn realCreateA{};
HHOOK HookThisThread() { ++createCalls; return earlyWindow ? nullptr : SetWindowsHookExW(WH_CBT, EarlyCbt, nullptr, GetCurrentThreadId()); }
HWND WINAPI HookCreateW(DWORD ex, LPCWSTR cls, LPCWSTR name, DWORD style, int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE inst, LPVOID param)
{
    const HHOOK hook = HookThisThread();
    if (hook) earlyHook = hook;
    const HWND r = realCreateW(ex, cls, name, style, x, y, w, h, parent, menu, inst, param);
    if (hook) UnhookWindowsHookEx(hook);
    return r;
}
HWND WINAPI HookCreateA(DWORD ex, LPCSTR cls, LPCSTR name, DWORD style, int x, int y, int w, int h, HWND parent, HMENU menu, HINSTANCE inst, LPVOID param)
{
    const HHOOK hook = HookThisThread();
    if (hook) earlyHook = hook;
    const HWND r = realCreateA(ex, cls, name, style, x, y, w, h, parent, menu, inst, param);
    if (hook) UnhookWindowsHookEx(hook);
    return r;
}
bool Swap(const char* name, void* real, void* hook)
{
    void** slot = menuptr::FindImportSlot(GetModuleHandleW(nullptr), "user32.dll", name, real);
    if (!slot) return false;
    DWORD old{};
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    const bool ok = InterlockedCompareExchangePointer(slot, hook, real) == real;
    VirtualProtect(slot, sizeof(void*), old, &old);
    return ok;
}
DWORD WINAPI EarlyImportThread(LPVOID)
{
    // The import table is usable once the game's protection has unpacked it; poll briefly until the slots verify.
    bool w = false, a = false;
    const DWORD start = GetTickCount();
    while (!(w && a) && GetTickCount() - start < 60000 && !earlyWindow) {
        if (!w) w = Swap("CreateWindowExW", reinterpret_cast<void*>(realCreateW), reinterpret_cast<void*>(&HookCreateW));
        if (!a) a = Swap("CreateWindowExA", reinterpret_cast<void*>(realCreateA), reinterpret_cast<void*>(&HookCreateA));
        if (w || a) { if (GetTickCount() - start > 50) break; }   // one found; give the other 50 ms
        Sleep(1);
    }
    Log("winsize: early max-track for %dx%d: exe imports CreateWindowExW %s, CreateWindowExA %s after %lu ms\n", earlyW, earlyH,
        w ? "hooked" : "not found", a ? "hooked" : "not found", GetTickCount() - start);
    return 0;
}
}

bool ArmEarlyMaxTrack(const std::filesystem::path& log, int width, int height, unsigned long)
{
    earlyLog = log; logPath = log; earlyW = width; earlyH = height;
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (!user32) user32 = LoadLibraryW(L"user32.dll");
    realCreateW = user32 ? reinterpret_cast<CreateWFn>(GetProcAddress(user32, "CreateWindowExW")) : nullptr;
    realCreateA = user32 ? reinterpret_cast<CreateAFn>(GetProcAddress(user32, "CreateWindowExA")) : nullptr;
    if (!realCreateW || !realCreateA) { Log("winsize: early max-track: user32 CreateWindowEx missing; refused\n"); return false; }
    if (HANDLE t = CreateThread(nullptr, 0, EarlyImportThread, nullptr, 0, nullptr)) { CloseHandle(t); return true; }
    return false;
}

void Arm(const std::filesystem::path& log, int width, int height)
{
    logPath = log;
    wantW = width; wantH = height;
    if (width < 64 || height < 64) return;
    Log("render-size: source=ini ForceRenderWidth/ForceRenderHeight %dx%d (explicit override)\n", width, height);
    if (HANDLE thread = CreateThread(nullptr, 0, Watch, nullptr, 0, nullptr)) CloseHandle(thread);
}

void ArmFromRuntime(const std::filesystem::path& log, double scale, bool (*query)(unsigned&, unsigned&), bool (*aspect)(double&),
                    unsigned long long (*frames)(), double (*hz)(), void (*wait)(unsigned long long&, unsigned long long&),
                    bool (*eyeSize)(unsigned&, unsigned&), bool saveSize)
{
    eyeQuery = eyeSize; saveForNextStart = saveSize;
    logPath = log;
    if (!query) return;
    runtimeQuery = query;
    aspectQuery = aspect;
    framesQuery = frames; hzQuery = hz; waitQuery = wait;
    runtimeScale = scale;
    if (HANDLE thread = CreateThread(nullptr, 0, Watch, nullptr, 0, nullptr)) CloseHandle(thread);
}
}
