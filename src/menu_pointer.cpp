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

BOOL WINAPI HookGetCursorPos(LPPOINT point)
{
    const HWND w = window.load();
    if (active.load() && w && point) {
        POINT p{clientX.load(), clientY.load()};
        if (ClientToScreen(w, &p)) { *point = p; return TRUE; }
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
    if (was && x == clientX.load() && y == clientY.load()) { if (!di) Nudge(false); return; }
    const long dx = x - clientX.load(), dy = y - clientY.load();
    clientX.store(x);
    clientY.store(y);
    Post(WM_MOUSEMOVE);
    // The position is stored first, so the game's next mouse read (which then reads the hooked GetCursorPos) sees
    // the movement and the new position together. Real laser direction; at least one pixel.
    if (di) dimouse::AddMove(dx ? dx : 1, dy);
    else Nudge(true);
    if (!was) hud::SuspendCursorHide(true);
    if (!was) Log("menu-pointer: laser takes the menu mouse at (%ld,%ld) tick=%llu\n", x, y, GetTickCount64());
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
    if (active.exchange(false)) Log("menu-pointer: mouse handed back (moves=%ld clicks=%ld nudges=%ld) tick=%llu\n", moves, clicks, nudges, GetTickCount64());
}

bool Active() { return active.load(); }
}
