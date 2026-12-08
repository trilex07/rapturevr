// Diagnostic entry. No render hooks, camera writes, or XR initialization.
// Opt-in experiments (SafeMode=0): StereoWrite* sets the engine's own stereo variables at
// input init; StereoEarlyWrite does it during CVar registration, before renderer start.
#include <Windows.h>
#include <dinput.h>
#include <timeapi.h>
#include "game_cfg.h"
#include "cam_probe.h"
#include "cvar_ab.h"
#include "hud_hide.h"
#include "icon_probe.h"
#ifdef RAPTURE_OPENXR
#include "prompt_hook.h"
#include "prompt_draw.h"
#include "xr_icon.h"
#include "xr_hud.h"
#endif
#include "pad_input.h"
#include "sky_fix.h"
#include "early_write.h"
#include "gfx_probe.h"
#include "sampler.h"
#ifdef RAPTURE_OPENXR
#include "xr_screen.h"
#include "xr_framegen.h"
#endif
#include "vr_camera.h"
#include "vr_aim.h"
#include "vr_settings.h"
#ifdef RAPTURE_OPENXR
#include "di_mouse.h"
#endif
#include "foveation.h"
#include "eye_depth.h"
#include "gpu_prof.h"
#include "window_size.h"
#include "render_size.h"
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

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
        const auto log = folder / L"RaptureVR.log";
        // E046: game.cfg VR preset by the mod itself (installers only place files in Bin64), before the engine reads it.
        if (GetPrivateProfileIntW(L"RaptureVR", L"GameCfgPreset", 0, ini.c_str())) {
            // E059: the eye size goes into game.cfg before the engine reads it (the engine keeps its eye targets at the
            // game.cfg size). Last session's wanted size (eye-size.txt, written by the size watcher) wins; without it
            // EyeSizeFirstStart (PSVR2 at the profile's start scale). EyeSizeAtStart=0 = old behaviour (2560x1440 once).
            int eyeW = 0, eyeH = 0;
            if (GetPrivateProfileIntW(L"RaptureVR", L"EyeSizeAtStart", 0, ini.c_str())) {
                gamecfg::SetEyeSizeCacheProfile(static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"EyeSizeCacheProfile", 0, ini.c_str())));
                if (!gamecfg::LoadEyeSize(eyeW, eyeH)) {
                    char text[64]{};
                    GetPrivateProfileStringA("RaptureVR", "EyeSizeFirstStart", "", text, sizeof text, std::filesystem::path(ini).string().c_str());
                    gamecfg::ParseSize(text, eyeW, eyeH);
                }
            }
            gamecfg::SetAnisotropy(static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"GameCfgAnisotropy", 0, ini.c_str())));   // E063
#if defined(RAPTURE_OPENXR) && defined(RAPTURE_TXFG)
            {   // E073 upscaler: the engine renders at eye size x XrUpscale %; txfg upscales to the eye (output) size.
                const int pct = eyeW > 0 && eyeH > 0 ? vrsettings::StartUpscalePercent(ini) : 0;
                if (pct) {
                    int rw = 0, rh = 0;
                    gamecfg::UpscaleRenderSize(eyeW, eyeH, pct, rw, rh);
                    gamecfg::SetUpscaleStart(eyeW, eyeH, rw, rh, pct);
                    AppendLog(log, ("upscale: XrUpscale=" + std::to_string(pct) + " -> engine renders " + std::to_string(rw) + "x" + std::to_string(rh) +
                                    ", txfg upscales to the eye size " + std::to_string(eyeW) + "x" + std::to_string(eyeH) + " (E073)\n").c_str());
                    eyeW = rw; eyeH = rh;
                }
            }
#endif
            gamecfg::Apply(log, eyeW, eyeH);
            // E062: create the window at the eye size (Windows clamps a captioned window to the screen's track height).
            if (eyeW > 0 && eyeH > 0 && GetPrivateProfileIntW(L"RaptureVR", L"WindowEarlyMaxTrack", 0, ini.c_str()))
                winsize::ArmEarlyMaxTrack(log, eyeW, eyeH, mainThreadId);
        }
        if (!GetPrivateProfileIntW(L"RaptureVR", L"StereoEarlyWrite", 0, ini.c_str())) return 0;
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
    bool traceOnCapture{};   // F9 also requests one traced frame (attended scene trace)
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
                gfx::RequestCensus(false);   // no effect unless GfxCensus=1
                if (stereoKeys.traceOnCapture) gfx::RequestTrace();
                log(stereoKeys.traceOnCapture ? "F9 capture+trace" : "F9 capture", oldMode, oldMode, oldOutput, oldOutput);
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
        "sys_CurrentHMDType", "g_stereoFrameworkEnable", "sys_highrestimer", "sys_MaxFPS", "r_VSync"};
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

// N1 (b): frame-cap and pacing variables, read from the live executable. Candidate
// names are console-variable-shaped strings in .rdata containing a pacing keyword;
// a registration site loads the backing variable immediately before the name (the
// same pattern as FindRegisteredInt). Logs each value as int and float. Read-only.
// Variables registered by value (no backing address) are reported as such.
bool CvarShaped(const char* text, std::size_t maximum)
{
    std::size_t prefix = 0;
    while (prefix < maximum && text[prefix] >= 'a' && text[prefix] <= 'z') ++prefix;
    if (prefix < 1 || prefix > 4 || prefix >= maximum || text[prefix] != '_') return false;
    std::size_t i = prefix + 1;
    for (; i < maximum && text[i]; ++i) {
        const char c = text[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) return false;
    }
    return i < maximum && !text[i] && i - prefix >= 3 && i <= 48;
}

bool PacingKeyword(const char* name)
{
    char lower[64]{};
    for (int i = 0; i < 63 && name[i]; ++i) lower[i] = static_cast<char>(name[i] | ((name[i] >= 'A' && name[i] <= 'Z') ? 0x20 : 0));
    static const char* const keys[] = {"maxfps", "fps", "vsync", "stereo", "timer", "multithread", "framelatency",
        "sleep", "fixedstep", "maxstep", "smooth", "sync", "latency", "cpu", "thread", "job", "limit", "frametime",
        "timescale", "framerate", "waitfor", "flush", "gpu", "budget"};
    if (!std::strncmp(lower, "t_", 2)) return true;
    for (const char* key : keys) if (std::strstr(lower, key)) return true;
    return false;
}

void PacingDump(const std::filesystem::path& log, const char* when)
{
    Image image;
    if (!LoadImage(image)) { AppendLog(log, "pacing: %s sections not found\n", when); return; }
    std::vector<const char*> names;
    std::unordered_map<const std::uint8_t*, std::size_t> index;
    for (std::size_t i = 1; i + 4 < image.rdata.size && names.size() < 400; ++i) {
        const char* text = reinterpret_cast<const char*>(image.rdata.begin + i);
        if (image.rdata.begin[i - 1] != 0 || text[0] < 'a' || text[0] > 'z') continue;
        if (!CvarShaped(text, image.rdata.size - i) || !PacingKeyword(text)) continue;
        index.emplace(image.rdata.begin + i, names.size());
        names.push_back(text);
        i += std::strlen(text);
    }
    struct Hit { int xrefs{}, sites{}; const std::uint8_t* variables[2]{}; };
    std::vector<Hit> hits(names.size());
    for (std::size_t i = 7; i + 7 <= image.text.size; ++i) {
        const std::uint8_t* p = image.text.begin + i;
        if (p[1] != 0x8D || !IsRipLea(p)) continue;
        const auto found = index.find(RipTarget(p));
        if (found == index.end()) continue;
        Hit& hit = hits[found->second];
        ++hit.xrefs;
        if (!IsRipLea(p - 7)) continue;
        const std::uint8_t* variable = RipTarget(p - 7);
        if (variable < image.data.begin || variable + 4 > image.data.begin + image.data.size) continue;
        if (hit.sites < 2 && (hit.sites == 0 || hit.variables[0] != variable)) hit.variables[hit.sites++] = variable;
    }
    int logged = 0, byValue = 0;
    for (std::size_t n = 0; n < names.size(); ++n) {
        const Hit& hit = hits[n];
        if (!hit.xrefs) continue;
        if (!hit.sites) { ++byValue; AppendLog(log, "pacing: %s %s xrefs=%d no backing address (value-registered or other pattern)\n", when, names[n], hit.xrefs); continue; }
        for (int v = 0; v < hit.sites; ++v) {
            std::int32_t asInt{};
            float asFloat{};
            std::memcpy(&asInt, hit.variables[v], 4);
            std::memcpy(&asFloat, hit.variables[v], 4);
            AppendLog(log, "pacing: %s %s rva=0x%llx int=%d float=%g xrefs=%d%s\n", when, names[n],
                      static_cast<unsigned long long>(hit.variables[v] - image.base), asInt, asFloat, hit.xrefs,
                      hit.sites > 1 ? " AMBIGUOUS" : "");
            ++logged;
        }
    }
    AppendLog(log, "pacing: %s candidates=%zu withBacking=%d valueRegistered=%d (int/float are two readings of the same 4 bytes)\n",
              when, names.size(), logged, byValue);
}

// N2: mean Sleep(1) duration on the calling thread, in ms (QPC), to log the timer
// granularity this process actually gets before and after an opt-in timeBeginPeriod.
double MeasureSleep1Ms(int count)
{
    LARGE_INTEGER frequency{}, start{}, end{};
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&start);
    for (int i = 0; i < count; ++i) Sleep(1);
    QueryPerformanceCounter(&end);
    return 1000.0 * static_cast<double>(end.QuadPart - start.QuadPart) / static_cast<double>(frequency.QuadPart) / count;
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
            fprintf(file, "%04u-%02u-%02uT%02u:%02u:%02uZ RaptureVR 0.0.10 diagnostic entry pid=%lu SafeMode=%d\n",
                    now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond,
                    GetCurrentProcessId(), safeMode);
            fprintf(file, "Native input forwarded; stereo/tracking NOT implemented. Experiments need SafeMode=0.\n");
            const wchar_t* names[] = {L"Rapture_Release.exe", L"d3d11.dll", L"dxgi.dll", L"openxr_loader.dll"};
            for (const auto name : names) {
                const HMODULE handle = GetModuleHandleW(name);
                fprintf(file, "module=%ls loaded=%d\n", name, handle != nullptr);
            }
            // N2 (opt-in): raise this process's timer resolution, so Sleep(1) in the engine's
            // "Wait For Data" (exe+0x1AB0) no longer rounds up to the ~15.6 ms default tick.
            // Process-only on Windows 10 2004+; it ends with the process. No other change.
            const UINT timerPeriod = GetPrivateProfileIntW(L"RaptureVR", L"TimerPeriodMs", 0, ini.c_str());
            if (!safeMode && timerPeriod >= 1 && timerPeriod <= 15) {
                const double before = MeasureSleep1Ms(8);
                const MMRESULT result = timeBeginPeriod(timerPeriod);
                const double after = MeasureSleep1Ms(16);
                fprintf(file, "timer: timeBeginPeriod(%u) result=%u (0=ok); Sleep(1) on input thread %.2f ms before, %.2f ms after; never ended (process-only)\n",
                        timerPeriod, static_cast<unsigned>(result), before, after);
            } else {
                fprintf(file, "timer: TimerPeriodMs=%u, no timer change; Sleep(1) on input thread %.2f ms\n", timerPeriod, MeasureSleep1Ms(4));
            }
            if (GetPrivateProfileIntW(L"RaptureVR", L"CvarCensus", 0, ini.c_str())) CvarCensus(file);
            if (!safeMode && GetPrivateProfileIntW(L"RaptureVR", L"DisableFocusPause", 0, ini.c_str())) {
                Image image;
                auto* pause = LoadImage(image) ? FindRegisteredInt(image,"g_pauseOnLostFocus") : nullptr;
                if (pause && (*pause==0 || *pause==1)) {
                    const int previous=*pause; *pause=0;
                    fprintf(file,"focus: g_pauseOnLostFocus %d -> %d (explicit test profile)\n",previous,*pause);
                } else fprintf(file,"focus: g_pauseOnLostFocus not unambiguous/expected; no write\n");
            }
            const int stereoMode = GetPrivateProfileIntW(L"RaptureVR", L"StereoWriteMode", 0, ini.c_str());
            const int stereoOutput = GetPrivateProfileIntW(L"RaptureVR", L"StereoWriteOutput", 0, ini.c_str());
            const int atStart = GetPrivateProfileIntW(L"RaptureVR", L"StereoWriteAtStart", 0, ini.c_str());
            const int hotkeys = GetPrivateProfileIntW(L"RaptureVR", L"StereoHotkeys", 0, ini.c_str());
            const int gfxProbe = GetPrivateProfileIntW(L"RaptureVR", L"GfxProbe", 0, ini.c_str());
            const unsigned describeSeconds = GetPrivateProfileIntW(L"RaptureVR", L"GfxDescribeEverySeconds", 0, ini.c_str());
            const unsigned timingSeconds = GetPrivateProfileIntW(L"RaptureVR", L"GfxTimingEverySeconds", 0, ini.c_str());
            const bool xrScreen = !safeMode && GetPrivateProfileIntW(L"RaptureVR", L"XrStereoScreen", 0, ini.c_str()) != 0;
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
            // Read-only per-frame draw / render-target census (E010). Needs GfxProbe.
            const bool censusOn = !safeMode && gfxProbe && GetPrivateProfileIntW(L"RaptureVR", L"GfxCensus", 0, ini.c_str()) != 0;
            // N3: StereoDecalFix without the census runs on its own light hook path (CopyResource + OMSetRenderTargets*).
            const bool decalLight = !safeMode && !censusOn &&
                                    GetPrivateProfileIntW(L"RaptureVR", L"StereoDecalFix", 0, ini.c_str()) != 0;
            if (censusOn) {
                gfx::CensusOptions census;
                census.everyMs = 1000u * GetPrivateProfileIntW(L"RaptureVR", L"CensusEverySeconds", 10, ini.c_str());
                census.frames = GetPrivateProfileIntW(L"RaptureVR", L"CensusFrames", 2, ini.c_str());
                census.captureEveryMs = 1000u * GetPrivateProfileIntW(L"RaptureVR", L"CensusCaptureEverySeconds", 0, ini.c_str());
                census.traceAfterMs = 1000u * GetPrivateProfileIntW(L"RaptureVR", L"TraceAfterSeconds", 0, ini.c_str());
                census.traceMenuAfterMs = 1000u * GetPrivateProfileIntW(L"RaptureVR", L"TraceMenuAfterSeconds", 0, ini.c_str());
                stereoKeys.traceOnCapture = GetPrivateProfileIntW(L"RaptureVR", L"TraceOnF9", 0, ini.c_str()) != 0;
                census.stereoDecalFix = GetPrivateProfileIntW(L"RaptureVR", L"StereoDecalFix", 0, ini.c_str()) != 0;
                census.traceStacks = GetPrivateProfileIntW(L"RaptureVR", L"TraceStacks", 0, ini.c_str()) != 0;
                {
                    // Space-separated hexadecimal RVAs, at most 8. Empty by default: no code is saved.
                    wchar_t list[256]{};
                    GetPrivateProfileStringW(L"RaptureVR", L"TraceDumpFunctions", L"", list, 256, ini.c_str());
                    wchar_t* cursor = list;
                    while (census.dumpCount < 8) {
                        wchar_t* end{};
                        const unsigned long long value = wcstoull(cursor, &end, 16);
                        if (end == cursor) break;
                        if (value) census.dumpRvas[census.dumpCount++] = value;
                        cursor = end;
                    }
                }
                census.traceMaxSnapshots = GetPrivateProfileIntW(L"RaptureVR", L"TraceMaxSnapshots", 64, ini.c_str());
                if (census.traceMaxSnapshots > 128) census.traceMaxSnapshots = 128;
                census.captureMinWidth = GetPrivateProfileIntW(L"RaptureVR", L"CensusCaptureMinWidth", 640, ini.c_str());
                census.captureMinHeight = GetPrivateProfileIntW(L"RaptureVR", L"CensusCaptureMinHeight", 360, ini.c_str());
                gfx::EnableCensus(census);
                fprintf(file, "census: armed, every %u ms x%u frames, target capture every %u ms; installs at the first Present\n",
                        census.everyMs, census.frames, census.captureEveryMs);
            }
            if (!safeMode && describeSeconds) gfx::DescribeEvery(describeSeconds * 1000u);
            if (!safeMode && timingSeconds) gfx::TimingEvery(timingSeconds * 1000u);
#ifdef RAPTURE_OPENXR
            {   // E031/D032: shared runtime settings: INI values, then the user settings file over them (VR panel choices).
                std::string settingsLog;
                vrsettings::Load(ini, &settingsLog);
                fputs(settingsLog.c_str(), file);
            }
            // E042: laser hover through the game's own DirectInput mouse (hooks the mouse when the game creates it).
            if (xrScreen && !safeMode && GetPrivateProfileIntW(L"RaptureVR", L"XrLaser", 0, ini.c_str()) &&
                GetPrivateProfileIntW(L"RaptureVR", L"LaserMouseInject", 1, ini.c_str())) {
                dimouse::Arm(logPath);
                fputs("di-mouse: armed (hooks the game's system mouse at IDirectInput8::CreateDevice)\n", file);
            }
            if (xrScreen) xrdiag::Enable(logPath);
            // E057: per-phase GPU/CPU frame profile (lab measurement; default off).
            if (!safeMode && GetPrivateProfileIntW(L"RaptureVR", L"GpuProfile", 0, ini.c_str()) != 0) gpuprof::Arm(logPath, ini);
            // E030: tracked controllers (PSVR2 Sense via SteamVR) as the game's pad. Needs PadLog.
            if (xrScreen && GetPrivateProfileIntW(L"RaptureVR", L"XrPad", 0, ini.c_str())) {
                xrdiag::EnablePad(true);
                fprintf(file, "xr-input: XrPad requested (action set at session creation; needs PadLog)\n");
            }
            // Phase 3 (E023/D018): head-tracked eye cameras + projection layer. Needs the XR screen transport.
            if (xrScreen && GetPrivateProfileIntW(L"RaptureVR", L"VrCamera", 0, ini.c_str())) {
                vrcam::Options vr;
                vr.rotation = true;
                vr.runtimeFov = GetPrivateProfileIntW(L"RaptureVR", L"VrCameraFov", 0, ini.c_str()) != 0;
                vr.symmetricFov = GetPrivateProfileIntW(L"RaptureVR", L"VrCameraSymmetricFov", 0, ini.c_str()) != 0;
                vr.cantedFov = vrsettings::CantedStart() != 0;   // E085: INI or the user settings file (VR panel)
                vr.position = GetPrivateProfileIntW(L"RaptureVR", L"VrCameraPosition", 0, ini.c_str()) != 0;
                vr.predictFrames = static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"VrPredictFrames", 1, ini.c_str()));
                wchar_t number[32]{};
                GetPrivateProfileStringW(L"RaptureVR", L"VrWorldScale", L"1.0", number, 32, ini.c_str());
                vr.worldScale = static_cast<float>(_wtof(number));
                if (!(vr.worldScale > 0.1f && vr.worldScale < 10.f)) vr.worldScale = 1.f;
                GetPrivateProfileStringW(L"RaptureVR", L"VrIpdScale", L"1.0", number, 32, ini.c_str());   // E084 (B001)
                vr.ipdScale = static_cast<float>(_wtof(number));
                if (!(vr.ipdScale >= 0.5f && vr.ipdScale <= 1.5f)) vr.ipdScale = 1.f;
                vr.cullAnyCaller = GetPrivateProfileIntW(L"RaptureVR", L"VrCullAnyCaller", 0, ini.c_str()) != 0;
                vr.cullFollowHead = GetPrivateProfileIntW(L"RaptureVR", L"VrCullFollowHead", 0, ini.c_str()) != 0;
                vr.cullFov = static_cast<float>(GetPrivateProfileIntW(L"RaptureVR", L"VrCullFovDegrees", 0, ini.c_str()));
                vr.abHotkeys = GetPrivateProfileIntW(L"RaptureVR", L"VrAbHotkeys", 0, ini.c_str()) != 0;
                vr.cutsceneScreen = GetPrivateProfileIntW(L"RaptureVR", L"VrCutsceneScreen", 0, ini.c_str()) != 0;
                vr.cutsceneWide = vr.cutsceneScreen && GetPrivateProfileIntW(L"RaptureVR", L"VrCutsceneWide", 1, ini.c_str()) != 0;   // B005
                xrdiag::EnableProjection(GetPrivateProfileIntW(L"RaptureVR", L"XrProjectionLayer", 1, ini.c_str()) != 0);
                vrcam::Arm(logPath, vr);
                // VrAimMode (vr_aim.cpp): game camera follows the head (1) or the right controller (2); 0 = game.
                vraim::Options aimOptions;
                aimOptions.mode = vrsettings::AimMode();   // D032: INI value or the user settings file
                aimOptions.probe = GetPrivateProfileIntW(L"RaptureVR", L"AimProbe", 0, ini.c_str()) != 0;
                fflush(file);
                vraim::Arm(logPath, aimOptions);   // always: the VR panel may request a mode at runtime
                fprintf(file, "vrcam: requested (installs when the renderer exists)\n");
                // D027: foveated rendering (NVAPI VRS) on the light hook path. The key's presence arms it (0 off /
                // 1 fixed / 2 eye tracked = start mode; the VR panel changes it at runtime); absent = nothing installed.
                if (!safeMode && !censusOn && static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"FoveatedRendering", 0xFFFF, ini.c_str())) != 0xFFFF) {
                    fovea::Options fo;
                    const auto deg = [&](const wchar_t* key, float fallback) {
                        const int v = static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", key, static_cast<UINT>(fallback), ini.c_str()));
                        return static_cast<float>(v < 5 ? 5 : v > 80 ? 80 : v);
                    };
                    fo.fixedInnerDeg = deg(L"FoveationFixedInnerDeg", fo.fixedInnerDeg);
                    fo.fixedOuterDeg = deg(L"FoveationFixedOuterDeg", fo.fixedOuterDeg);
                    fo.eyeInnerDeg = deg(L"FoveationEyeInnerDeg", fo.eyeInnerDeg);
                    fo.eyeOuterDeg = deg(L"FoveationEyeOuterDeg", fo.eyeOuterDeg);
                    fo.gpuTiming = GetPrivateProfileIntW(L"RaptureVR", L"FoveationGpuTiming", 0, ini.c_str()) != 0;
                    fo.abSeconds = GetPrivateProfileIntW(L"RaptureVR", L"FoveationAbSeconds", 0, ini.c_str());
                    if (fo.abSeconds > 600) fo.abSeconds = 600;
                    fo.gazeMarker = GetPrivateProfileIntW(L"RaptureVR", L"FoveationGazeMarker", 0, ini.c_str()) != 0;
                    {   // E073 gaze handling (foveation.h): cant, filter, hold, guard floor, soft edge, lab synthetic gaze
                        fo.eyeSoftEdge = GetPrivateProfileIntW(L"RaptureVR", L"FoveationEyeSoftEdge", 1, ini.c_str()) != 0;
                        fo.gazeCant = GetPrivateProfileIntW(L"RaptureVR", L"FoveationGazeCant", 1, ini.c_str()) != 0;
                        fo.gazeFilter = GetPrivateProfileIntW(L"RaptureVR", L"FoveationGazeFilter", 1, ini.c_str()) != 0;
                        const UINT sac = GetPrivateProfileIntW(L"RaptureVR", L"FoveationSaccadeDeg", 4, ini.c_str());
                        fo.saccadeDeg = static_cast<float>(sac < 1 ? 1 : sac > 20 ? 20 : sac);
                        const UINT tau = GetPrivateProfileIntW(L"RaptureVR", L"FoveationGazeTauMs", 60, ini.c_str());
                        fo.gazeTauMs = static_cast<float>(tau > 300 ? 300 : tau);
                        const UINT hold = GetPrivateProfileIntW(L"RaptureVR", L"FoveationGazeHoldMs", 400, ini.c_str());
                        fo.gazeHoldMs = hold < 50 ? 50 : hold > 2000 ? 2000 : hold;
                        const UINT floorDeg = GetPrivateProfileIntW(L"RaptureVR", L"FoveationGuardInnerMinDeg", 26, ini.c_str());
                        fo.guardInnerMinDeg = static_cast<float>(floorDeg > 60 ? 60 : floorDeg);
                        fo.simGaze = static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"FoveationSimGaze", 0, ini.c_str()));
                    }
                    {   // E057: ring lists and the area outside the lens
                        char zones[256]{};
                        GetPrivateProfileStringA("RaptureVR", "FoveationEyeZones", "", zones, sizeof zones, std::filesystem::path(ini).string().c_str());
                        fo.eyeZones = zones;
                        GetPrivateProfileStringA("RaptureVR", "FoveationFixedZones", "", zones, sizeof zones, std::filesystem::path(ini).string().c_str());
                        fo.fixedZones = zones;
                        GetPrivateProfileStringA("RaptureVR", "FoveationAbZones", "", zones, sizeof zones, std::filesystem::path(ini).string().c_str());
                        fo.abZones = zones;
                        const int outside = static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"FoveationOutsideRate", 11, ini.c_str()));
                        fo.outsideRate = outside == 0 || (outside >= 5 && outside <= 11) ? outside : 11;
                        const int cull = static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"FoveationLensCull", 0, ini.c_str()));
                        fo.lensCull = cull >= 80 && cull <= 200 ? cull / 100.f : 0.f;   // percent of the lens half-extents
                        fo.maskCull = GetPrivateProfileIntW(L"RaptureVR", L"FoveationMaskCull", 0, ini.c_str()) != 0;   // E061
                        const int margin = static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"FoveationMaskMargin", 16, ini.c_str()));
                        fo.maskMarginPx = static_cast<float>(margin < 0 ? 0 : margin > 256 ? 256 : margin);
                        fo.maskAb = GetPrivateProfileIntW(L"RaptureVR", L"FoveationMaskAb", 0, ini.c_str()) != 0;
                    }
                    fflush(file);
                    fovea::Arm(logPath, fo);
                    gfx::LightClient client;
                    client.install = &fovea::Install;
                    // E074: the eye-depth capture (txfg game motion) rides on the same target hook
                    client.targets = [](ID3D11DeviceContext* c, unsigned n, ID3D11RenderTargetView* const* v, ID3D11DepthStencilView* d) {
                        eyedepth::OnTargets(c, n, v, d);
                        fovea::OnTargets(c, n, v, d);
                        xrdiag::OnTargets(c, n, v);   // E087b
                    };
                    client.viewports = &fovea::OnViewports;
                    client.present = &fovea::OnPresent;
                    gfx::EnableLightClient(client);
                }
            }
#else
            if (xrScreen) fprintf(file,"xr-screen: unavailable; build with RAPTURE_XR_TOOLS\n");
#endif
            // Phase 3 eye resolution: windowed render size above the desktop size (E024). 0 = off.
            if (!safeMode) {
                const int forceW = static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"ForceRenderWidth", 0, ini.c_str()));
                const int forceH = static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"ForceRenderHeight", 0, ini.c_str()));
                if (forceW > 0 && forceH > 0) { winsize::Arm(logPath, forceW, forceH); fprintf(file, "winsize: requested %dx%d\n", forceW, forceH); }
#ifdef RAPTURE_OPENXR
                // E040/D030: no explicit size -> derive it from the OpenXR runtime's recommended eye size (SteamVR
                // resolution slider), 16:9 at equal pixel count x RenderScale^2, applied as a resize once XR is up.
                else if (xrScreen && GetPrivateProfileIntW(L"RaptureVR", L"RenderSizeFromRuntime", 0, ini.c_str())) {
                    wchar_t scaleText[32]{};
                    GetPrivateProfileStringW(L"RaptureVR", L"RenderScale", L"1.0", scaleText, 32, ini.c_str());
                    const double scale = rsize::ParseScale(scaleText);
                    // E050: RenderAspect=1 -> the rendered FOV aspect (square pixels); 0 / absent -> 16:9 (D019).
                    const bool fovAspect = GetPrivateProfileIntW(L"RaptureVR", L"RenderAspect", 0, ini.c_str()) == 1;
                    const bool canted = vrsettings::CantedStart() != 0;   // E085
                    winsize::SetPaceQuery(&xrdiag::PaceTotals);   // E062
                    winsize::SetFrameGenGpuQuery(&xrfg::TakeGpu);   // E070
                    winsize::ArmFromRuntime(logPath, scale, &xrdiag::RecommendedEyeSize, fovAspect ? (canted ? &xrdiag::CantedAspect : &xrdiag::CoverAspect) : nullptr,
                                           &xrdiag::ProjectedFrames, &xrdiag::TargetHz, &xrdiag::WaitTotals, &xrdiag::EyeImageSize,
                                           GetPrivateProfileIntW(L"RaptureVR", L"EyeSizeAtStart", 0, ini.c_str()) != 0);
                    fprintf(file, "winsize: size from the OpenXR runtime requested (RenderScale=%.2f); applied after XR init\n", scale);
                }
#endif
            }
#ifdef RAPTURE_OPENXR
            // E036: the game's interaction prompt at the draw level (diagnostic trace / own-icon signal / hiding).
            // Registered before the Present probe so the light path's first install already carries the draw hooks.
            bool promptDraws = false;
            if (!safeMode && !censusOn) {
                promptdraw::Options pd;
                pd.traceEveryMs = 1000u * GetPrivateProfileIntW(L"RaptureVR", L"InteractionPromptDrawTrace", 0, ini.c_str());
                pd.wide2d = GetPrivateProfileIntW(L"RaptureVR", L"VrCutsceneScreen", 0, ini.c_str()) != 0 && GetPrivateProfileIntW(L"RaptureVR", L"VrCutsceneWide", 1, ini.c_str()) != 0;   // B005
                pd.censusEveryMs = 1000u * GetPrivateProfileIntW(L"RaptureVR", L"InteractionHudCensus", 0, ini.c_str());
                pd.signal = GetPrivateProfileIntW(L"RaptureVR", L"InteractionIcon", 0, ini.c_str()) != 0;
                pd.hide = pd.signal && GetPrivateProfileIntW(L"RaptureVR", L"InteractionPromptHide", 0, ini.c_str()) != 0;
                pd.clearFrames = GetPrivateProfileIntW(L"RaptureVR", L"InteractionPromptClearFrames", 6, ini.c_str());
                pd.minPromptDraws = GetPrivateProfileIntW(L"RaptureVR", L"InteractionPromptMinDraws", 4, ini.c_str());
                pd.traceHudOnly = GetPrivateProfileIntW(L"RaptureVR", L"PromptTraceHudOnly", 0, ini.c_str()) != 0;
                pd.sigDiag = GetPrivateProfileIntW(L"RaptureVR", L"PromptSigDiag", 0, ini.c_str()) != 0;   // E069 lab
                {   // E065 lab: trace read-back box as fractions "x0,y0,x1,y1" (default = the four-dot prompt area)
                    wchar_t box[64]{};
                    GetPrivateProfileStringW(L"RaptureVR", L"PromptTraceBox", L"", box, 64, ini.c_str());
                    double b[4]{};
                    if (swscanf_s(box, L"%lf,%lf,%lf,%lf", &b[0], &b[1], &b[2], &b[3]) == 4 && b[0] >= 0 && b[1] >= 0 && b[2] <= 1 && b[3] <= 1 &&
                        b[2] > b[0] && b[3] > b[1])
                        for (int i = 0; i < 4; ++i) pd.traceBox[i] = b[i];
                }
                {   // E065: subtitles / HUD placed below the gaze in head-tracked gameplay (HudPlace=0 = the game's screen pixels)
                    pd.hudPlace = static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"HudPlace", 0, ini.c_str()));
                    pd.hudLayerImages = GetPrivateProfileIntW(L"RaptureVR", L"HudLayerImages", 1, ini.c_str()) != 0;
                    if (pd.hudPlace < 0 || pd.hudPlace > 3) pd.hudPlace = 0;
                    auto real = [&](const wchar_t* key, double fallback, double lo, double hi) {
                        wchar_t text[32]{};
                        GetPrivateProfileStringW(L"RaptureVR", key, L"", text, 32, ini.c_str());
                        double v{};
                        return swscanf_s(text, L"%lf", &v) == 1 && v >= lo && v <= hi ? v : fallback;
                    };
                    pd.hudPitchDeg = -real(L"HudBelowDeg", 17.0, 0.0, 40.0);
                    pd.hudDistM = real(L"HudDistance", 2.0, 0.5, 20.0);
                    pd.hudScale = real(L"HudScale", 0.6, 0.2, 1.5);
                    pd.hudAnchorX = real(L"HudAnchorX", 0.5, 0.0, 1.0);
                    pd.hudAnchorY = real(L"HudAnchorY", 0.93, 0.0, 1.0);   // E067: measured subtitle line (e67-new8)
                    // E069: HudPlace=3 = one head-locked text layer (xr_hud); width of the game's subtitle band in degrees.
                    xrhud::Geometry g;
                    g.widthDeg = real(L"HudWidthDeg", 34.0, 10.0, 80.0);
                    g.belowDeg = -pd.hudPitchDeg; g.distM = pd.hudDistM; g.anchorX = pd.hudAnchorX; g.anchorY = pd.hudAnchorY;
                    xrhud::Configure(pd.hudPlace == 3, g);
                    pd.fill2AnyEyeTarget = GetPrivateProfileIntW(L"RaptureVR", L"PromptFillAnyEyeTarget", 0, ini.c_str()) != 0;
                }
#ifdef RAPTURE_TXFG
                // E066: HUD scissor rectangles for the Quality-mode synthesized frame (XrFrameGenUi=0: no rectangles).
                pd.uiRects = GetPrivateProfileIntW(L"RaptureVR", L"XrFrameGenUi", 1, ini.c_str()) == 1 || GetPrivateProfileIntW(L"RaptureVR", L"XrFrameGenUi", 1, ini.c_str()) == 2;
#endif
                if (pd.traceEveryMs || pd.signal || pd.censusEveryMs || pd.hudPlace || pd.uiRects) { fflush(file); promptDraws = promptdraw::Arm(logPath, pd); }
                // E036: active art (pointing hand) while A = interact is held, as the game receives it (pad, Sense triggers via XrPad).
                if (pd.signal) pad::SetButtonObserver([](unsigned short buttons) { xricon::SetActive((buttons & 0x1000) != 0); });
            }
#else
            const bool promptDraws = false;
#endif
            if (decalLight) {
                gfx::EnableStereoDecalFix();
                if (GetPrivateProfileIntW(L"RaptureVR", L"ReadbackNoWait", 0, ini.c_str())) {
                    const bool tinyReadback = GetPrivateProfileIntW(L"RaptureVR", L"ReadbackNoWaitSmall", 0, ini.c_str()) != 0;
                    gfx::EnableReadbackNoWait(tinyReadback, static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"ReadbackSmallMaxStale", 8, ini.c_str())));
                    {
                        wchar_t farText[32]{};
                        GetPrivateProfileStringW(L"RaptureVR", L"ReadbackDepthFar", L"1.0", farText, 32, ini.c_str());
                        gfx::SetReadbackDepthMode(static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"ReadbackDepthMode", 0, ini.c_str())),
                                                  static_cast<float>(_wtof(farText)));
                    }
                    fputs(tinyReadback ? "readback: no-wait occlusion readback requested (D017) + 32x32 RGBA8 readback (E056)\n"
                                : "readback: no-wait occlusion readback requested (D017)\n", file);
                }
                fputs("decalfix: light path requested (no census); hooks install at the first Present\n", file);
            }
            const bool probe = !safeMode && (gfxProbe || describeSeconds || timingSeconds || xrScreen || decalLight || promptDraws) &&
                               gfx::InstallPresentProbe(file, logPath);
            const bool pacing = GetPrivateProfileIntW(L"RaptureVR", L"PacingCensus", 0, ini.c_str()) != 0;
            if (pacing) { fflush(file); PacingDump(logPath, "input-init"); }
            // N1 (c): read-only sampling profiler, started by the runner's request file.
            if (!safeMode && probe && GetPrivateProfileIntW(L"RaptureVR", L"SampleProfile", 0, ini.c_str())) {
                fflush(file);
                sampler::Arm(logPath, [] { return static_cast<DWORD>(gfx::PresentThreadId()); }, mainThreadId,
                             [logPath, pacing] { if (pacing) PacingDump(logPath, "scene"); });
            }
            // E023 (Phase 3 stage 1): read-only camera discovery, started by the runner's request file.
            if (!safeMode && GetPrivateProfileIntW(L"RaptureVR", L"CamProbe", 0, ini.c_str())) { fflush(file); camprobe::Arm(logPath); }
            // E028: scale the HDR sky dome (unit sphere at the centre camera) so the sun fuses in stereo.
            if (!safeMode) {
                wchar_t number[32]{};
                GetPrivateProfileStringW(L"RaptureVR", L"SkyDomeScale", L"0", number, 32, ini.c_str());
                skyfix::Options sky;
                sky.scale = static_cast<float>(_wtof(number));
                sky.scaleFlag = GetPrivateProfileIntW(L"RaptureVR", L"SkyDomeScaleFlag", 0, ini.c_str()) != 0;
                sky.mainThread = mainThreadId;
                if (sky.scale > 0) { fflush(file); skyfix::Arm(logPath, sky); }
            }
            // E028: live console-variable A/B with eye captures, started by the runner's request files.
            if (!safeMode && GetPrivateProfileIntW(L"RaptureVR", L"CvarAb", 0, ini.c_str())) { fflush(file); cvarab::Arm(logPath); }
            // E038/D029: engine stereo eyes are black with r_AntialiasingMode != 0; hold it at 0 on the VR camera path.
            if (!safeMode && GetPrivateProfileIntW(L"RaptureVR", L"VrCamera", 0, ini.c_str()) &&
                GetPrivateProfileIntW(L"RaptureVR", L"VrHoldAntialiasingOff", 0, ini.c_str())) { fflush(file); cvarab::HoldAntialiasingOff(logPath, GetPrivateProfileIntW(L"RaptureVR", L"VrMaxGraphicsSpec", 0, ini.c_str()),
                                         static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"VrSharpening", -1, ini.c_str()))); }
            // E029: gamepad pass-through log / pitch lock / synthetic steps (IAT, verified), and HUD console variables held.
            if (!safeMode) {
                pad::Options padOptions;
                // E040: the pad hook is armed by PadLog (diagnostic report every 10 s) or by the features that need it
                // (XrPad, PadNoPitch), so the shipped profile can leave the report off.
                padOptions.report = GetPrivateProfileIntW(L"RaptureVR", L"PadLog", 0, ini.c_str()) != 0;
                padOptions.log = padOptions.report ||
                                 GetPrivateProfileIntW(L"RaptureVR", L"XrPad", 0, ini.c_str()) != 0 ||
                                 GetPrivateProfileIntW(L"RaptureVR", L"PadNoPitch", 0, ini.c_str()) != 0;
                padOptions.noPitch = GetPrivateProfileIntW(L"RaptureVR", L"PadNoPitch", 0, ini.c_str()) != 0;
                padOptions.steps = GetPrivateProfileIntW(L"RaptureVR", L"PadSteps", 0, ini.c_str()) != 0;
                if (padOptions.log) { fflush(file); pad::Arm(logPath, padOptions); }
                wchar_t hudList[512]{};
                GetPrivateProfileStringW(L"RaptureVR", L"HudCvars", L"", hudList, 512, ini.c_str());
                // E056: VrHoldCvars uses the same verified hold thread for engine variables (coverage-buffer reprojection).
                wchar_t holdList[512]{};
                GetPrivateProfileStringW(L"RaptureVR", L"VrHoldCvars", L"", holdList, 512, ini.c_str());
                if (holdList[0]) {
                    if (hudList[0] && wcslen(hudList) + 1 < 511) wcscat_s(hudList, L";");
                    if (wcslen(hudList) + wcslen(holdList) < 511) wcscat_s(hudList, holdList);
                }
                if (hudList[0]) { fflush(file); hud::SetDump(GetPrivateProfileIntW(L"RaptureVR", L"VrHoldCvarsDump", 0, ini.c_str()) != 0); hud::Arm(logPath, hudList); }
                if (GetPrivateProfileIntW(L"RaptureVR", L"HudCursorProbe", 0, ini.c_str())) { fflush(file); hud::ArmCursorProbe(logPath); }
                if (GetPrivateProfileIntW(L"RaptureVR", L"HideHardwareCursor", 0, ini.c_str())) { fflush(file); hud::ArmHideCursor(logPath); }
                if (GetPrivateProfileIntW(L"RaptureVR", L"InteractionPromptProbe", 0, ini.c_str())) { fflush(file); iconprobe::Arm(logPath); }
                if (GetPrivateProfileIntW(L"RaptureVR", L"InteractionPromptWatch", 0, ini.c_str())) { fflush(file); iconprobe::ArmWatch(logPath); }
#ifdef RAPTURE_OPENXR
                {   // E034: the game's prompt events (trace) / own icon signal and hiding the game's prompt.
                    prompthook::Options prompt;
                    prompt.trace = GetPrivateProfileIntW(L"RaptureVR", L"PromptTrace", 0, ini.c_str()) != 0;
                    // E036: the four-dot prompt is not a SHUDEvent (E034); the icon signal and hiding moved to prompt_draw.
                    prompt.icon = false;
                    prompt.hide = false;
                    prompt.mainThread = mainThreadId;
                    if (prompt.trace || prompt.icon) { fflush(file); prompthook::Arm(logPath, prompt); }
                }
#endif
            }
            if ((stereo && hotkeys) || (probe && gfxProbe)) StartKeys(file, logPath, stereo && hotkeys, stereoMode, stereoOutput);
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
    const HRESULT result = fn ? fn(instance, version, iid, output, outer) : E_FAIL;
#ifdef RAPTURE_OPENXR
    if (SUCCEEDED(result) && output && *output) dimouse::OnCreate(*output);   // E042 (no-op unless armed)
#endif
    return result;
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
