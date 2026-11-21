#include "vr_settings.h"
#include "window_size.h"
#include "render_size.h"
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
        runtimeScale = liveScale / 100.0;
        const rsize::Size size = rsize::FromRecommended(recW, recH, runtimeScale, aspect);
        wantW = size.width; wantH = size.height;
        Log("render-size: source=runtime recommended %ux%u per eye, RenderScale=%.2f, aspect %.3f (%s) -> %dx%d (same pixel count x scale^2) after %lu ms\n",
            recW, recH, runtimeScale, aspect, fovAspect ? "rendered FOV, square pixels" : "16:9", wantW, wantH, GetTickCount() - start);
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
        if (liveRecW && vrsettings::RenderScalePercent() != liveScale) {
            liveScale = vrsettings::RenderScalePercent();
            const rsize::Size size = rsize::FromRecommended(liveRecW, liveRecH, liveScale / 100.0, liveAspect);
            wantW = size.width; wantH = size.height; attempts = 0; lastAttempt = 0;
            Log("render-size: VR panel resolution %d %% -> %dx%d\n", liveScale, wantW, wantH);
        }
        GetClientRect(window, &rc);
        void* vw = CVar("r_Width");
        void* vh = CVar("r_Height");
        const int cw = rc.right, ch = rc.bottom, w = GetI(vw), h = GetI(vh);
        if (cw != lastCw || ch != lastCh || w != lastVw || h != lastVh) {
            Log("winsize: client %dx%d r_Width=%d r_Height=%d (WM_SIZE %ld last %ldx%ld, minmax %ld)\n",
                cw, ch, w, h, sizeMessages.load(), lastSizeW.load(), lastSizeH.load(), minMaxCalls.load());
            lastCw = cw; lastCh = ch; lastVw = w; lastVh = h;
        }
        // Any difference (also larger: a lower SteamVR slider than the size game.cfg kept from the last run).
        const bool small = cw != wantW || ch != wantH || (w > 0 && w != wantW) || (h > 0 && h != wantH);
        if (!small) attempts = 0;   // reached: the next mismatch (Options applied) gets fresh attempts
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

void ArmFromRuntime(const std::filesystem::path& log, double scale, bool (*query)(unsigned&, unsigned&), bool (*aspect)(double&))
{
    logPath = log;
    if (!query) return;
    runtimeQuery = query;
    aspectQuery = aspect;
    runtimeScale = scale;
    if (HANDLE thread = CreateThread(nullptr, 0, Watch, nullptr, 0, nullptr)) CloseHandle(thread);
}
}
