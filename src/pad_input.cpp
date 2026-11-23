// See pad_input.h.
#include "pad_input.h"
#include <Windows.h>
#include <Xinput.h>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include "snap_turn.h"
#include "vr_aim.h"
#include "vr_settings.h"
#ifdef RAPTURE_OPENXR
#include "xr_screen.h"
#endif

namespace pad {
namespace {
// Pinned exe (SHA256 4B9E527D...4C1FEF): XINPUT1_3.dll import address table, by-ordinal imports.
constexpr std::uint32_t rvaIat = 0x1A43438;
constexpr WORD iatOrdinals[3] = {3, 4, 2};   // XInputSetState, XInputGetCapabilities, XInputGetState
constexpr int slotCaps = 1, slotState = 2;
// E025: the system object keeps the game's view camera (CCamera, 3x4 matrix first) at +0x13420.
constexpr std::uint32_t rvaSystemGlobal = 0x1EBCD50, viewCameraOffset = 0x13420;
// D028: IConsole* (E023); IConsole::GetCVar +0xB8, ICVar::GetFVal +0x20, Set(float) +0x40 (cl_fov, E024).
constexpr std::uint32_t rvaConsoleGlobal = 0x1EBCDA8;

using GetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
using GetCapsFn = DWORD(WINAPI*)(DWORD, DWORD, XINPUT_CAPABILITIES*);

std::filesystem::path logPath;
Options options;
std::uint8_t* exe{};
GetStateFn realGetState{};
GetCapsFn realGetCaps{};

struct Step { DWORD until{}; SHORT lx{}, ly{}, rx{}, ry{}; WORD buttons{}; BYTE lt{}; };
std::mutex stepLock;
Step step;                       // active synthetic step (until == 0: none)
std::atomic<bool> virtualPad{};  // slot 0 reported connected (PadSteps, after the first step)
std::atomic<DWORD> virtualPacket{1};
long stickRotated{};   // E072: polls with the left stick rotated for head walk (10 s report)
std::atomic<long> injectedTotal{0};
// E030: controller pad (XrPad) state from the render thread.
std::atomic<bool> externalOn{};
std::mutex externalLock;
External external{};
bool externalActive{};
long externalPolls{};

// Statistics since the last report (game thread writes, report on the same thread).
struct Stats {
    long polls{}, connectedPolls[4]{}, injected{}, pitchZeroed{}, capsCalls{}, snapZeroed{}, snaps{};
    int maxLx{}, maxLy{}, maxRx{}, maxRy{}, maxLt{}, maxRt{};
    WORD buttons{};
} stats;
bool wasConnected[4]{};
DWORD lastReport{};
DWORD pollThread{};

// The proxy keeps RaptureVR.log open (no write sharing) during input init; lines that cannot be
// written then are kept and written before the next line that can.
std::string pendingLog;
std::mutex logLock;
void Log(const char* format, ...)
{
    char line[1024];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(line, sizeof line, format, arguments);
    va_end(arguments);
    std::lock_guard<std::mutex> guard(logLock);
    FILE* file{};
    if (_wfopen_s(&file, logPath.c_str(), L"a") || !file) { if (pendingLog.size() < 16384) pendingLog += line; return; }
    if (!pendingLog.empty()) { fputs(pendingLog.c_str(), file); pendingLog.clear(); }
    fputs(line, file);
    fclose(file);
}

// Yaw (degrees) of the game's view camera; NaN when it cannot be read.
float ViewYaw()
{
    float m[12]{};
    __try {
        const std::uint8_t* system = *reinterpret_cast<std::uint8_t* const*>(exe + rvaSystemGlobal);
        if (!system) return NAN;
        std::memcpy(m, system + viewCameraOffset, sizeof m);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return NAN; }
    // CryEngine: column 1 of the 3x4 matrix is forward (+Y in camera space).
    const float fx = m[1], fy = m[5];
    if (!(std::fabs(fx) + std::fabs(fy) > 1e-3f)) return NAN;
    return std::atan2(-fx, fy) * 57.29578f;
}

int Abs(int v) { return v < 0 ? -v : v; }

// ---- D028 walk speed: CVar pl_movement.speedScale = the game's own value x VrWalkSpeed / 100 (main thread) ----
void* FindCVar(const char* name)
{
    __try {
        void* console = *reinterpret_cast<void* const*>(exe + rvaConsoleGlobal);
        if (!console) return nullptr;
        using Fn = void*(__fastcall*)(void*, const char*);
        return (*reinterpret_cast<Fn**>(console))[0xB8 / 8](console, name);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
float CVarF(void* var) { using Fn = float(__fastcall*)(void*); return reinterpret_cast<Fn>((*reinterpret_cast<void***>(var))[0x20 / 8])(var); }
void CVarSetF(void* var, float v) { using Fn = void(__fastcall*)(void*, float); reinterpret_cast<Fn>((*reinterpret_cast<void***>(var))[0x40 / 8])(var, v); }

// E037: the game itself sets pl_movement.speedScale many times a second (≈1.30–1.37 while walking at the start view,
// absolute values, not derived from the previous one), so a one-off write lasts under a second. Every poll (once per
// main-thread frame) the value found is taken as the game's own when it differs from our last write, and the scaled
// value is written back. Statistics go into the 10 s pad report.
// E042: the same enforcement for the smooth turn speed (CVar cl_sensitivityController, "Expecting 0.0f to 2.0f").
struct ScaledCVar {
    const char* name;     // CVar
    const char* what;     // log label
    float maxValue;       // upper bound of the written value (0 = none)
    void* var{};
    bool refused{};
    struct Stats { long gameWrites{}, ourWrites{}; float baseMin{1e9f}, baseMax{}; } stats;
    float base{-1}, written{-1};
    int applied{100};

    void Apply(int want, DWORD now)
    {
        if (refused) return;
        if (want == 100 && written < 0) { applied = 100; return; }   // the game's own value: nothing to do
        if (!var && !(var = FindCVar(name))) { refused = true; Log("pad: %s: %s not found; refused\n", what, name); return; }
        const float current = CVarF(var);
        if (!(current > 0.001f && current < 20.f)) { refused = true; Log("pad: %s: %s=%g unexpected; refused\n", what, name, current); return; }
        if (written < 0 || std::fabs(current - written) > 1e-4f) {
            base = current;   // the game (or the console) set it since our last write
            ++stats.gameWrites;
            stats.baseMin = std::fmin(stats.baseMin, current);
            stats.baseMax = std::fmax(stats.baseMax, current);
        }
        if (want != applied) {
            Log("pad: %s %d %% -> %d %% (game value %g) tick=%lu\n", what, applied, want, base, now);
            applied = want;
        }
        if (want == 100) {
            // Back to the game's value: restore its last value if ours is still in place, then stop writing.
            if (std::fabs(current - written) <= 1e-4f) CVarSetF(var, base);
            written = -1;
            return;
        }
        float target = base * want / 100.f;
        if (maxValue > 0 && target > maxValue) target = maxValue;
        if (std::fabs(current - target) > 1e-4f) {
            CVarSetF(var, target);
            ++stats.ourWrites;
        }
        written = CVarF(var);
        if (std::fabs(written - target) > 1e-3f) { refused = true; Log("pad: %s: Set(%g) read back %g; refused\n", what, target, written); }
    }
    void Report()
    {
        if (stats.gameWrites || stats.ourWrites)
            Log("pad: %s %d %%: game set %s %ld times (%.3f..%.3f), mod wrote %ld times, now %.3f\n", what, applied, name,
                stats.gameWrites, stats.baseMin, stats.baseMax, stats.ourWrites, written);
        stats = {};
    }
};
ScaledCVar walkCvar{"pl_movement.speedScale", "walk speed", 0.f};
ScaledCVar turnCvar{"cl_sensitivityController", "turn speed", 2.f};

void ApplyWalkSpeed(DWORD now)
{
    walkCvar.Apply(vrsettings::WalkSpeedPercent(), now);
    turnCvar.Apply(vrsettings::TurnSpeedPercent(), now);
}

// E044 comfort vignette input.
std::atomic<float> motionAmount{0.f};
std::atomic<ULONGLONG> motionTick{0}, snapPulseUntil{0};
// ---- D028 snap turn (slot 0, main thread) ----
snap::State snapState;
void SnapTurn(XINPUT_GAMEPAD& g)
{
    const int snapDeg = vrsettings::SnapTurnDeg();
    const snap::Result r = snap::Filter(snapState, snapDeg, g.sThumbRX, g.bLeftTrigger);
    if (r.zeroStickX && g.sThumbRX) { g.sThumbRX = 0; ++stats.snapZeroed; }
    // E037 fallback for mode 0 while vraim has no verified view-angle location: turn with the game's own stick turning,
    // full deflection, until the game camera's yaw has moved by the step (closed loop, ≤1.5 s). A fast turn, not a cut.
    static struct { bool on{}; int deg{}; float startYaw{}; DWORD start{}; } assist;
    auto cameraYaw = [](float* yaw) {
        float m[12]{};
        if (!vraim::GameCamera(m)) return false;
        *yaw = std::atan2(-m[1], m[5]) * 57.29578f;   // stick right = yaw decreasing (e37-loco3)
        return true;
    };
    if (assist.on) {
        float yaw{};
        const DWORD now = GetTickCount();
        const float turned = cameraYaw(&yaw) ? std::remainder(assist.startYaw - yaw, 360.f) * (assist.deg > 0 ? 1.f : -1.f) : 0.f;
        if (turned >= std::abs(assist.deg) - 1.5f || now - assist.start > 1500 || snapDeg == 0) {
            assist.on = false;
            Log("pad: snap fallback %+d deg done: turned %.1f deg in %lu ms\n", assist.deg, turned, now - assist.start);
        } else {
            g.sThumbRX = assist.deg > 0 ? 32767 : -32767;
        }
        return;
    }
    if (r.turnDeg) {
        ++stats.snaps;
        snapPulseUntil.store(GetTickCount64() + 300);
        const bool queued = vraim::RequestSnap(r.turnDeg);
        float yaw{};
        if (!queued && vraim::Mode() == 0 && cameraYaw(&yaw)) {
            assist = {true, r.turnDeg, yaw, GetTickCount()};
            g.sThumbRX = r.turnDeg > 0 ? 32767 : -32767;
        }
        Log("pad: snap turn %+d deg %s (aim mode %d) tick=%lu\n", r.turnDeg, queued ? "queued" : assist.on ? "by stick (fallback)" : "dropped",
            vraim::Mode(), GetTickCount());
    }
}

void Report(DWORD now)
{
    Log("pad: polls=%ld connected=[%ld %ld %ld %ld] capsCalls=%ld maxL=(%d,%d) maxR=(%d,%d) trig=(%d,%d) buttons=0x%04X injected=%ld pitchZeroed=%ld snaps=%ld snapZeroed=%ld controllerPolls=%ld thread=%lu viewYaw=%.1f headWalkRotated=%ld\n",
        stats.polls, stats.connectedPolls[0], stats.connectedPolls[1], stats.connectedPolls[2], stats.connectedPolls[3],
        stats.capsCalls, stats.maxLx, stats.maxLy, stats.maxRx, stats.maxRy, stats.maxLt, stats.maxRt, stats.buttons,
        stats.injected, stats.pitchZeroed, stats.snaps, stats.snapZeroed, externalPolls, pollThread, ViewYaw(), stickRotated);
    walkCvar.Report();
    turnCvar.Report();
    stats = {};
    externalPolls = 0;
    stickRotated = 0;
    lastReport = now;
}

std::atomic<void (*)(unsigned short)> buttonObserver{nullptr};
std::atomic<void (*)()> pollTask{nullptr};   // E064 lab hook

float StickPart(short v)
{
    float a = (v < 0 ? -static_cast<float>(v) : static_cast<float>(v)) / 32767.f;
    a = (a - 0.25f) / 0.75f;
    return a < 0 ? 0.f : a > 1 ? 1.f : a;
}
void NoteMotion(const XINPUT_GAMEPAD& g)
{
    const float walk = (std::max)(StickPart(g.sThumbLX), StickPart(g.sThumbLY));
    const float turn = g.bLeftTrigger < 64 ? StickPart(g.sThumbRX) : 0.f;
    motionAmount.store((std::max)(walk, turn));
    motionTick.store(GetTickCount64());
}

// E072: head walk without a memory write (vr_aim.h StickYaw): rotate the left stick by the head's yaw relative to the
// game camera. Transitions are logged (on, off with the reason); `stickRotated` counts polls in the 10 s report.
void HeadWalk(XINPUT_GAMEPAD& g)
{
    static bool was{};
    static const char* wasWhy = "";
    float yaw{};
    const char* why = nullptr;
    const bool on = vraim::StickYaw(&yaw, &why);
    if (on != was || (!on && why && std::strcmp(why, wasWhy))) {
        if (on) Log("pad: head walk by stick rotation ON (aim mode %d requested, head yaw %.1f deg) tick=%lu\n", vraim::WalkMode(), yaw * 57.29578f, GetTickCount());
        else if (was) Log("pad: head walk by stick rotation OFF (%s) tick=%lu\n", why ? why : "?", GetTickCount());
        was = on;
        wasWhy = why ? why : "";
    }
    // Walk segment evidence (first 300 per process): from the left stick leaving rest to its return, the game camera's
    // displacement heading vs where the stick points in the world (game yaw + head yaw + stick angle; head yaw 0 in
    // mode game). Logged when the segment covers >= 0.3 m.
    static int segments{};
    static bool walking{};
    static float startPos[3]{}, expect{};
    // E073 (L4 play10 errors -19 / -54 deg): the net heading of a segment differs from the release-time stick direction
    // whenever the player turns or slides along a wall during it. Also logged: the per-poll error weighted by the
    // distance of that poll (`path error`) and the spread of the stick's world direction over the segment (`turned`).
    static float lastPos[2]{}, errSum{}, pathLen{}, expMin{}, expMax{}, expRef{};
    const bool deflected = g.sThumbLX < -8000 || g.sThumbLX > 8000 || g.sThumbLY < -8000 || g.sThumbLY > 8000;
    float m[12]{};
    if (segments < 300 && vraim::GameCamera(m)) {
        const float gameYaw = std::atan2(-m[1], m[5]);
        if (deflected) {
            const float stickAngle = std::atan2(-static_cast<float>(g.sThumbLX), static_cast<float>(g.sThumbLY));   // + = left
            expect = gameYaw + (on ? yaw : 0.f) + stickAngle;
            if (!walking) {
                walking = true; startPos[0] = m[3]; startPos[1] = m[7]; startPos[2] = m[11];
                lastPos[0] = m[3]; lastPos[1] = m[7]; errSum = pathLen = 0; expRef = expect; expMin = expMax = 0;
            } else {
                const float ddx = m[3] - lastPos[0], ddy = m[7] - lastPos[1], d = std::sqrt(ddx * ddx + ddy * ddy);
                if (d > 0.001f) {
                    errSum += std::remainder(std::atan2(-ddx, ddy) - expect, 6.2831853f) * d; pathLen += d;
                    lastPos[0] = m[3]; lastPos[1] = m[7];
                }
                const float rel = std::remainder(expect - expRef, 6.2831853f);
                expMin = (std::min)(expMin, rel); expMax = (std::max)(expMax, rel);
            }
        } else if (walking) {
            walking = false;
            const float dx = m[3] - startPos[0], dy = m[7] - startPos[1];
            const float dist = std::sqrt(dx * dx + dy * dy);
            if (dist >= 0.3f) {
                ++segments;
                const float heading = std::atan2(-dx, dy);
                Log("pad: walk segment %.2f m heading %.1f deg, stick points %.1f deg (error %.1f) gameYaw %.1f headWalk=%d headYaw %.1f path error %.1f turned %.0f tick=%lu\n",
                    dist, heading * 57.29578f, expect * 57.29578f, std::remainder(heading - expect, 6.2831853f) * 57.29578f,
                    gameYaw * 57.29578f, on ? 1 : 0, on ? yaw * 57.29578f : 0.f, pathLen > 0 ? errSum / pathLen * 57.29578f : 0.f,
                    (expMax - expMin) * 57.29578f, GetTickCount());
            }
        }
    }
    if (!on || (!g.sThumbLX && !g.sThumbLY)) return;
    vrm::RotateStick(g.sThumbLX, g.sThumbLY, yaw, &g.sThumbLX, &g.sThumbLY);
    ++stickRotated;
}

DWORD WINAPI HookGetState(DWORD index, XINPUT_STATE* state)
{
    DWORD result = realGetState(index, state);
    const DWORD now = GetTickCount();
    pollThread = GetCurrentThreadId();
    ++stats.polls;
    if (index == 0 && externalOn.load() && state) {
        External e; bool on;
        { std::lock_guard<std::mutex> guard(externalLock); e = external; on = externalActive; }
        if (result != ERROR_SUCCESS) { std::memset(state, 0, sizeof *state); result = ERROR_SUCCESS; }
        XINPUT_GAMEPAD& g = state->Gamepad;
        if (on) {
            // Merge with a real pad in slot 0: larger stick deflection wins, buttons OR, triggers max.
            if (Abs(e.lx) > Abs(g.sThumbLX)) g.sThumbLX = e.lx;
            if (Abs(e.ly) > Abs(g.sThumbLY)) g.sThumbLY = e.ly;
            if (Abs(e.rx) > Abs(g.sThumbRX)) g.sThumbRX = e.rx;
            if (Abs(e.ry) > Abs(g.sThumbRY)) g.sThumbRY = e.ry;
            if (e.lt > g.bLeftTrigger) g.bLeftTrigger = e.lt;
            if (e.rt > g.bRightTrigger) g.bRightTrigger = e.rt;
            g.wButtons |= e.buttons;
            ++externalPolls;
        }
        // A changing packet number tells the game the state changed.
        static XINPUT_GAMEPAD last{};
        if (std::memcmp(&last, &g, sizeof g)) { last = g; virtualPacket.fetch_add(1); }
        state->dwPacketNumber = virtualPacket.load();
    }
    if (index == 0 && options.steps && virtualPad.load() && state) {
        Step s;
        { std::lock_guard<std::mutex> guard(stepLock); s = step; }
        const bool active = s.until && static_cast<LONG>(s.until - now) > 0;
        if (result != ERROR_SUCCESS) { std::memset(state, 0, sizeof *state); result = ERROR_SUCCESS; }
        if (active) {
            state->Gamepad.sThumbLX = s.lx; state->Gamepad.sThumbLY = s.ly;
            state->Gamepad.sThumbRX = s.rx; state->Gamepad.sThumbRY = s.ry;
            state->Gamepad.wButtons |= s.buttons;
            if (s.lt > state->Gamepad.bLeftTrigger) state->Gamepad.bLeftTrigger = s.lt;
            ++stats.injected;
            injectedTotal.fetch_add(1);
        }
        // The game reads a new state only when the packet number changes: the end of a step (back to neutral)
        // must change it too, or the last stick deflection stays applied (e32-int2: kept walking after the step).
        static bool wasActive{};
        state->dwPacketNumber = active || wasActive ? virtualPacket.fetch_add(1) + 1 : virtualPacket.load();
        wasActive = active;
    }
    if (index < 4) {
        const bool connected = result == ERROR_SUCCESS;
        if (connected != wasConnected[index]) {
            wasConnected[index] = connected;
            Log("pad: slot %lu %s (tick=%lu)\n", index, connected ? "connected" : "disconnected", now);
        }
        if (connected && state) {
            ++stats.connectedPolls[index];
            if (index == 0) { HeadWalk(state->Gamepad); SnapTurn(state->Gamepad); ApplyWalkSpeed(now); }
            // Left trigger held = the game's tilt mode (rapture_tilt_enable), which needs right-stick Y.
            if (options.noPitch && state->Gamepad.sThumbRY && state->Gamepad.bLeftTrigger < 64) { state->Gamepad.sThumbRY = 0; ++stats.pitchZeroed; }
            const XINPUT_GAMEPAD& g = state->Gamepad;
            if (Abs(g.sThumbLX) > Abs(stats.maxLx)) stats.maxLx = g.sThumbLX;
            if (Abs(g.sThumbLY) > Abs(stats.maxLy)) stats.maxLy = g.sThumbLY;
            if (Abs(g.sThumbRX) > Abs(stats.maxRx)) stats.maxRx = g.sThumbRX;
            if (Abs(g.sThumbRY) > Abs(stats.maxRy)) stats.maxRy = g.sThumbRY;
            if (g.bLeftTrigger > stats.maxLt) stats.maxLt = g.bLeftTrigger;
            if (g.bRightTrigger > stats.maxRt) stats.maxRt = g.bRightTrigger;
            stats.buttons |= g.wButtons;
            if (index == 0) NoteMotion(g);
            // E072: the game reads a new state only when the packet number changes. A rotated stick changes while the
            // physical one is held still (the head turns), so give a changed state a new packet number.
            if (index == 0) {
                static XINPUT_GAMEPAD lastOut{};
                static DWORD lastPacket{};
                if (std::memcmp(&lastOut, &g, sizeof g) && state->dwPacketNumber == lastPacket)
                    state->dwPacketNumber = virtualPacket.fetch_add(1) + 1;
                lastOut = g;
                lastPacket = state->dwPacketNumber;
            }
        }
        if (index == 0) if (auto observer = buttonObserver.load()) observer(connected && state ? state->Gamepad.wButtons : 0);
        if (index == 0) if (auto task = pollTask.exchange(nullptr)) task();
    }
    if (!lastReport) lastReport = now;
    if (options.report && now - lastReport >= 10000) Report(now);
    return result;
}

DWORD WINAPI HookGetCaps(DWORD index, DWORD flags, XINPUT_CAPABILITIES* caps)
{
    ++stats.capsCalls;
    DWORD result = realGetCaps(index, flags, caps);
    if (index == 0 && (externalOn.load() || (options.steps && virtualPad.load())) && result != ERROR_SUCCESS && caps) {
        std::memset(caps, 0, sizeof *caps);
        caps->Type = XINPUT_DEVTYPE_GAMEPAD;
        caps->SubType = XINPUT_DEVSUBTYPE_GAMEPAD;
        caps->Gamepad.wButtons = 0xF3FF;
        caps->Gamepad.bLeftTrigger = caps->Gamepad.bRightTrigger = 0xFF;
        caps->Gamepad.sThumbLX = caps->Gamepad.sThumbLY = caps->Gamepad.sThumbRX = caps->Gamepad.sThumbRY = static_cast<SHORT>(0xFFC0);
        result = ERROR_SUCCESS;
    }
    return result;
}

bool WriteSlot(void** slot, void* value)
{
    DWORD old{};
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *slot = value;
    DWORD unused{};
    VirtualProtect(slot, sizeof(void*), old, &unused);
    FlushInstructionCache(GetCurrentProcess(), slot, sizeof(void*));
    return *slot == value;
}

bool Install()
{
    exe = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
    const HMODULE xinput = GetModuleHandleW(L"xinput1_3.dll");
    if (!xinput) { Log("pad: xinput1_3.dll not loaded in the game; refused (no change made)\n"); return false; }
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(xinput, path, MAX_PATH);
    const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(exe);
    const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(exe + dos->e_lfanew);
    if (nt->OptionalHeader.SizeOfImage < rvaIat + 3 * sizeof(void*)) {
        Log("pad: image too small for the pinned IAT (not the pinned exe); refused (no change made)\n");
        return false;
    }
    void** iat = reinterpret_cast<void**>(exe + rvaIat);
    for (int i = 0; i < 3; ++i) {
        const FARPROC expected = GetProcAddress(xinput, MAKEINTRESOURCEA(iatOrdinals[i]));
        if (!expected || iat[i] != reinterpret_cast<void*>(expected)) {
            Log("pad: IAT slot exe+0x%X (ordinal #%u) = %p, expected %p; refused (no change made)\n",
                static_cast<unsigned>(rvaIat + 8 * i), iatOrdinals[i], iat[i], reinterpret_cast<void*>(expected));
            return false;
        }
    }
    realGetState = reinterpret_cast<GetStateFn>(iat[slotState]);
    realGetCaps = reinterpret_cast<GetCapsFn>(iat[slotCaps]);
    if (!WriteSlot(&iat[slotCaps], reinterpret_cast<void*>(&HookGetCaps)) ||
        !WriteSlot(&iat[slotState], reinterpret_cast<void*>(&HookGetState))) {
        WriteSlot(&iat[slotCaps], reinterpret_cast<void*>(realGetCaps));
        WriteSlot(&iat[slotState], reinterpret_cast<void*>(realGetState));
        Log("pad: IAT write failed; restored\n");
        return false;
    }
    char narrow[MAX_PATH]{};
    WideCharToMultiByte(CP_UTF8, 0, path, -1, narrow, MAX_PATH, nullptr, nullptr);
    Log("pad: armed (IAT exe+0x%X verified; xinput=%s) noPitch=%d steps=%d viewYaw=%.1f\n",
        rvaIat, narrow, options.noPitch ? 1 : 0, options.steps ? 1 : 0, ViewYaw());
    return true;
}

DWORD WINAPI StepThread(LPVOID)
{
    wchar_t local[MAX_PATH]{};
    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH)) return 0;
    const auto request = std::filesystem::path(local) / L"RaptureVR" / L"captures" / (L"pad-" + std::to_wstring(GetCurrentProcessId()) + L".req");
    for (int steps = 0; steps < 64;) {
        Sleep(100);
        std::error_code error;
        if (!std::filesystem::exists(request, error)) continue;
        char line[128]{};
        if (FILE* file{}; !_wfopen_s(&file, request.c_str(), L"r") && file) {
            if (!fgets(line, sizeof line, file)) line[0] = 0;
            fclose(file);
        }
        std::filesystem::remove(request, error);
        ++steps;
        unsigned ms{}, buttons{};
        int lx{}, ly{}, rx{}, ry{};
        unsigned lt{};
        const int read = sscanf_s(line, "pad %u %d %d %d %d %x %u", &ms, &lx, &ly, &rx, &ry, &buttons, &lt);
        auto clamp = [](int v) { return static_cast<SHORT>(v < -32768 ? -32768 : v > 32767 ? 32767 : v); };
        if (read < 5 || ms > 10000) { Log("pad-step: unreadable request '%s'\n", line); continue; }
        const bool first = !virtualPad.exchange(true);
        if (first) Sleep(1500);   // let the game notice the connected pad before the first input
        const float yawBefore = ViewYaw();
        float camBefore[12]{};
        const bool haveBefore = vraim::GameCamera(camBefore);
        {
            std::lock_guard<std::mutex> guard(stepLock);
            step = {GetTickCount() + ms, clamp(lx), clamp(ly), clamp(rx), clamp(ry), static_cast<WORD>(buttons), static_cast<BYTE>(lt > 255 ? 255 : lt)};
        }
        Log("pad-step: %u ms L=(%d,%d) R=(%d,%d) buttons=0x%04X LT=%u%s viewYaw=%.1f tick=%lu\n", ms, lx, ly, rx, ry, buttons, lt,
            first ? " (slot 0 now reported connected)" : "", yawBefore, GetTickCount());
        Sleep(ms + 300);
        const float yawAfter = ViewYaw();
        Log("pad-step: done viewYaw=%.1f (delta %.1f) injectedPolls=%ld tick=%lu\n", yawAfter,
            std::remainder(yawAfter - yawBefore, 360.f), injectedTotal.load(), GetTickCount());
        // D028 evidence: the game camera's movement over the step (horizontal metres, m/s over the step time) and yaw.
        float camAfter[12]{};
        if (haveBefore && vraim::GameCamera(camAfter)) {
            const float dx = camAfter[3] - camBefore[3], dy = camAfter[7] - camBefore[7];
            const float dist = std::sqrt(dx * dx + dy * dy);
            const float yawB = std::atan2(-camBefore[1], camBefore[5]) * 57.29578f, yawA = std::atan2(-camAfter[1], camAfter[5]) * 57.29578f;
            Log("pad-step: moved %.2f m (%.2f m/s over %u ms) pos=(%.2f,%.2f,%.2f) gameYaw %.1f -> %.1f (delta %.1f) walkSpeed=%d%% snap=%d\n",
                dist, ms ? dist * 1000.f / ms : 0.f, ms, camAfter[3], camAfter[7], camAfter[11], yawB, yawA,
                std::remainder(yawA - yawB, 360.f), vrsettings::WalkSpeedPercent(), vrsettings::SnapTurnDeg());
        }
#ifdef RAPTURE_OPENXR
        xrdiag::RequestCapture();
#endif
    }
    return 0;
}
}

void EnableExternal()
{
    if (!realGetState) { Log("pad: XrPad needs PadLog (IAT hook not installed); controllers not mapped\n"); return; }
    externalOn.store(true);
    Log("pad: controller pad enabled; slot 0 reported connected\n");
}

void SetExternal(bool active, const External& state)
{
    std::lock_guard<std::mutex> guard(externalLock);
    externalActive = active;
    external = active ? state : External{};
}

float LocomotionAmount()
{
    const ULONGLONG now = GetTickCount64();
    if (now < snapPulseUntil.load()) return 1.f;
    return now - motionTick.load() > 300 ? 0.f : motionAmount.load();
}
void SetButtonObserver(void (*observer)(unsigned short buttons)) { buttonObserver.store(observer); }
bool RunOnceOnPollThread(void (*task)()) { void (*none)() = nullptr; return pollTask.compare_exchange_strong(none, task); }

void Arm(const std::filesystem::path& log, const Options& requested)
{
    logPath = log;
    options = requested;
    if (!options.log) return;
    if (!Install()) return;
    if (options.steps) {
        if (HANDLE thread = CreateThread(nullptr, 0, StepThread, nullptr, 0, nullptr)) {
            CloseHandle(thread);
            Log("pad-step: waiting for request files\n");
        }
    }
}
}
