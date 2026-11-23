// Phase 3/4: the game camera (interaction ray, walking direction) follows the head or the right
// controller instead of the stick-only game view.
//
// VrAimMode (INI, opt-in): 0 game (the game's own camera, D018 behaviour), 1 head, 2 right controller.
// In modes 1/2 the game's view rotation is written each frame (main thread) to the target's yaw and
// pitch, and the eye cameras use an own body yaw that the game's own turning (stick) accumulates into,
// so the head rotation is not applied twice. The write location is found and byte-checked at run
// time (see vr_aim.cpp); anything unexpected refuses and the mode falls back to 0.
//
// AimProbe=1 (diagnostic, L3): request file %LOCALAPPDATA%\RaptureVR\captures\aim-<pid>.req,
// "aim discover": scans memory for copies of the game camera's rotation, narrows them with
// synthetic pad turns, and tests which one the game reads back (logged as `aim-probe:`).
#pragma once
#include <filesystem>
#include "vr_math.h"

namespace vraim {
struct Options {
    int mode{};        // VrAimMode
    bool probe{};      // AimProbe
    bool log{true};
};
void Arm(const std::filesystem::path& log, const Options& options);

// Live setter for a later in-game VR settings menu (any thread). Returns the mode now in effect
// (a request for 1/2 stays 0 while the write location is not verified).
int SetMode(int mode);
int Mode();

// D028 snap turn (any thread): turn the body by turnDeg (+ = right) once, on the next main-thread frame.
// Modes 1/2: added to the own body yaw. Mode 0: added to the game's view-angle yaw (located in the background while
// VrSnapTurnDeg > 0). Returns false (logged, step dropped) while mode 0 has no verified location yet.
bool RequestSnap(int turnDeg);
// E072: the walking mode the player gets now. Head (1) / controller (2) walk either through the located view-angle write
// (Mode() != 0) or, until then, by rotating the left stick (StickYaw) - so a requested 1/2 is always in effect.
int WalkMode();
// E072 (pad polling thread): yaw (radians, Cry + = left) to rotate the left stick by so the game, walking along its own
// camera, walks where the head (1) / right controller (2) points. True only while mode 1/2 is requested, the view-angle
// write is not in effect, and a scene frame with a tracked target was seen in the last 250 ms (no menus, loads,
// cutscenes). *why gets a short reason when false.
bool StickYaw(float* yaw, const char** why);
// The game's own camera (Matrix34, translation in m[3], m[7], m[11]) of the last scene frame; false before the first.
// Used for L3 evidence (walk distance, turn angle per pad step).
bool GameCamera(float m[12]);

// Main thread, once per frame from vr_camera (left-eye SetCamera): the game's own camera of this frame
// (Matrix34), and when tracked the recentred head and right-controller aim orientations in Cry axes.
// Returns true when an aim mode is active; *bodyYaw is then the yaw the eye cameras must use.
bool OnFrame(const float gameCamera[12], const vrm::Q* head, const vrm::Q* aim, float* bodyYaw);
// Body yaw of the last frame for the culling camera (earlier in the frame); false when no aim mode is active.
bool BodyYaw(float* yaw);
// AimProbe (L3 only): a synthetic head orientation relative to the body ('aim target' / 'aim sweep' requests)
// that vr_camera uses instead of the tracked one, so eye captures show what a head turn would show.
bool SyntheticHead(vrm::Q* head);
}
