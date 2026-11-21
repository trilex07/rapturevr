// Phase 4 (E030): tracked controllers (PSVR2 Sense through SteamVR) as the game's gamepad.
//
// Opt-in `XrPad=1` (needs the XR screen and PadLog). An OpenXR action set is attached to the XR
// session; each frame (render thread, after xrWaitFrame) the actions are synced and turned into one
// XINPUT_GAMEPAD that src/pad_input.cpp reports in slot 0. Mapping follows the game's own action map
// (gamedata.pak Libs/Config/raptureProfile.xml, actionmap "player"/"default"):
//   left stick  -> left stick  (xi_movex/movey: walk)
//   right stick -> right stick (xi_rotateyaw: turn; with the left trigger held: tilt / resonance)
//   right trigger                    -> A        (use: interact; ui_click)
//   Cross (right a), held            -> RT       (giddyup: walk faster; user's choice "szybsze chodzenie na x")
//   Circle (right b)                 -> B        (ui_back)
//   left trigger                     -> LT       (rapture_tilt_enable)
//   Triangle (left y) or left menu   -> Start    (ui_start_pause; user's choice "pauza na trójkącie")
//   Square (left x)                  -> X
// (Sense button names as SteamVR presents them through the Touch profile: right a/b = Cross/Circle,
// left x/y = Square/Triangle.)
// Suggested bindings: oculus/touch_controller (SteamVR maps the Sense controllers to it), valve/index_controller,
// khr/simple_controller. When the session is not focused or no controller is active the pad state is neutral
// (no stuck input).
#pragma once
#ifdef RAPTURE_OPENXR
#ifndef XR_NO_PROTOTYPES
#define XR_NO_PROTOTYPES
#endif
#include <filesystem>
#include <openxr/openxr.h>

namespace xrinput {
// After xrCreateSession, before the session begins. False (and logged) on any failure: no pad then.
bool Create(PFN_xrGetInstanceProcAddr get, XrInstance instance, XrSession session, const std::filesystem::path& log);
// Session state / interaction-profile events from the XR event loop.
void OnSessionState(XrSessionState state);
void OnProfileChanged();
// Render thread, once per frame after xrWaitFrame.
void Sync();
// E031 menu laser (XrLaser=1): right-hand aim pose in `base` at `time` (focused session, tracked); false otherwise.
bool LocateRightAim(XrSpace base, XrTime time, XrPosef& pose);
// E049: left-hand aim pose (tilt by hand).
bool LocateLeftAim(XrSpace base, XrTime time, XrPosef& pose);
// While on, the right trigger is the laser's click and is not sent to the game as A (interact / ui_click).
void SetPointerMode(bool on);
bool PointerTrigger();
// E031: true once after both thumbsticks were clicked together (L3+R3 = recentre).
bool TakeRecentre();
// E042: the VR panel's "Recentre view" button: the same recentre as L3+R3 on the next frame (any thread).
void RequestRecentre();
// D027 eye-tracked foveation: before Create, whether the instance enabled XR_EXT_eye_gaze_interaction.
// Then a gaze pose action joins this action set (one attach per session).
void EnableGaze(bool on);
// Gaze direction in `base` (use the VIEW space: -Z forward) at `time`; false when not tracked/active.
bool LocateGaze(XrSpace base, XrTime time, float direction[3]);
}
#endif
