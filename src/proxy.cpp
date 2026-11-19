// Diagnostic entry. No render hooks, camera writes, or XR initialization.
// Opt-in experiments (SafeMode=0): StereoWrite* sets the engine's own stereo variables at
// input init; StereoEarlyWrite does it during CVar registration, before renderer start.
#include <Windows.h>
#include <dinput.h>
#include "early_write.h"
#include "gfx_probe.h"
#include <cstdarg>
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
DWORD mainThreadId{};   // thread that ran DLL_PROCESS_ATTACH: the process's initial thread
DWORD attachTick{};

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

// Single pass over .text for several names at once (the early watcher polls this).
// True only if every name has exactly one registration site.
bool FindRegisteredInts(const Image& image, const char* const* names, int count, std::int32_t** out)
{
    const std::uint8_t* strings[early::maxWatches]{};
    int sites[early::maxWatches]{};
    for (int n = 0; n < count; ++n) {
        strings[n] = FindString(image, names[n]);
        out[n] = nullptr;
        if (!strings[n]) return false;
    }
    for (std::size_t i = 7; i + 7 <= image.text.size; ++i) {
        const std::uint8_t* p = image.text.begin + i;
        if (p[1] != 0x8D || !IsRipLea(p)) continue;
        const std::uint8_t* target = RipTarget(p);
        for (int n = 0; n < count; ++n) {
            if (target != strings[n] || !IsRipLea(p - 7)) continue;
            const std::uint8_t* variable = RipTarget(p - 7);
            if (variable < image.data.begin || variable + 4 > image.data.begin + image.data.size) continue;
            out[n] = reinterpret_cast<std::int32_t*>(const_cast<std::uint8_t*>(variable));
            ++sites[n];
        }
    }
    for (int n = 0; n < count; ++n) if (sites[n] != 1) return false;
    return true;
}

// The code section is being decrypted in place by the store wrapper while this runs.
bool FindRegisteredIntsGuarded(const Image& image, const char* const* names, int count, std::int32_t** out)
{
    __try {
        return FindRegisteredInts(image, names, count, out);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// EXPERIMENT (Phase 1, E009): put the stereo values in place BEFORE renderer start.
// Started from DllMain, which runs while the game's code is still encrypted. The thread
// polls until the three registration sites exist (code decrypted), then arms one-shot
// write watchpoints on the variables for the initial thread. The replacement itself
// happens synchronously inside CVar registration, so the only race is "arm before the
// engine registers"; a lost race is detected (variable no longer zero) and logged.
const char* const stereoNames[3] = {"r_StereoDevice", "r_StereoMode", "r_StereoOutput"};

void AppendLog(const std::filesystem::path& path, const char* format, ...)
{
    FILE* file{};
    if (_wfopen_s(&file, path.c_str(), L"a") || !file) return;
    va_list arguments;
    va_start(arguments, format);
    vfprintf(file, format, arguments);
    va_end(arguments);
    fclose(file);
}

DWORD WINAPI EarlyStereoThread(LPVOID)
{
    try {
        wchar_t path[32768]{};
        const DWORD length = GetModuleFileNameW(selfModule, path, 32768);
        if (!length || length >= 32768) return 0;
        const auto folder = std::filesystem::path(path).parent_path();
        const auto ini = folder / L"RaptureVR.ini";
        if (GetPrivateProfileIntW(L"RaptureVR", L"SafeMode", 1, ini.c_str())) return 0;
        if (!GetPrivateProfileIntW(L"RaptureVR", L"StereoEarlyWrite", 0, ini.c_str())) return 0;
        const auto log = folder / L"RaptureVR.log";
        const int values[3] = {
            static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"StereoWriteDevice", 1, ini.c_str())),
            static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"StereoWriteMode", 0, ini.c_str())),
            static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"StereoWriteOutput", 0, ini.c_str()))};
        Image image;
        if (!LoadImage(image)) { AppendLog(log, "early: refused, sections not found\n"); return 0; }

        std::int32_t* variables[3]{};
        unsigned scans = 0;
        bool found = false;
        while (GetTickCount() - attachTick < 30000) {
            ++scans;
            if (FindRegisteredIntsGuarded(image, stereoNames, 3, variables)) { found = true; break; }
            Sleep(1);
        }
        const DWORD foundTick = GetTickCount();
        if (!found) {
            AppendLog(log, "early: refused, registration sites not unambiguous after %u scans in %lu ms\n",
                      scans, foundTick - attachTick);
            return 0;
        }
        // The variables live in zero-initialised .data; the device default is 100. A non-zero
        // value here means registration already ran: the race is lost and nothing is armed.
        const int before[3] = {*variables[0], *variables[1], *variables[2]};
        if (before[0] || before[1] || before[2]) {
            AppendLog(log, "early: RACE LOST, variables already written (device=%d mode=%d output=%d) "
                           "%lu ms after load, %u scans; nothing armed\n",
                      before[0], before[1], before[2], foundTick - attachTick, scans);
            return 0;
        }
        const early::Watch watches[3] = {
            {variables[0], 100, values[0]}, {variables[1], 0, values[1]}, {variables[2], 0, values[2]}};
        const HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT, FALSE, mainThreadId);
        const char* refusal = thread ? early::Arm(thread, watches, 3) : "cannot open initial thread";
        if (thread) CloseHandle(thread);
        const DWORD armedTick = GetTickCount();
        AppendLog(log, "early: code readable %lu ms after load (%u scans), device rva=0x%llx; watchpoints %s%s "
                       "at +%lu ms on thread %lu, target device=%d mode=%d output=%d\n",
                  foundTick - attachTick, scans, static_cast<unsigned long long>(reinterpret_cast<const std::uint8_t*>(variables[0]) - image.base),
                  refusal ? "REFUSED: " : "armed", refusal ? refusal : "", armedTick - attachTick, mainThreadId,
                  values[0], values[1], values[2]);
        if (refusal) return 0;

        bool all = false;
        while (!all && GetTickCount() - armedTick < 60000) {
            Sleep(5);
            all = early::Result(0).fired && early::Result(1).fired && early::Result(2).fired;
        }
        for (int i = 0; i < 3; ++i) {
            const early::Hit hit = early::Result(i);
            if (!hit.fired) { AppendLog(log, "early: %s watchpoint NEVER FIRED (60 s)\n", stereoNames[i]); continue; }
            AppendLog(log, "early: %s first write stored %d at +%lu ms, thread %lu, after rva=0x%llx -> %s; now %d\n",
                      stereoNames[i], hit.stored, hit.tick - attachTick, hit.threadId,
                      static_cast<unsigned long long>(static_cast<const std::uint8_t*>(hit.instruction) - image.base),
                      hit.replaced ? "replaced" : "NOT the engine default, left alone", *variables[i]);
        }
    } catch (...) {
    }
    return 0;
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
            fprintf(file, "%04u-%02u-%02uT%02u:%02u:%02uZ RaptureVR 0.0.7 diagnostic entry pid=%lu SafeMode=%d\n",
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
            if (!safeMode && GetPrivateProfileIntW(L"RaptureVR", L"StereoEarlyWrite", 0, ini.c_str())) {
                Image image;
                std::int32_t* variables[3]{};
                if (LoadImage(image) && FindRegisteredInts(image, stereoNames, 3, variables))
                    fprintf(file, "early: at input init device=%d mode=%d output=%d\n", *variables[0], *variables[1], *variables[2]);
                else
                    fprintf(file, "early: at input init variables not unambiguous\n");
            }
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
    if (reason == DLL_PROCESS_ATTACH) {
        selfModule = module;
        mainThreadId = GetCurrentThreadId();
        attachTick = GetTickCount();
        // Only creates the thread; it starts after the loader lock is released and
        // exits at once unless SafeMode=0 and StereoEarlyWrite=1.
        const HANDLE thread = CreateThread(nullptr, 0, EarlyStereoThread, nullptr, 0, nullptr);
        if (thread) CloseHandle(thread);
    }
    return TRUE;
}
