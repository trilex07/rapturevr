// Phase 6 (E031, E042): runtime VR settings shared between the in-headset settings panel (src/xr_laser.cpp)
// and the code that acts on them. Values start from the INI ([RaptureVR] section), are then overlaid by the
// user's own settings file (D032, see UserFile()) and may change at runtime from the panel; readers must call
// the getter each time instead of caching the INI value.
//
// VrAimMode — which direction the left stick walks (user: "tam gdzie głowa / tam gdzie pad / jak gra"):
//   0 = game (default, current behaviour: the game's own body yaw), 1 = head, 2 = the main hand's controller (right; left with VrLeftHanded).
// The mechanism behind it lives in src/vr_aim.cpp, which writes back the mode actually in effect
// (SetAimMode); the user's own choice is kept apart (AimChoice) so a mode that could not take effect yet
// is still what gets saved.
#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace vrsettings {
enum AimMode : int { AimGame = 0, AimHead = 1, AimController = 2 };
// Reads the INI defaults, then layers the user settings file over them (D032). The file path is INI
// `VrSettingsFile` when set (lab runs keep the user's own file untouched), otherwise
// %USERPROFILE%\Saved Games\Rapture\RaptureVR\settings.ini. `log` (optional) receives one summary line.
void Load(const std::filesystem::path& ini, std::string* log = nullptr);
int AimMode();
void SetAimMode(int mode);   // clamped to 0..2; the mode in effect (vr_aim) or a request (panel)
int AimChoice();             // the user's walking-direction choice (panel / INI / user file), saved as is
void SetAimChoice(int mode);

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

// E042 smooth turn speed: the game's controller sensitivity (CVar cl_sensitivityController, which the game accepts
// in 0..2) x percent/100, applied by src/pad_input.cpp like the walk speed; INI `VrTurnSpeed`, 50..200 step 10.
constexpr int TurnSpeedMin = 50, TurnSpeedMax = 200, TurnSpeedStep = 10;
int TurnSpeedPercent();
void SetTurnSpeedPercent(int percent);   // clamped and rounded to the step
// E042 cinema screen size: vertical angular size in degrees of the screen 2 m ahead (xr_screen); INI
// `XrScreenFovDegrees` (default 52, 20..90). The panel offers ScreenChoices; other values come only from the INI.
constexpr int ScreenFovMin = 20, ScreenFovMax = 90;
constexpr int ScreenChoices[4] = {30, 38, 46, 54};
int ScreenFovDeg();
void SetScreenFovDeg(int degrees);       // clamped to 20..90
// E043 engine sharpening (r_Sharpening = percent/100, held by src/cvar_ab.cpp); INI/file `VrSharpening` 0..100,
// -1 = leave the game value alone (key absent). The panel offers SharpenChoices.
constexpr int SharpenChoices[5] = {0, 25, 50, 75, 100};
int SharpenPercent();
void SetSharpenPercent(int percent);     // clamped to -1..100
// E044 comfort vignette (src/xr_vignette.cpp): 0 off / 1 low / 2 high; INI/file `VrVignette`, default 0.
int VignetteMode();
void SetVignetteMode(int mode);          // clamped to 0..2
// E078 colour boost (eye_aa grade, after the method of the Singularity VR OLED presets): 0 off / 1 soft / 2 vivid;
// INI/file `VrColourBoost`, default 0. Applied in the mod's FXAA/TAA pass (VrAntiAliasing 1 or 2).
int ColourBoost();
void SetColourBoost(int mode);           // clamped to 0..2
// E079 posture (F001): 0 standing / 1 seated; INI/file `VrSeated`, default 0. The recentre origin is the whole head
// position, height included, so the game's eye height is wherever the head was at the recentre; the option records the
// user's choice and a change of it recentres the view (xr_laser). Both modes use the same camera path.
// E082: the pacing in effect shows synthesized frames (Quality, or the pace guard's half rate / two-thirds cadence at a
// fixed size). Set by xr_screen; eye_aa uses the Quality sharpening then (the Quality amount was tuned for the softer
// synthesized picture, E071).
bool SynthPacing();
void SetSynthPacing(bool on);
int Seated();
void SetSeated(int mode);                // clamped to 0..1
// E085 canted eye cameras (B001): 0 off / 1 on; INI/file `VrCameraCanted`, default 0 (comfort: canted eyes gave double
// vision / eye strain on PSVR2 via Steam, L4 tester). Read by vr_camera at the start: CantedStart() is the value in effect.
int Canted();
void SetCanted(int mode);                // clamped to 0..1, applies at the next start
int CantedStart();
// E049 tilt (resonance) input: 0 = L2 + right stick (the game's own), 1 = L2 + tilting the left controller. INI/file `VrTiltMode`.
int TiltMode();
void SetTiltMode(int mode);              // clamped to 0..1
// D034 left-handed mode and stick exchange (tracked controllers only; src/hand_roles.h, applied by src/xr_input.cpp on the
// next frame): 0 off / 1 on each; INI/file `VrLeftHanded` and `VrSwapSticks`, default 0. LeftHanded: interact trigger,
// face buttons, laser and adaptive trigger on the left hand, tilt on the right. SwapSticks: walk right, turn left.
int LeftHanded();
void SetLeftHanded(int on);              // 0/1
int SwapSticks();
void SetSwapSticks(int on);              // 0/1
// E050 eye resolution in % of the SteamVR-recommended pixel count per axis (RenderScale x 100). INI start value from
// `RenderScale`, file key `VrRenderScale`. The VR panel offers RenderScaleChoices; window_size applies it live.
// E051: 0 = Auto (window_size keeps the headset refresh rate: lower by 10 below 90 % of it for 3 s, higher by 5 with
// headroom for 15 s, 50..100 %). Choices in panel order: Auto, 70, 85, 100, 115, 130.
// E060: 0 = Performance (the former Auto: full headset rate, start size VrAutoStartScale), 1 = Quality (half the headset
// rate, start size VrQualityScale; xr_screen repeats each submitted frame for the next display period). Both, like every
// size choice, take effect at the next start (E059: the engine keeps the start size).
constexpr int RenderScaleQuality = 1;
constexpr int RenderScaleChoices[6] = {0, RenderScaleQuality, 80, 100, 120, 140};   // E062: 120 %+ start works again (menu cursor park); fixed sizes run at the full headset rate
int RenderScalePercent();                 // 0 = Performance (Auto), 1 = Quality
// E069 overscan: the eye frustum's tangents are widened by this factor (>= 1) and the eye pixel count grows by its square,
// so SteamVR has image beyond the lens edge when it reprojects an older frame (L4 play7: black edge at fast head turns).
// INI XrOverscanQuality (%, default 8) / XrOverscanPerf (%, default 0); fixed panel sizes get none. Overscan(choice) for a
// panel choice (sizes for the next start), StartOverscan() for the choice this session started with (the frustum).
double Overscan(int choice);
double StartOverscan();
// E069 (L4 play7 / L2 e69-sh0): the engine's r_Sharpening makes the game draw its prompt/tutorial vector fills in a way the
// prompt signal does not see (no hand, game dots stay). VrSharpenEngine=0 (default): r_Sharpening is held at 0 and the
// panel's sharpening value drives the mod's own TAA sharpening instead; 1 = E043 behaviour (engine sharpening).
bool EngineSharpen();
// E071 (L4 play9: Quality "a bit soft" with the panel at 100 %): in Quality (half rate, TAA over 45 engine fps) the own TAA
// sharpening uses max(panel %, VrSharpeningQuality %) (0..500, 100 % = 0.6 on the EyeTaaSharpen scale; 0 = panel value
// only) and may pass the 4-neighbour min/max by VrSharpenOvershootQuality % of that local range (0..50; Performance 0).
// SharpenAmount(quality) = the shader amount (0 = no sharpening pass), SharpenOvershoot(quality) = fraction.
int SharpenQualityPercent();
float SharpenAmount(bool quality);
float SharpenOvershoot(bool quality);
// E071 contrast knee (VrSharpenKneeQuality %, 0..100 of the UNORM range, 0 = off): the amount fades to 0 where the
// 4-neighbour range reaches the knee, so aliased high-contrast edges are not sharpened (motion flicker), textures are.
float SharpenKnee(bool quality);
// E052 own anti-aliasing on the eye images (src/eye_aa.cpp, src/xr_dlss.cpp):
// 0 off, 1 FXAA, 2 FXAA + temporal accumulation (E063 TAA), 3 NVIDIA NGX DLAA (E086).
// INI/file `VrAntiAliasing`.
int AntiAliasing();
void SetAntiAliasing(int mode);
// E086 DLAA options (live in VR panel): VrDlssPreset 0 = Low (Preset F, fast CNN) / 1 = High (Preset K, Transformer);
// XrDlssJitter 0 = Off / 1 = On (Halton sub-pixel projection jitter).
int DlaaArea();
int DlaaWindow();
void SetDlaaWindow(int on, int area);
int DlssPreset();
void SetDlssPreset(int mode);            // 0/1
int DlssJitter();
void SetDlssJitter(int on);              // 0/1
void SetRenderScalePercent(int percent); // 0 (Performance), 1 (Quality) or clamped to 25..200
// E064 controller feedback (src/haptics_policy.h, Controls page): PSVR2 adaptive triggers 0 off / 1 on (INI/file
// `VrAdaptiveTriggers`, default 1) and haptics strength 0 off / 1 light / 2 medium / 3 strong (`VrHaptics`, default 1).
int AdaptiveTriggers();
void SetAdaptiveTriggers(int on);        // 0/1
int HapticsStrength();
void SetHapticsStrength(int strength);   // clamped to 0..3
// E066 Quality mode second display period: 0 = the engine frame again (E060 repeat), 1 = a frame synthesized by txfg
// (trilex-xr-framegen) between the last two engine frames; E068: 2 = extrapolated past the newest engine frame (no added
// latency, experimental). INI/file `XrFrameGen`, default 0 (INI `XrFrameGenMode=extrap` turns 1 into 2); live (no restart).
int FrameGen();
void SetFrameGen(int mode);              // 0 repeat, 1 interpolation, 2 extrapolation, 3 native-first Auto
// E073 upscaler (trilex-xr-framegen API v7): the engine renders each eye at XrUpscale % of the eye size per axis (0 = off,
// 67 = Quality, 50 = Performance) and txfg upscales to the eye size (EASU + RCAS). INI/file `XrUpscale`, default 0. The
// engine eye size is fixed at the start (E059), so a change applies at the next start; res-adapt keeps choosing the eye
// (output) size, the render size is that x XrUpscale.
int Upscale();                           // the choice (0/67/50)
void SetUpscale(int percent);
// Early start thread (before Load): XrUpscale from the INI, then from the user settings file (VrSettingsFile or the
// default one). 0 / 67 / 50.
int StartUpscalePercent(const std::filesystem::path& ini);

// ---- D032 persistence ----
struct Values {
    int aim{0}, fovea{0}, walk{100}, snap{0}, turn{100}, screen{52}, sharpen{-1}, vignette{0}, tilt{0}, scale{100}, aa{0};
    int triggers{1}, haptics{1};   // E064
    int framegen{0};               // E066
    int upscale{0};                // E073 (0 / 67 / 50)
    int colour{0};                 // E078 (0 / 1 / 2)
    int seated{0};                 // E079 (0 / 1)
    int canted{0};                 // E085 (0 / 1)
    int dlaaWindow{}, dlaaArea{42};
    int dlssPreset{1};             // E086 (0 = Low/F, 1 = High/K)
    int dlssJitter{1};             // E086 (0 = Off, 1 = On)
    int leftHanded{0}, swapSticks{0};   // D034 (0 / 1)
    // E056: settings profile of the file (INI VrSettingsProfile). A file from an older profile keeps every choice except
    // VrRenderScale, which falls back to the INI default (a new performance default reaches users with a saved file).
    // Not part of operator==.
    int profile{0};
    bool operator==(const Values& o) const
    {
        return aim == o.aim && fovea == o.fovea && walk == o.walk && snap == o.snap && turn == o.turn && screen == o.screen && sharpen == o.sharpen && vignette == o.vignette && tilt == o.tilt && scale == o.scale && aa == o.aa && triggers == o.triggers && haptics == o.haptics && framegen == o.framegen && upscale == o.upscale && colour == o.colour && seated == o.seated && canted == o.canted && dlaaWindow == o.dlaaWindow && dlaaArea == o.dlaaArea && dlssPreset == o.dlssPreset && dlssJitter == o.dlssJitter && leftHanded == o.leftHanded && swapSticks == o.swapSticks;
    }
};
// Pure helpers (no files, no globals; tests/laser_smoke.cpp covers them at L1).
// ParseOver: `text` is the settings file ("Key=value" lines; blank lines, ';'/'#' comments and [sections] ignored).
// Each known key with a strict decimal integer that is valid for it replaces the value in `base`; anything else
// (unknown key, junk, out of range, off-step) is skipped and named in `rejected`, so the INI value stays.
Values ParseOver(const Values& base, const std::string& text, std::vector<std::string>* rejected = nullptr);
std::string Serialize(const Values& values);
bool Valid(const char* key, int value);

Values Defaults();     // INI values (before the user file)
Values Choices();      // what the panel shows and saves (aim = AimChoice)
std::filesystem::path UserFile();
// Writes Choices() to UserFile() (temporary file + replace). False when the folder or file cannot be written.
bool SaveUser(std::string* error = nullptr);
// Every value back to Defaults() and the user file removed. False when the file exists and cannot be removed.
bool ResetToDefaults(std::string* error = nullptr);
// Test hook: sets the INI defaults and the user file path without reading an INI.
void SetForTest(const Values& defaults, const std::filesystem::path& userFile);
}
