// See cvar_ab.h.
#include "cvar_ab.h"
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

DWORD WINAPI Poll(LPVOID)
{
    wchar_t local[MAX_PATH]{};
    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH)) return 0;
    const auto request = std::filesystem::path(local) / L"RaptureVR" / L"captures" / (L"cvarab-" + std::to_wstring(GetCurrentProcessId()) + L".req");
    for (int steps = 0; steps < 32;) {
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
        Sleep(1500);   // let the change reach the rendered frames
#ifdef RAPTURE_OPENXR
        xrdiag::RequestCapture();
#endif
        Log("cvarab: capture requested after %s=%d tick=%llu\n", name, value, GetTickCount64());
    }
    return 0;
}
}

DWORD WINAPI HoldAa(LPVOID)
{
    Sleep(5000);
    unsigned overrides = 0;
    bool seen = false;
    for (;;) {
        Sleep(500);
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
        if (after != 0.f && overrides > 20) { Log("aa-hold: giving up, value does not stay at 0\n"); return 0; }
    }
}

void HoldAntialiasingOff(const std::filesystem::path& log)
{
    if (logPath.empty()) logPath = log;
    if (HANDLE thread = CreateThread(nullptr, 0, HoldAa, nullptr, 0, nullptr)) {
        CloseHandle(thread);
        Log("aa-hold: armed; r_AntialiasingMode is held at 0 on the VR camera path\n");
    }
}


void Arm(const std::filesystem::path& log)
{
    logPath = log;
    if (HANDLE thread = CreateThread(nullptr, 0, Poll, nullptr, 0, nullptr)) {
        CloseHandle(thread);
        Log("cvarab: armed; waiting for request files\n");
    }
}
}
