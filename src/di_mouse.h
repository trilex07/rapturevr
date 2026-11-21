// Phase 6 (E042): laser hover in the game's menus through the game's own DirectInput mouse.
//
// E031 found that the menus move their selection only on a mouse-movement event and then read the (hooked,
// see menu_pointer.h) cursor position; SendInput nudges did not show hover at L3 (e31-laser8/9). This proxy
// is the game's dinput8.dll, so the movement can be handed to the game where it reads it: when the game
// creates the system mouse (IDirectInput8::CreateDevice with GUID_SysMouse), the mouse device's
// GetDeviceData / GetDeviceState answers gain the laser's movement (DIMOFS_X/Y records, lX/lY) after the
// real call. Only while menu_pointer holds the menu mouse (laser on the cinema screen); otherwise the
// answers are the real ones untouched.
//
// Hooks are vtable slot writes in the live dinput8 objects, each checked first (the slot must hold an
// address inside the system dinput8.dll; compare-exchange). Anything unexpected refuses (logged) and the
// window-message / SendInput path of menu_pointer stays.
#pragma once
#include <Windows.h>
#include <filesystem>

namespace dimouse {
// Opt-in: XrLaser=1 and LaserMouseInject (default 1). Call before the first DirectInput8Create returns.
void Arm(const std::filesystem::path& log);
// After the real DirectInput8Create succeeded (`object` is the IDirectInput8A/W the game receives).
void OnCreate(void* object);
// True once the game's mouse device is hooked (menu_pointer then skips the SendInput nudges).
bool Hooked();
// Queues relative movement for the game's next mouse read (any thread). Clamped to +-64 per axis.
void AddMove(long dx, long dy);
// Test hook (no game): appends pending movement to a DIDEVICEOBJECTDATA buffer as the hook does.
// `count` is in/out (records present -> records after), `capacity` the caller's buffer size in records.
void InjectForTest(void* records, DWORD recordSize, DWORD& count, DWORD capacity);
}
