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
std::string Edit(const std::string& text, bool first);
// Applies the preset to the real files; appends one line per action to `log`.
void Apply(const std::filesystem::path& log);
}
