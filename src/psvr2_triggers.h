// E064: PSVR2 Sense adaptive triggers through the PSVR2 Toolkit C API (Bnuuy Solutions, MIT). The toolkit is loaded at
// runtime from the user's own install (psvr2_toolkit_capi_loader.dll, default
// C:\Program Files (x86)\Steam\steamapps\common\PlayStation VR2 App\PSVR2Toolkit\CAPIApps-Windows\, INI
// `Psvr2ToolkitLoader`); it is never shipped with the mod. Method reference: Tiny Tina VR src/xr/psvr2_triggers.cpp.
//
// A background thread owns every toolkit call (init, get_driver_active, set_trigger_effect; __try-guarded, serialised).
// It sends the wanted command per trigger when it changes and refreshes it every 2 s (SteamVR may reset effects). No
// toolkit / driver inactive -> one log line, everything else unchanged. Only trigger effects are used: the gaze API
// is not called (eye-tracked foveation keeps reading XR_EXT_eye_gaze_interaction through OpenXR).
//
// INI: AdaptiveTriggers=1 (0 = the toolkit is never loaded), Psvr2ToolkitLoader=<path>. Runtime on/off and strength come
// from the panel (vr_settings) through the render thread's Want() calls.
#pragma once
#include <filesystem>
#include "haptics_policy.h"

namespace psvr2 {
void Configure(const std::filesystem::path& log, const std::filesystem::path& ini);
// Starts the worker once (after the XR session exists). No-op when AdaptiveTriggers=0.
void Start();
// Any thread: wanted effect for 0 = left, 1 = right trigger. `why` (static string) is logged on a change.
void Want(int controller, const haptics::TriggerCommand& command, const char* why);
// Any thread: a temporary effect on both triggers for `ms`, then back to the wanted ones (memory scene start).
void Burst(const haptics::TriggerCommand& command, int ms);
// 0 untried / starting, 1 toolkit + driver active, -1 toolkit not available, 2 toolkit loaded, driver not active.
int Status();
}
