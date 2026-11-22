// See menu_pointer.h.
#include "menu_pointer.h"
#include "di_mouse.h"
#include "hud_hide.h"
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace menuptr {
namespace {
std::filesystem::path logPath;
std::atomic<HWND> window{nullptr};
std::atomic<bool> active{false}, down{false};
std::atomic<long> clientX{0}, clientY{0};
using GetCursorPosFn = BOOL(WINAPI*)(LPPOINT);
GetCursorPosFn realGetCursorPos{};
void** slot{};
std::atomic<bool> park{false};
std::atomic<long> parks{0};
long moves{}, clicks{};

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

bool Oversized(HWND w, RECT& wr)
{
    const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN), vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    return GetWindowRect(w, &wr) && (wr.left < vx || wr.top < vy || wr.right > vx + vw || wr.bottom > vy + vh);
}
std::atomic<long> cursorCalls{0};
BOOL WINAPI HookGetCursorPos(LPPOINT point)
{
    const HWND w = window.load();
    if (cursorCalls.fetch_add(1) < 3) {   // E062 diagnostic: who reads the cursor, and where it is
        POINT real{}; realGetCursorPos(&real); RECT wr{}; GetWindowRect(w, &wr);
        Log("menu-pointer: GetCursorPos call %ld: real (%ld,%ld), window rect (%ld,%ld)-(%ld,%ld), laser active=%d park=%d\n",
            cursorCalls.load(), real.x, real.y, wr.left, wr.top, wr.right, wr.bottom, active.load() ? 1 : 0, park.load() ? 1 : 0);
    }
    if (active.load() && w && point) {
        POINT p{clientX.load(), clientY.load()};
        if (ClientToScreen(w, &p)) { *point = p; return TRUE; }
    }
    if (park.load() && w && point) {   // E062: window larger than the desktop -> the real cursor maps onto a menu item
        RECT wr{};
        if (Oversized(w, wr)) {
            POINT p{0, 0};
            if (ClientToScreen(w, &p)) {
                if (parks.fetch_add(1) == 0)
                    Log("menu-pointer: window %ldx%ld at (%ld,%ld) extends past the desktop: real cursor answered as client (0,0) while the laser is off the menu (E062)\n",
                        wr.right - wr.left, wr.bottom - wr.top, wr.left, wr.top);
                *point = p; return TRUE;
            }
        }
    }
    return realGetCursorPos(point);
}

// E042: when di_mouse hooked the game's DirectInput mouse, laser movement goes there instead (no SendInput).
// e31-laser5..7: the game's menu updates hover only on real mouse movement (DirectInput deltas); window
// messages alone move the drawn cursor but not the selection. After the laser moves, one 1-pixel relative
// move (alternating sign, so the real cursor does not drift) is sent with SendInput, at most every 30 ms,
// and only while the game window is in the foreground. The menu then reads the position from GetCursorPos
// (hooked: the laser position). A move pending when throttled is sent on a later call.
DWORD lastNudge{};
bool nudgeSign{};
long nudges{};
std::atomic<DWORD> nudgeUntil{0};
// E042 (e42-hover2/3): single movement events through the DirectInput mouse moved the selection in some cases only
// (the first move never; in e42-hover3 not the second either). After each laser move the menu now gets movement for
// 300 ms: +-2 px of alternating sign at most every 20 ms (net zero; the position comes from the hooked GetCursorPos).
std::atomic<ULONGLONG> burstUntil{0}, lastBurst{0};
std::atomic<bool> burstSign{false};
std::atomic<long> bursts{0};
// e42-hover4: with the burst, every laser move moved the selection except the first one after taking the menu (the
// menu seems to switch from pad to mouse there and re-evaluate hover only on a later position change). 100 ms after
// taking the menu the hooked position moves 1 px right, 100 ms later back (with movement), once per take.
std::atomic<ULONGLONG> takeTick{0};
std::atomic<int> jiggleStage{2};
std::atomic<long> jiggleDx{0};   // the 1-px offset currently applied to clientX (Point compares without it)
void Post(UINT message);
void Jiggle()
{
    const int stage = jiggleStage.load();
    if (stage >= 2) return;
    const ULONGLONG since = GetTickCount64() - takeTick.load();
    if (since < static_cast<ULONGLONG>(100 * (stage + 1))) return;
    jiggleStage.store(stage + 1);
    const long d = stage == 0 ? 1 : -1;
    jiggleDx.fetch_sub(d);
    clientX.fetch_add(d);
    Post(WM_MOUSEMOVE);
    dimouse::AddMove(d, 0);
    if (stage == 1) Log("menu-pointer: 1-px position jiggle after taking the menu done (%llu ms)\n", since);
}
void Burst(bool moved)
{
    const ULONGLONG now = GetTickCount64();
    if (moved) { burstUntil.store(now + 300); lastBurst.store(now); return; }   // the move itself was just queued
    if (now >= burstUntil.load() || now - lastBurst.load() < 20) return;
    lastBurst.store(now);
    const bool sign = !burstSign.load();
    burstSign.store(sign);
    dimouse::AddMove(sign ? 2 : -2, 0);
    bursts.fetch_add(1);
}
void Nudge(bool moved)
{
    // e31-laser8: a single 1-px move per laser move was not enough; e31-laser7 (10 x 2 px over 300 ms) was.
    // After each laser move: 2-px moves of alternating sign every 30 ms for 180 ms (net zero).
    const DWORD now = GetTickCount();
    if (moved) nudgeUntil.store(now + 180);
    if (static_cast<long>(nudgeUntil.load() - now) < 0) return;
    if (now - lastNudge < 30) return;
    const HWND w = window.load();
    if (!w || GetForegroundWindow() != w) return;
    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dx = nudgeSign ? 2 : -2;
    input.mi.dwFlags = MOUSEEVENTF_MOVE;
    if (SendInput(1, &input, sizeof input) == 1) { nudgeSign = !nudgeSign; ++nudges; }
    lastNudge = now;
}

void Post(UINT message)
{
    const HWND w = window.load();
    if (!w) return;
    WPARAM keys = down.load() ? MK_LBUTTON : 0;
    PostMessageW(w, message, keys, MAKELPARAM(static_cast<short>(clientX.load()), static_cast<short>(clientY.load())));
}
}

void** FindImportSlot(HMODULE module, const char* dll, const char* function, void* expected)
{
    auto* base = reinterpret_cast<unsigned char*>(module);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return nullptr;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return nullptr;
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return nullptr;
    for (auto* d = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); d->Name; ++d) {
        if (_stricmp(reinterpret_cast<const char*>(base + d->Name), dll)) continue;
        auto** iat = reinterpret_cast<void**>(base + d->FirstThunk);
        const auto* names = d->OriginalFirstThunk ? reinterpret_cast<const IMAGE_THUNK_DATA*>(base + d->OriginalFirstThunk) : nullptr;
        for (size_t i = 0; iat[i]; ++i) {
            bool named = false;
            if (names && names[i].u1.AddressOfData && !IMAGE_SNAP_BY_ORDINAL(names[i].u1.Ordinal)) {
                const auto* byName = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names[i].u1.AddressOfData);
                named = !std::strcmp(reinterpret_cast<const char*>(byName->Name), function);
            }
            // Name match when the name table exists; otherwise (or bound by ordinal) the resolved address decides.
            if ((named || !names) && iat[i] == expected) return &iat[i];
            if (named) return nullptr;   // named slot but a different address: someone else hooked it
        }
    }
    return nullptr;
}

bool Arm(const std::filesystem::path& log)
{
    if (slot) return true;   // E062: armed by the laser or by the cursor park, once
    logPath = log;
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    realGetCursorPos = user32 ? reinterpret_cast<GetCursorPosFn>(GetProcAddress(user32, "GetCursorPos")) : nullptr;
    if (!realGetCursorPos) { Log("menu-pointer: user32!GetCursorPos missing; hook refused (window messages only)\n"); return false; }
    void** found = FindImportSlot(GetModuleHandleW(nullptr), "user32.dll", "GetCursorPos", reinterpret_cast<void*>(realGetCursorPos));
    if (!found) { Log("menu-pointer: exe import slot for user32!GetCursorPos not found or not original; hook refused (window messages only)\n"); return false; }
    DWORD old{};
    if (!VirtualProtect(found, sizeof(void*), PAGE_READWRITE, &old)) { Log("menu-pointer: VirtualProtect failed; hook refused\n"); return false; }
    void* expected = reinterpret_cast<void*>(realGetCursorPos);
    const bool swapped = InterlockedCompareExchangePointer(found, reinterpret_cast<void*>(&HookGetCursorPos), expected) == expected;
    VirtualProtect(found, sizeof(void*), old, &old);
    if (!swapped) { Log("menu-pointer: import slot changed during the write; hook refused\n"); return false; }
    slot = found;
    const auto exe = reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
    Log("menu-pointer: GetCursorPos import slot exe+0x%llX verified and hooked (answers the laser position only while it points at the menu)\n",
        static_cast<unsigned long long>(reinterpret_cast<unsigned char*>(found) - exe));
    return true;
}

void SetWindow(HWND w)
{
    if (window.exchange(w) != w) Log("menu-pointer: game window %p\n", static_cast<void*>(w));
}

void Point(float u, float v)
{
    const HWND w = window.load();
    if (!w) return;
    RECT client{};
    if (!GetClientRect(w, &client) || client.right <= 0 || client.bottom <= 0) return;
    const float cu = u < 0 ? 0 : u > 1 ? 1 : u, cv = v < 0 ? 0 : v > 1 ? 1 : v;
    const long x = static_cast<long>(cu * (client.right - 1) + 0.5f), y = static_cast<long>(cv * (client.bottom - 1) + 0.5f);
    const bool was = active.exchange(true);
    const bool di = dimouse::Hooked();   // E042: movement through the game's own DirectInput mouse instead of SendInput
    if (was && x == clientX.load() + jiggleDx.load() && y == clientY.load()) {
        if (di) { Burst(false); Jiggle(); }
        else Nudge(false);
        return;
    }
    const long dx = x - clientX.load(), dy = y - clientY.load();
    clientX.store(x);
    clientY.store(y);
    jiggleDx.store(0);
    Post(WM_MOUSEMOVE);
    // The position is stored first, so the game's next mouse read (which then reads the hooked GetCursorPos) sees
    // the movement and the new position together. Real laser direction; at least one pixel.
    if (di) { dimouse::AddMove(dx ? dx : 1, dy); Burst(true); }
    else Nudge(true);
    if (!was) { hud::SuspendCursorHide(true); takeTick.store(GetTickCount64()); jiggleStage.store(0); jiggleDx.store(0); }
    if (!was) Log("menu-pointer: laser takes the menu mouse at (%ld,%ld) via %s tick=%llu\n", x, y, di ? "DirectInput mouse" : "SendInput nudges", GetTickCount64());
    ++moves;
}

void Button(bool pressed)
{
    if (!active.load() || down.exchange(pressed) == pressed) return;
    Post(pressed ? WM_LBUTTONDOWN : WM_LBUTTONUP);
    if (pressed) ++clicks;
    Log("menu-pointer: %s at (%ld,%ld) clicks=%ld moves=%ld tick=%llu\n", pressed ? "button down" : "button up",
        clientX.load(), clientY.load(), clicks, moves, GetTickCount64());
}

void Release()
{
    if (down.load()) Button(false);
    if (active.load()) hud::SuspendCursorHide(false);
    if (active.exchange(false)) Log("menu-pointer: mouse handed back (moves=%ld clicks=%ld nudges=%ld bursts=%ld) tick=%llu\n", moves, clicks, nudges, bursts.load(), GetTickCount64());
}

bool Active() { return active.load(); }
void EnablePark(bool on) { park.store(on); }
std::atomic<long> moveMsgs{0}, parkedMsgs{0};
bool ParkMouseMessage(HWND hwnd, UINT message, LPARAM& lParam)
{
    if (message != WM_MOUSEMOVE && message != WM_LBUTTONDOWN && message != WM_LBUTTONUP) return false;
    const long n = moveMsgs.fetch_add(1);
    RECT wr{};
    const bool parkIt = park.load() && !active.load() && Oversized(hwnd, wr);
    if (n < 5) Log("menu-pointer: mouse message 0x%X at client (%d,%d)%s\n", message, static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)), parkIt ? " -> parked at (0,0)" : "");
    if (!parkIt) return false;
    if (parkedMsgs.fetch_add(1) == 0) Log("menu-pointer: window larger than the desktop: real mouse messages parked at client (0,0) while the laser is off the menu (E062)\n");
    lParam = 0;
    return true;
}
}
