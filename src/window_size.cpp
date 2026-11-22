#include "vr_settings.h"
#include "window_size.h"
#include "render_size.h"
#include "game_cfg.h"
#include <windows.h>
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
    const rsize::Size size = rsize::FromRecommended(liveRecW, liveRecH, autoScale / 100.0, liveAspect);
    wantW = size.width; wantH = size.height;
}

DWORD WINAPI Watch(LPVOID)
{
    Find f{GetCurrentProcessId(), nullptr, 0};
    for (int i = 0; i < 600 && !f.best; ++i) { Sleep(500); EnumWindows(EnumProc, reinterpret_cast<LPARAM>(&f)); }
    if (!f.best) { Log("winsize: game window never appeared\n"); return 0; }
    window = f.best;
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
        }
        runtimeScale = PctFor(liveScale) / 100.0;
        const rsize::Size size = rsize::FromRecommended(recW, recH, runtimeScale, aspect);
        wantW = size.width; wantH = size.height;
        Log("render-size: source=runtime recommended %ux%u per eye, RenderScale=%.2f, aspect %.3f (%s) -> %dx%d (same pixel count x scale^2) after %lu ms\n",
            recW, recH, runtimeScale, aspect, fovAspect ? "rendered FOV, square pixels" : "16:9", wantW, wantH, GetTickCount() - start);
        if (saveForNextStart) { gamecfg::SaveEyeSize(wantW, wantH); Log("eye-size: %dx%d saved for the next start (game.cfg before the engine reads it, E059)\n", wantW, wantH); }
    }
    originalProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(Proc)));
    RECT rc{};
    GetClientRect(window, &rc);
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
            const int pct = PctFor(liveScale);
            const rsize::Size size = rsize::FromRecommended(liveRecW, liveRecH, pct / 100.0, liveAspect);
            wantW = size.width; wantH = size.height; attempts = 0; lastAttempt = 0; autoHoldUntil = GetTickCount64() + 6000;
            Log("render-size: VR panel resolution %s %d %% -> %dx%d\n", liveScale == 0 ? "Performance, starting at" : liveScale == vrsettings::RenderScaleQuality ? "Quality (half rate)" : "", pct, wantW, wantH);
            if (saveForNextStart) { gamecfg::SaveEyeSize(wantW, wantH); Log("eye-size: %dx%d saved for the next start (in-session size changes are rebuilt to the start size, E059)\n", wantW, wantH); }
        }
        if (liveRecW && liveScale == 0) AutoStep();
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
