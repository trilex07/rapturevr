// See cvar_ab.h.
#include "cvar_ab.h"
#include "vr_settings.h"
#include "game_cfg.h"
#include <Windows.h>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#ifdef RAPTURE_OPENXR
#include "xr_screen.h"
#endif

namespace cvarab {
namespace {
constexpr std::uintptr_t rvaConsoleGlobal = 0x1EBCDA8;   // IConsole* (E023)
std::filesystem::path logPath;

void Log(const char* format, ...)
{
    FILE* file{};
    if (_wfopen_s(&file, logPath.c_str(), L"a") || !file) return;
    va_list arguments;
    va_start(arguments, format);
    vfprintf(file, format, arguments);
    va_end(arguments);
    fclose(file);
}

// IConsole::GetCVar +0xB8; ICVar::GetIVal +0x10, GetFVal +0x20, Set(int) +0x38 (seen in live code, E023/E024).
void* GetCVar(const char* name)
{
    void* console{};
    std::memcpy(&console, reinterpret_cast<const std::uint8_t*>(GetModuleHandleW(nullptr)) + rvaConsoleGlobal, 8);
    if (!console) return nullptr;
    using Fn = void*(__fastcall*)(void*, const char*);
    return (*reinterpret_cast<Fn**>(console))[0xB8 / 8](console, name);
}
float GetF(void* var) { using Fn = float(__fastcall*)(void*); return reinterpret_cast<Fn>((*reinterpret_cast<void***>(var))[0x20 / 8])(var); }
void SetI(void* var, int v) { using Fn = void(__fastcall*)(void*, int); reinterpret_cast<Fn>((*reinterpret_cast<void***>(var))[0x38 / 8])(var, v); }
// ICVar::Set(float) at +0x40, confirmed by read-back on cl_fov (E023 e23-vr6).
void SetF(void* var, float v) { using Fn = void(__fastcall*)(void*, float); reinterpret_cast<Fn>((*reinterpret_cast<void***>(var))[0x40 / 8])(var, v); }

bool captureAfterStep = true;   // E057: CvarAbCapture=0 = no eye capture after a step (in-run perf A/B, no readback stall)
int maxSteps = 32;

DWORD WINAPI Poll(LPVOID)
{
    wchar_t local[MAX_PATH]{};
    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH)) return 0;
    const auto request = std::filesystem::path(local) / L"RaptureVR" / L"captures" / (L"cvarab-" + std::to_wstring(GetCurrentProcessId()) + L".req");
    for (int steps = 0; steps < maxSteps;) {
        Sleep(200);
        std::error_code error;
        if (!std::filesystem::exists(request, error)) continue;
        char line[128]{};
        if (FILE* file{}; !_wfopen_s(&file, request.c_str(), L"r") && file) {
            if (!fgets(line, sizeof line, file)) line[0] = 0;
            fclose(file);
        }
        std::filesystem::remove(request, error);
        ++steps;
        char name[64]{};
        int value{};
        if (sscanf_s(line, "%63s %d", name, static_cast<unsigned>(sizeof name), &value) != 2) {
            if (!std::strncmp(line, "capture", 7)) {
#ifdef RAPTURE_OPENXR
                xrdiag::RequestCapture();
#endif
                Log("cvarab: capture requested tick=%llu\n", GetTickCount64());
            } else Log("cvarab: unreadable request '%s'\n", line);
            continue;
        }
        void* var = GetCVar(name);
        if (!var) { Log("cvarab: %s not found\n", name); continue; }
        const float before = GetF(var);
        SetI(var, value);
        const float after = GetF(var);
        Log("cvarab: %s %g -> %g (requested %d)%s tick=%llu\n", name, before, after, value,
            after == static_cast<float>(value) ? "" : " NOT applied", GetTickCount64());
        if (!captureAfterStep) continue;
        Sleep(1500);   // let the change reach the rendered frames
#ifdef RAPTURE_OPENXR
        xrdiag::RequestCapture();
#endif
        Log("cvarab: capture requested after %s=%d tick=%llu\n", name, value, GetTickCount64());
    }
    return 0;
}
}

int maxSpec = 0;   // E043: 0 = no cap; else sys_spec_* above it are held at it
int sharpenPercent = -1;   // E043: < 0 = leave r_Sharpening alone; else held at percent/100

// E043: L4 play1 ended in an NVIDIA TDR (see the guard below; the cap is applied only while the GPU is behind) (nvlddmkm 153, DXGI_ERROR_DEVICE_HUNG) ~40 s after the user raised
// sys_spec_Shadows/ObjectDetail/Texture to 4 at 3600x2024 per eye; stereo was verified only up to 2 (E038 gfxopt4).
// The cap is not proven to prevent the hang; it keeps the VR path inside the measured range.
const char* const specNames[] = {"sys_spec", "sys_spec_Shadows", "sys_spec_ObjectDetail", "sys_spec_Texture", "sys_spec_Shading",
                                 "sys_spec_PostProcessing", "sys_spec_GameEffects", "sys_spec_Particles", "sys_spec_Water"};

// E043 (user, after play1): sys_spec up to 4 is allowed; the guard lowers sys_spec / sys_spec_* above maxSpec to
// maxSpec only when the GPU does not keep up: head-tracked projection frames below guardShare x the headset refresh
// rate (xrdiag::DisplayHz: 72/90/120 Hz; user: Quest / Steam Frame run at 72 Hz) for guardSeconds in a row
// while in gameplay (>= 30 projection frames/s). Counted once per second from xr_screen. Not a TDR detector.
constexpr double guardShare = 0.9;
constexpr int guardSeconds = 5;
bool SpecsAbove()
{
    for (const char* name : specNames)
        if (void* var = GetCVar(name); var && GetF(var) > static_cast<float>(maxSpec)) return true;
    return false;
}
bool GpuBehind()
{
#ifdef RAPTURE_OPENXR
    static unsigned long long lastFrames{};
    static ULONGLONG lastTick{};
    static int slow{};
    const ULONGLONG now = GetTickCount64();
    if (!lastTick) { lastTick = now; lastFrames = xrdiag::ProjectedFrames(); return false; }
    if (now - lastTick < 1000) return slow >= guardSeconds;
    const unsigned long long frames = xrdiag::ProjectedFrames();
    const double rate = (frames - lastFrames) * 1000.0 / static_cast<double>(now - lastTick);
    lastFrames = frames; lastTick = now;
    const double hz = xrdiag::TargetHz();   // E060: half rate in the Quality mode
    const double limit = hz > 0 ? guardShare * hz : 0.0;
    if (limit > 0 && rate >= 30.0 && rate < limit) ++slow; else slow = 0;
    if (slow == guardSeconds) Log("spec-guard: %d s below %.1f fps (%.0f %% of %.1f Hz) in gameplay (last %.1f fps)\n", guardSeconds, limit, guardShare * 100, hz, rate);
    return slow >= guardSeconds;
#else
    return false;
#endif
}

void CapSpecs(unsigned& overrides)
{
    if (maxSpec <= 0) return;
    const bool behind = GpuBehind();
    if (!behind || !SpecsAbove()) return;
    for (const char* name : specNames) {
        void* var = GetCVar(name);
        if (!var) continue;
        const float before = GetF(var);
        if (before <= static_cast<float>(maxSpec)) continue;
        SetI(var, maxSpec);
        gamecfg::NoteGuardLowered(name, static_cast<int>(before), maxSpec);   // B007: the saved value comes back at the next start
        ++overrides;
        Log("spec-guard: GPU behind, %s=%g -> %g (VrMaxGraphicsSpec=%d, E043) overrides=%u tick=%llu\n", name, before, GetF(var),
            maxSpec, overrides, GetTickCount64());
    }
}

void HoldSharpening(unsigned& overrides)
{
    const int live = vrsettings::SharpenPercent();   // E043: the VR panel changes it at runtime (file/INI at start)
    if (live >= 0) sharpenPercent = live;
    if (sharpenPercent < 0) return;
    void* var = GetCVar("r_Sharpening");
    if (!var) return;
    const float want = vrsettings::EngineSharpen() ? sharpenPercent / 100.f : 0.f;   // E069: own TAA sharpening instead (eye_aa)
    const float before = GetF(var);
    if (before > want - 0.005f && before < want + 0.005f) return;
    SetF(var, want);
    ++overrides;
    Log("sharpen: r_Sharpening %g -> %g (VrSharpening=%d, engine=%d, E043/E069) overrides=%u tick=%llu\n", before, GetF(var), sharpenPercent, vrsettings::EngineSharpen() ? 1 : 0, overrides,
        GetTickCount64());
}

DWORD WINAPI HoldAa(LPVOID)
{
    Sleep(5000);
    unsigned overrides = 0, specOverrides = 0, sharpenOverrides = 0;
    bool seen = false, aaGaveUp = false;
    for (;;) {
        Sleep(500);
        if (specOverrides < 200) CapSpecs(specOverrides);
        if (sharpenOverrides < 200) HoldSharpening(sharpenOverrides);
        if (aaGaveUp) continue;
        void* var = GetCVar("r_AntialiasingMode");
        if (!var) continue;
        if (!seen) { seen = true; Log("aa-hold: r_AntialiasingMode found, value %g tick=%llu\n", GetF(var), GetTickCount64()); }
        const float before = GetF(var);
        if (before == 0.f) continue;
        SetI(var, 0);
        const float after = GetF(var);
        ++overrides;
        Log("aa-hold: game set r_AntialiasingMode=%g -> held at %g (engine stereo eyes are black with AA, E038)%s overrides=%u tick=%llu\n",
            before, after, after == 0.f ? "" : " NOT applied", overrides, GetTickCount64());
        if (after != 0.f && overrides > 20) { Log("aa-hold: giving up, value does not stay at 0\n"); aaGaveUp = true; }
    }
}

void HoldAntialiasingOff(const std::filesystem::path& log, int maxGraphicsSpec, int sharpeningPercent)
{
    if (logPath.empty()) logPath = log;
    maxSpec = maxGraphicsSpec;
    sharpenPercent = sharpeningPercent > 100 ? 100 : sharpeningPercent;
    if (HANDLE thread = CreateThread(nullptr, 0, HoldAa, nullptr, 0, nullptr)) {
        CloseHandle(thread);
        Log("aa-hold: armed; r_AntialiasingMode is held at 0 on the VR camera path; sys_spec guard level %d (0 = off); sharpening %d %% (-1 = game value)\n", maxSpec, sharpenPercent);
    }
}


void Arm(const std::filesystem::path& log)
{
    logPath = log;
    const auto ini = log.parent_path() / L"RaptureVR.ini";
    captureAfterStep = GetPrivateProfileIntW(L"RaptureVR", L"CvarAbCapture", 1, ini.c_str()) != 0;
    if (!captureAfterStep) maxSteps = 256;
    if (HANDLE thread = CreateThread(nullptr, 0, Poll, nullptr, 0, nullptr)) {
        CloseHandle(thread);
        Log("cvarab: armed; waiting for request files\n");
    }
}
}
