// Phase 6 (E031): drive the game's own menu mouse from the VR laser.
//
// The game's menus (Scaleform through CryEngine's hardware mouse, global exe+0x1EBCE08) take the mouse
// from the game window's messages and from GetCursorPos. While the laser points at the cinema screen,
// Point() posts WM_MOUSEMOVE with the client position under the laser and, when the hook is armed,
// the exe's GetCursorPos import answers that same position (converted to screen coordinates), so
// hover and click agree even where the window extends past the monitor. Button() posts
// WM_LBUTTONDOWN/UP there. Release() hands the mouse back (real GetCursorPos again).
//
// The GetCursorPos hook is installed only if the exe's import slot for user32!GetCursorPos holds
// exactly the address user32 exports (checked before and after the write); otherwise it is refused
// and only the window messages are used. Nothing else in the game is written.
#pragma once
#include <Windows.h>
#include <filesystem>

namespace menuptr {
// False when the hook was refused (logged); window messages still work then.
bool Arm(const std::filesystem::path& log);
void SetWindow(HWND window);
// u, v in 0..1 of the window's client area (top-left origin). Thread-safe.
void Point(float u, float v);
void Button(bool down);
void Release();
bool Active();
// Test hook (no game): the slot search on an arbitrary module's import table. Returns the slot or nullptr.
void** FindImportSlot(HMODULE module, const char* dll, const char* function, void* expected);
}
