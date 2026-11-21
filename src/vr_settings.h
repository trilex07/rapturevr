// Phase 6 (E031): runtime VR settings shared between the in-headset settings panel (src/xr_laser.cpp)
// and the code that acts on them. Values start from the INI ([RaptureVR] section) and may change at
// runtime from the panel; readers must call the getter each time instead of caching the INI value.
//
// VrAimMode — which direction the left stick walks (user: "tam gdzie głowa / tam gdzie pad / jak gra"):
//   0 = game (default, current behaviour: the game's own body yaw), 1 = head, 2 = right controller.
// The mechanism behind it lives in the aim/locomotion work (src/vr_camera.cpp / src/pad_input.cpp,
// separate session); this header only holds the shared value.
#pragma once
#include <filesystem>

namespace vrsettings {
enum AimMode : int { AimGame = 0, AimHead = 1, AimController = 2 };
void Load(const std::filesystem::path& ini);
int AimMode();
void SetAimMode(int mode);   // clamped to 0..2; logged by the caller

// D027 foveated rendering (src/foveation.cpp): 0 off, 1 fixed, 2 eye tracked (fixed while no fresh gaze).
// INI `FoveatedRendering` (default 0). FoveationAvailable() is true once NVAPI VRS is installed (set by
// the foveation module); the VR panel shows the row disabled otherwise. Status text: fovea::StatusLabel().
enum FoveationMode : int { FoveaOff = 0, FoveaFixed = 1, FoveaEye = 2 };
int FoveationMode();
void SetFoveationMode(int mode);   // clamped to 0..2
bool FoveationAvailable();
void SetFoveationAvailable(bool available);

// D028 locomotion options (VR panel rows "Walk speed" and "Snap turn"):
// WalkSpeedPercent — the game's walking speed as a percentage of its own (CVar pl_movement.speedScale x percent/100,
//   applied by src/pad_input.cpp on the main thread); INI `VrWalkSpeed`, 50..200 in steps of 10, default 100.
// SnapTurnDeg — 0 = smooth turning with the right stick (game behaviour); 30/45/60 = a right-stick flick turns the
//   body by that many degrees once (src/snap_turn.h, applied through src/vr_aim.cpp); INI `VrSnapTurnDeg`.
constexpr int WalkSpeedMin = 50, WalkSpeedMax = 200, WalkSpeedStep = 10;   // above ~200 % the game caps the speed (E037)
int WalkSpeedPercent();
void SetWalkSpeedPercent(int percent);   // clamped and rounded to the step
int SnapTurnDeg();
void SetSnapTurnDeg(int degrees);        // anything other than 30/45/60 -> 0
int ClampWalkSpeed(int percent);
int ClampSnapTurn(int degrees);
}
