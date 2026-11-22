// Phase 3/4 (E029): gamepad input in the VR path.
//
// The game polls XInput through its own Bin64\xinput1_3.dll (imports by ordinal: #2 XInputGetState,
// #3 XInputSetState, #4 XInputGetCapabilities; IAT at exe+0x1A43438). The proxy does not touch
// DirectInput or XInput by default. Opt-in keys:
//   PadLog=1        replace the game's IAT entries for XInputGetState / XInputGetCapabilities with a
//                   pass-through that logs what the game receives (polls, connected slots, stick and
//                   button activity, every 10 s and on connect/disconnect). Verified: the slots must
//                   hold exactly the exports of the loaded xinput1_3.dll at the pinned RVAs; refused
//                   otherwise (no change made).
//   PadNoPitch=1    (needs PadLog) zero the right stick's Y before the game sees it: in VR the view
//                   pitch is the head's; a stick pitch would tilt only the game's (invisible)
//                   camera and interaction ray. Not while the left trigger is held (the game's tilt /
//                   resonance mode reads right-stick X and Y then).
//   PadSteps=1      (needs PadLog; diagnostic) synthetic pad steps from the runner's request file
//                   %LOCALAPPDATA%\RaptureVR\captures\pad-<pid>.req, line "pad <ms> <lx> <ly> <rx> <ry> [buttonsHex] [leftTrigger 0..255]".
//                   Slot 0 is reported connected from the first step until the process ends (a pad
//                   that disappears could pause the game). An eye capture is requested after each step,
//                   and the view camera's yaw is logged before and after.
// Turning: the eye cameras use the game camera's yaw as the body yaw (D018), so the game's own
// stick turning adds to the head yaw with no further change.
#pragma once
#include <filesystem>

namespace pad {
struct Options {
    bool log{};      // arms the IAT pass-through hook (the name is historical)
    bool report{true};  // E040: the 10 s "pad: polls=..." report (PadLog=1)
    bool noPitch{};
    bool steps{};
};
void Arm(const std::filesystem::path& log, const Options& options);

// E030 (XrPad): a pad state from the tracked controllers (src/xr_input.cpp), merged into slot 0.
struct External {
    short lx{}, ly{}, rx{}, ry{};
    unsigned char lt{}, rt{};
    unsigned short buttons{};   // XINPUT_GAMEPAD_* bits
};
// Slot 0 is reported connected from now on (needs PadLog's IAT hook; logged and ignored otherwise).
void EnableExternal();
// Any thread. active=false -> neutral (focus lost, no controller): no stuck input.
void SetExternal(bool active, const External& state);
// E036: called on the polling thread with slot 0's final buttons (XINPUT_GAMEPAD_* bits) as the game receives
// them, once per poll while PadLog's hook is installed. Used to show the own interaction icon as active while A
// (interact) is held. nullptr = none.
void SetButtonObserver(void (*observer)(unsigned short buttons));
// E064 lab hook: `task` runs once on the game's polling (main) thread at the next slot-0 poll. Returns false while an
// earlier task is still queued.
bool RunOnceOnPollThread(void (*task)());
// E044: 0..1 how much the player moves or turns with the sticks right now (slot 0 as the game receives it; left stick
// outside a 25 % dead zone, right-stick X while not tilting, 1.0 for 0.3 s after a snap step). 0 when no poll for 0.3 s.
float LocomotionAmount();
}
