// E028 diagnostic: live console-variable A/B for same-frame eye captures (opt-in `CvarAb=1`,
// runner `-CvarSteps "name value;name value;..."`). The runner writes one request at a time to
// %LOCALAPPDATA%\RaptureVR\captures\cvarab-<pid>.req ("<name> <int>" or "capture"); the proxy
// sets the variable through the game's console (ICVar::Set(int), read back and logged), waits
// 1.5 s and requests an XR eye capture. Changes last only for this process; the runner restores
// game.cfg by hash as for every run.
#pragma once
#include <filesystem>
namespace cvarab {
void Arm(const std::filesystem::path& log);
// E038/D029 (`VrHoldAntialiasingOff=1`, VR camera path only): with r_AntialiasingMode != 0 the engine's
// stereo eye textures are black (L3 gfxopt3), so a thread holds the variable at 0 through the same
// console route and logs every time the game's value (Options menu, game.cfg) is overridden.
// E043: maxGraphicsSpec > 0 also holds sys_spec and sys_spec_* at or below that value (`VrMaxGraphicsSpec`).
// E043: sharpeningPercent >= 0 holds r_Sharpening at percent/100 (`VrSharpening`; engine post sharpening, both eyes, L3).
void HoldAntialiasingOff(const std::filesystem::path& log, int maxGraphicsSpec = 0, int sharpeningPercent = -1);
}
