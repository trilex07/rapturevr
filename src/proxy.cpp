// Diagnostic entry. No render hooks, camera writes, or XR initialization.
// One opt-in experiment (SafeMode=0 + StereoWrite*): sets the engine's own stereo variables.
#include <Windows.h>
#include <dinput.h>
#include "gfx_probe.h"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>

namespace {
HMODULE selfModule{};
std::once_flag realOnce, diagnosticOnce;
HMODULE realModule{};

FARPROC Resolve(const char* name)
{
    std::call_once(realOnce, [] {
        wchar_t directory[MAX_PATH]{};
        const UINT size = GetSystemDirectoryW(directory, MAX_PATH);
        if (size && size < MAX_PATH) {
            const auto path = std::filesystem::path(directory) / L"dinput8.dll";
            realModule = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        }
    });
    return realModule ? GetProcAddress(realModule, name) : nullptr;
}

// Read-only census of console-variable references in the running executable.
// The on-disk .text is encrypted by the store wrapper, so this can only be done
// in the live process. Logs RVAs and current values; writes nothing to the game.
struct Span { const std::uint8_t* begin{}; std::size_t size{}; };

bool IsRipLea(const std::uint8_t* p)
{
    return (p[0] == 0x48 || p[0] == 0x4C) && p[1] == 0x8D && (p[2] & 0xC7) == 0x05;
}

const std::uint8_t* RipTarget(const std::uint8_t* p)
{
    std::int32_t displacement{};
    std::memcpy(&displacement, p + 3, sizeof displacement);
    return p + 7 + displacement;
}

struct Image { const std::uint8_t* base{}; Span text, rdata, data; };

bool LoadImage(Image& image)
{
    image.base = reinterpret_cast<const std::uint8_t*>(GetModuleHandleW(nullptr));
    const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(image.base);
    const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(image.base + dos->e_lfanew);
    const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
        const Span span{image.base + section->VirtualAddress, section->Misc.VirtualSize};
        if (!std::memcmp(section->Name, ".text\0\0\0", 8)) image.text = span;
        else if (!std::memcmp(section->Name, ".rdata\0\0", 8)) image.rdata = span;
        else if (!std::memcmp(section->Name, ".data\0\0\0", 8)) image.data = span;
    }
    return image.text.size && image.rdata.size && image.data.size;
}

const std::uint8_t* FindString(const Image& image, const char* name)
{
    const std::size_t length = std::strlen(name) + 1;
    for (std::size_t i = 1; i + length <= image.rdata.size; ++i) {
        if (image.rdata.begin[i - 1] == 0 && !std::memcmp(image.rdata.begin + i, name, length))
            return image.rdata.begin + i;
    }
    return nullptr;
}

// A registration site loads the backing variable's address immediately before the
// name string. Returns the variable only if exactly one such site exists.
std::int32_t* FindRegisteredInt(const Image& image, const char* name)
{
    const std::uint8_t* string = FindString(image, name);
    if (!string) return nullptr;
    std::int32_t* found{};
    int sites = 0;
    for (std::size_t i = 7; i + 7 <= image.text.size; ++i) {
        const std::uint8_t* p = image.text.begin + i;
        if (!IsRipLea(p) || RipTarget(p) != string || !IsRipLea(p - 7)) continue;
        const std::uint8_t* variable = RipTarget(p - 7);
        if (variable < image.data.begin || variable + 4 > image.data.begin + image.data.size) continue;
        found = reinterpret_cast<std::int32_t*>(const_cast<std::uint8_t*>(variable));
        ++sites;
    }
    return sites == 1 ? found : nullptr;
}

// EXPERIMENT (Phase 1): set the engine's own stereo mode/output variables in the
// running process. Process memory only; nothing on disk changes. Refuses unless
// each variable is found unambiguously and still holds the engine default.
void StereoWriteProbe(FILE* file, int mode, int output, int deviceValue)
{
    Image image;
    if (!LoadImage(image)) { fprintf(file, "stereo-write: sections not found, refused\n"); return; }
    std::int32_t* device = FindRegisteredInt(image, "r_StereoDevice");
    std::int32_t* modeVar = FindRegisteredInt(image, "r_StereoMode");
    std::int32_t* outputVar = FindRegisteredInt(image, "r_StereoOutput");
    if (!device || !modeVar || !outputVar) {
        fprintf(file, "stereo-write: refused, variables not unambiguous (device=%d mode=%d output=%d)\n",
                device != nullptr, modeVar != nullptr, outputVar != nullptr);
        return;
    }
    fprintf(file, "stereo-write: before device=%d mode=%d output=%d\n", *device, *modeVar, *outputVar);
    if (*modeVar != 0 || *outputVar != 0) {
        fprintf(file, "stereo-write: refused, mode/output are not at default 0\n");
        return;
    }
    if (deviceValue >= 0) *device = deviceValue;   // startup-only in the engine; written late here on purpose
    *modeVar = mode;
    *outputVar = output;
    fprintf(file, "stereo-write: wrote mode=%d output=%d (device now %d). "
                  "A stored value is not proof the renderer honours it.\n", mode, output, *device);
}

// EXPERIMENT (Phase 1): live A/B of the engine stereo variables from the keyboard,
// so stereo can be switched on while a scene is already visible.
// F6 toggles configured mode/output <-> off, F7 cycles output 0..7, F8 cycles mode 0..2.
struct StereoKeys {
    std::int32_t* mode{};
    std::int32_t* output{};
    int onMode{}, onOutput{};
    DWORD captureEveryMs{};
    std::filesystem::path log;
};
StereoKeys stereoKeys;

DWORD WINAPI StereoKeyThread(LPVOID)
{
    bool down[4]{};
    const int keys[4] = {VK_F6, VK_F7, VK_F8, VK_F9};
    long lastPresents = gfx::PresentCount();
    DWORD lastTick = GetTickCount();
    const auto log = [&](const char* text, int a, int b, int c, int d) {
        FILE* file{};
        if (_wfopen_s(&file, stereoKeys.log.c_str(), L"a") || !file) return;
        const long presents = gfx::PresentCount();
        const DWORD tick = GetTickCount();
        // Presents since the previous key event: 0 over several seconds means nothing is shown.
        fprintf(file, "keys: tick=%lu %s mode %d->%d output %d->%d | presents=%ld (+%ld in %lu ms)\n", tick, text,
                a, b, c, d, presents, presents - lastPresents, tick - lastTick);
        lastPresents = presents;
        lastTick = tick;
        fclose(file);
    };
    DWORD lastAuto = GetTickCount();
    for (;;) {
        Sleep(30);
        if (stereoKeys.captureEveryMs && GetTickCount() - lastAuto >= stereoKeys.captureEveryMs) {
            lastAuto = GetTickCount();
            const int m = stereoKeys.mode ? *stereoKeys.mode : -1, o = stereoKeys.output ? *stereoKeys.output : -1;
            gfx::RequestCapture();
            log("auto capture", m, m, o, o);
        }
        DWORD owner{};
        GetWindowThreadProcessId(GetForegroundWindow(), &owner);
        if (owner != GetCurrentProcessId()) continue;
        for (int k = 0; k < 4; ++k) {
            const bool now = (GetAsyncKeyState(keys[k]) & 0x8000) != 0;
            const bool pressed = now && !down[k];
            down[k] = now;
            if (!pressed) continue;
            const bool haveStereo = stereoKeys.mode && stereoKeys.output;
            const int oldMode = haveStereo ? *stereoKeys.mode : -1;
            const int oldOutput = haveStereo ? *stereoKeys.output : -1;
            if (k == 3) {
                gfx::RequestCapture();
                log("F9 capture", oldMode, oldMode, oldOutput, oldOutput);
                continue;
            }
            if (!haveStereo) continue;
            if (k == 0) {
                const bool on = oldMode != 0;
                *stereoKeys.output = on ? 0 : stereoKeys.onOutput;
                *stereoKeys.mode = on ? 0 : stereoKeys.onMode;
            } else if (k == 1) {
                *stereoKeys.output = (oldOutput + 1) % 8;
            } else {
                *stereoKeys.mode = (oldMode + 1) % 3;
            }
            static const char* const labels[3] = {"F6 toggle", "F7 output", "F8 mode"};
            log(labels[k], oldMode, *stereoKeys.mode, oldOutput, *stereoKeys.output);
        }
    }
}

void StartKeys(FILE* file, const std::filesystem::path& log, bool stereo, int mode, int output)
{
    stereoKeys.log = log;
    if (stereo) {
        Image image;
        if (LoadImage(image)) {
            stereoKeys.mode = FindRegisteredInt(image, "r_StereoMode");
            stereoKeys.output = FindRegisteredInt(image, "r_StereoOutput");
        }
        if (!stereoKeys.mode || !stereoKeys.output) {
            stereoKeys.mode = stereoKeys.output = nullptr;
            fprintf(file, "keys: stereo keys refused, variables not unambiguous\n");
        }
        stereoKeys.onMode = mode;
        stereoKeys.onOutput = output;
    }
    const HANDLE thread = CreateThread(nullptr, 0, StereoKeyThread, nullptr, 0, nullptr);
    if (thread) CloseHandle(thread);
    fprintf(file, "keys: %s; stereo=%d (F6 toggles mode=%d output=%d, F7 output, F8 mode), F9 saves the presented frame\n",
            thread ? "armed" : "thread creation FAILED", stereoKeys.mode != nullptr, mode, output);
}

void CvarCensus(FILE* file)
{
    Image image;
    if (!LoadImage(image)) {
        fprintf(file, "census: sections not found, skipped\n");
        return;
    }
    const std::uint8_t* base = image.base;
    const Span text = image.text, rdata = image.rdata, data = image.data;
    // cl_fov and r_Fullscreen are controls: known-registered variables that the
    // scan must find, otherwise a zero for the stereo names means nothing.
    static const char* const names[] = {
        "cl_fov", "r_Fullscreen", "r_StereoDevice", "r_StereoMode", "r_StereoOutput",
        "r_StereoEyeDist", "r_StereoFlipEyes", "r_StereoStrength", "r_StereoScreenDist",
        "sys_CurrentHMDType", "g_stereoFrameworkEnable"};
    constexpr std::size_t count = sizeof names / sizeof names[0];
    const std::uint8_t* strings[count]{};
    for (std::size_t n = 0; n < count; ++n) {
        const std::size_t length = std::strlen(names[n]) + 1;
        for (std::size_t i = 1; i + length <= rdata.size; ++i) {
            if (rdata.begin[i - 1] == 0 && !std::memcmp(rdata.begin + i, names[n], length)) {
                strings[n] = rdata.begin + i;
                break;
            }
        }
    }
    int hits[count]{};
    for (std::size_t i = 0; i + 7 <= text.size; ++i) {
        const std::uint8_t* p = text.begin + i;
        if (!IsRipLea(p)) continue;
        const std::uint8_t* target = RipTarget(p);
        for (std::size_t n = 0; n < count; ++n) {
            if (!strings[n] || target != strings[n]) continue;
            if (++hits[n] > 4) break;
            fprintf(file, "census: %s xref rva=0x%llx\n", names[n],
                    static_cast<unsigned long long>(p - base));
            // Nearby RIP-relative operands into .data are candidate backing variables.
            const std::size_t from = i > 64 ? i - 64 : 0;
            const std::size_t to = i + 64 + 7 <= text.size ? i + 64 : text.size - 7;
            for (std::size_t j = from; j < to; ++j) {
                const std::uint8_t* q = text.begin + j;
                if (!IsRipLea(q)) continue;
                const std::uint8_t* variable = RipTarget(q);
                if (variable < data.begin || variable + 4 > data.begin + data.size) continue;
                std::int32_t asInt{};
                float asFloat{};
                std::memcpy(&asInt, variable, 4);
                std::memcpy(&asFloat, variable, 4);
                fprintf(file, "census:   near +%lld data rva=0x%llx int=%d float=%g\n",
                        static_cast<long long>(j) - static_cast<long long>(i),
                        static_cast<unsigned long long>(variable - base), asInt, asFloat);
            }
            break;
        }
    }
    for (std::size_t n = 0; n < count; ++n) {
        fprintf(file, "census: %s string=%s xrefs=%d%s\n", names[n], strings[n] ? "found" : "MISSING",
                hits[n] > 4 ? 4 : hits[n], hits[n] > 4 ? "+" : "");
    }
}

void Diagnose()
{
    std::call_once(diagnosticOnce, [] {
        // Called from an exported input function, after loader initialization.
        // Best-effort diagnostics must never prevent native input forwarding.
        try {
            wchar_t path[32768]{};
            const DWORD count = GetModuleFileNameW(selfModule, path, 32768);
            if (!count || count >= 32768) return;
            const auto folder = std::filesystem::path(path).parent_path();
            const auto ini = folder / L"RaptureVR.ini";
            const int safeMode = GetPrivateProfileIntW(L"RaptureVR", L"SafeMode", 1, ini.c_str());
            FILE* file{};
            if (_wfopen_s(&file, (folder / L"RaptureVR.log").c_str(), L"a") || !file) return;
            SYSTEMTIME now{};
            GetSystemTime(&now);
            fprintf(file, "%04u-%02u-%02uT%02u:%02u:%02uZ RaptureVR 0.0.6 diagnostic entry pid=%lu SafeMode=%d\n",
                    now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond,
                    GetCurrentProcessId(), safeMode);
            fprintf(file, "Native input forwarded; stereo/tracking NOT implemented. Experiments need SafeMode=0.\n");
            const wchar_t* names[] = {L"Rapture_Release.exe", L"d3d11.dll", L"dxgi.dll", L"openxr_loader.dll"};
            for (const auto name : names) {
                const HMODULE handle = GetModuleHandleW(name);
                fprintf(file, "module=%ls loaded=%d\n", name, handle != nullptr);
            }
            if (GetPrivateProfileIntW(L"RaptureVR", L"CvarCensus", 0, ini.c_str())) CvarCensus(file);
            const int stereoMode = GetPrivateProfileIntW(L"RaptureVR", L"StereoWriteMode", 0, ini.c_str());
            const int stereoOutput = GetPrivateProfileIntW(L"RaptureVR", L"StereoWriteOutput", 0, ini.c_str());
            const int atStart = GetPrivateProfileIntW(L"RaptureVR", L"StereoWriteAtStart", 0, ini.c_str());
            const int hotkeys = GetPrivateProfileIntW(L"RaptureVR", L"StereoHotkeys", 0, ini.c_str());
            const int gfxProbe = GetPrivateProfileIntW(L"RaptureVR", L"GfxProbe", 0, ini.c_str());
            const auto logPath = folder / L"RaptureVR.log";
            const bool stereo = !safeMode && stereoMode > 0 && stereoOutput > 0;
            const int stereoDevice = GetPrivateProfileIntW(L"RaptureVR", L"StereoWriteDevice", -1, ini.c_str());
            if (stereo && atStart) StereoWriteProbe(file, stereoMode, stereoOutput, stereoDevice);
            stereoKeys.captureEveryMs = 1000u * GetPrivateProfileIntW(L"RaptureVR", L"CaptureEverySeconds", 0, ini.c_str());
            const bool probe = !safeMode && gfxProbe && gfx::InstallPresentProbe(file, logPath);
            if ((stereo && hotkeys) || probe) StartKeys(file, logPath, stereo && hotkeys, stereoMode, stereoOutput);
            fclose(file);
        } catch (...) {
            // Logging failure is non-fatal for the game.
        }
    });
}
}

extern "C" HRESULT WINAPI DirectInput8Create(HINSTANCE instance, DWORD version, REFIID iid,
                                             LPVOID* output, LPUNKNOWN outer)
{
    using Fn = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
    const auto fn = reinterpret_cast<Fn>(Resolve("DirectInput8Create"));
    Diagnose();
    return fn ? fn(instance, version, iid, output, outer) : E_FAIL;
}
extern "C" HRESULT WINAPI DllCanUnloadNow()
{
    using Fn = HRESULT(WINAPI*)();
    const auto fn = reinterpret_cast<Fn>(Resolve("DllCanUnloadNow"));
    return fn ? fn() : S_FALSE;
}
extern "C" HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID iid, LPVOID* output)
{
    using Fn = HRESULT(WINAPI*)(REFCLSID, REFIID, LPVOID*);
    const auto fn = reinterpret_cast<Fn>(Resolve("DllGetClassObject"));
    return fn ? fn(clsid, iid, output) : CLASS_E_CLASSNOTAVAILABLE;
}
extern "C" HRESULT WINAPI DllRegisterServer()
{
    using Fn = HRESULT(WINAPI*)();
    const auto fn = reinterpret_cast<Fn>(Resolve("DllRegisterServer"));
    return fn ? fn() : E_NOTIMPL;
}
extern "C" HRESULT WINAPI DllUnregisterServer()
{
    using Fn = HRESULT(WINAPI*)();
    const auto fn = reinterpret_cast<Fn>(Resolve("DllUnregisterServer"));
    return fn ? fn() : E_NOTIMPL;
}
BOOL WINAPI DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) selfModule = module;
    return TRUE;
}
