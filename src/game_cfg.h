// Phase 7 (E046): the game settings a VR start needs, applied by the mod itself so an installer only has to place files
// in Bin64 (TrilexModInstaller writes nothing outside the game folder). Opt-in `GameCfgPreset=1` (VR profile).
//
// At process start (the proxy's early thread, ~1 s before the engine reads its profile) the user's
// %USERPROFILE%\Saved Games\Rapture\game.cfg is edited:
//   first start with the mod: the original is copied once to %LOCALAPPDATA%\RaptureVR\gamecfg\game.cfg.before-vr, then
//     the start preset of tools/install.ps1 is applied (sys_spec* 1, AA 0, anisotropy 1, windowed, 2560x1440 start
//     size; the mod later resizes to the SteamVR size and holds AA at 0);
//   every later start: only r_fullscreen = 0 (the eye size resize needs a window); quality choices stay the user's.
// The original is never overwritten again; restoring it is copying the backup back (documented for uninstall).
#pragma once
#include <filesystem>
#include <string>

namespace gamecfg {
// Pure text edit (L1 tests): returns the edited game.cfg text. `first` applies the whole preset.
// E059: eyeW/eyeH (>= 64) are written as r_Width/r_Height on every start (the engine keeps its eye targets at the
// game.cfg size; a later r_Width change is rebuilt back to it). 0 = leave the size alone (old behaviour).
std::string Edit(const std::string& text, bool first, int eyeW = 0, int eyeH = 0);
// B007: the first start no longer touches sys_spec*. RestoreSpecs: when every sys_spec* line of `text` is 1 (the preset
// of builds up to 20261123), the values of `original` (the pre-VR game.cfg) are put back; otherwise `text` unchanged.
std::string RestoreSpecs(const std::string& text, const std::string& original);
// B007: `guardText` = lines "name userValue guardValue" (what the GPU guard lowered in the last session; the game saves
// the lowered values on exit). Each name still at guardValue goes back to userValue.
std::string UndoGuard(const std::string& text, const std::string& guardText);
// Called by the GPU guard (cvar_ab) when it lowers a sys_spec group: appends to gamecfg\spec-guard.txt.
void NoteGuardLowered(const char* name, int userValue, int guardValue);
// E063: INI GameCfgAnisotropy (1/2/4/8/16; 0 = leave): r_TexMin/MaxAnisotropy written by Edit on every start.
void SetAnisotropy(int n);
// Applies the preset to the real files; appends one line per action to `log`.
void Apply(const std::filesystem::path& log, int eyeW = 0, int eyeH = 0);
// E059: "WxH" (also "W H"), 256..8192, rounded down to a multiple of 8.
bool ParseSize(const std::string& text, int& w, int& h);
// E059: the eye size the mod wanted in the last session (%LOCALAPPDATA%\RaptureVR\eye-size.txt), for the next start.
bool LoadEyeSize(int& w, int& h);
// E061: INI EyeSizeCacheProfile. eye-size.txt carries the profile it was saved with (none = 0); a file from an older
// profile is ignored (EyeSizeFirstStart is used) until the watcher saves a new size with the current profile.
void SetEyeSizeCacheProfile(int profile);
int CacheProfileOf(const std::string& text);
void SaveEyeSize(int w, int h);
// E062: res-adapt state file (%LOCALAPPDATA%\RaptureVR\res-adapt.txt, format in res_adapt.h). Empty = none.
std::string LoadResAdaptText();
void SaveResAdaptText(const std::string& text);
// The EyeSizeCacheProfile set by the proxy (res-adapt state from an older profile is ignored too).
int EyeSizeCacheProfile();
// E073 upscaler: the early start thread records the eye (output) size and the engine render size it wrote into game.cfg
// (render = output x XrUpscale %, multiple of 8). xr_screen keeps the swapchain at the output size while the engine
// images arrive at the render size. False when the upscaler is off for this session.
void SetUpscaleStart(int outW, int outH, int renderW, int renderH, int percent);
bool UpscaleStart(int& outW, int& outH, int& renderW, int& renderH, int& percent);
// Render size for an eye size and a percentage per axis (multiple of 8, at least 256).
void UpscaleRenderSize(int outW, int outH, int percent, int& renderW, int& renderH);
}
