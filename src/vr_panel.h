// Phase 6 (E031, E042): the mod's own "VR Settings" panel, shown under the cinema screen whenever a menu /
// video is on it (XrVrPanel=1, needs XrLaser=1). Collapsed it is one button ("VR Settings"); English per the user
// (e31-hmd1); the laser + right trigger opens it. Two columns:
//   left:  walking direction (vr_settings AimChoice: game / head), walk speed (slider 50..200 %, D028),
//          snap turn (Off / 30 / 45 / 60 degrees, D028), smooth turn speed (slider 50..200 %, E042);
//   right: foveated rendering (D027), cinema screen size (E042), "Recentre view" (E042, like L3+R3),
//          save status and "Reset to defaults" (D032: choices are kept in the user settings file).
//
// Model and CPU raster only (GDI into a 32-bit buffer, premultiplied RGBA for an sRGB swap chain);
// no XR or D3D here, so tests/laser_smoke.cpp covers it at L1. src/xr_laser.cpp puts it on a quad layer.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace vrpanel {
constexpr int Width = 1152, HeaderHeight = 80, ExpandedHeight = 1344;   // E086: + DLAA preset (Low/High) & Jitter row
enum Element : int { None = 0, Header = 1, OptHead = 2, OptController = 3, OptGame = 4, FovOff = 5, FovFixed = 6, FovEye = 7,
                     SnapOff = 8, Snap30 = 9, Snap45 = 10, Snap60 = 11,
                     // D028 walk-speed slider: one cell per 10 % from 50 % (SpeedFirst) to 200 % (SpeedLast).
                     SpeedFirst = 20, SpeedLast = 35,
                     // E042 smooth turn speed slider: same cells (50..200 %).
                     TurnFirst = 40, TurnLast = 55,
                     // E042 cinema screen size: vrsettings::ScreenChoices[0..3].
                     ScreenFirst = 60, ScreenLast = 63,
                     Recentre = 70, Reset = 71,
                     // E043 sharpening: vrsettings::SharpenChoices[0..4] (Off / 25 / 50 / 75 / 100 %).
                     SharpFirst = 80, SharpLast = 84,
                     // E044 comfort vignette Off / Low / High; Controls page toggle (also "Back" on that page).
                     VigOff = 85, VigLow = 86, VigHigh = 87, Controls = 90,
                     // E049 tilt input on the Controls page: L2 + right stick / L2 + left hand.
                     TiltStick = 91, TiltHand = 92,
                     // E050 resolution: vrsettings::RenderScaleChoices[0..4].
                     ResFirst = 93, ResLast = 98,   // E051: Auto + 5 percentages
                     AaOff = 99, AaFxaa = 100,      // E052 own anti-aliasing
                     AaTaa = 101,                   // E063 FXAA + temporal accumulation
                     // E064 Controls page: adaptive triggers Off / On, haptics strength Off / Light / Medium / Strong.
                     TrigOff = 102, TrigOn = 103, HapFirst = 104, HapLast = 107,
                     // E066 Quality mode second period: engine frame again / synthesized frame (txfg).
                     FgRepeat = 108, FgSynth = 109,
                     FgExtrap = 110,                // E068 extrapolated frame (txfg t = 1.5)
                     // E073 Controls page: txfg upscaler off / render 0.67 / render 0.5 per axis (next start).
                     UpsOff = 111, UpsQuality = 112, UpsPerf = 113,
                     // E078 colour boost Off / Soft / Vivid (eye_aa grade; needs FXAA or TAA).
                     ColOff = 114, ColSoft = 115, ColVivid = 116,
                     // E079 posture Standing / Seated (F001): a change recentres the view (head height included).
                     PosStand = 117, PosSeat = 118,
                     // E085 Controls page: canted eye cameras Off / On (B001 comfort; next start).
                     CantOff = 119, CantOn = 120,
                     // E086 NVIDIA NGX DLAA (native resolution temporal AA) + native-first Auto Frame Gen + DLAA Low/High & Jitter.
                     AaDlaa = 121, FgAuto = 122, DlssLow = 123, DlssHigh = 124, JitterOff = 125, JitterOn = 126, DlaaToggle, DlaaLess, DlaaMore,
                     // D034 Controls page: left-handed mode Off / On, swap sticks Off / On (both live).
                     HandOff, HandOn, SwapOff, SwapOn };

struct Model {
    bool expanded{};
    int hover{None};
    int aimMode{0};          // the user's choice (shown as selected)
    int active{0};           // mode in effect (vraim::Mode); a footer says so when it differs from the choice
    // Foveated rendering row (foveation session, src/foveation.*): Off / Fixed / Eye tracked. Disabled (greyed, no
    // clicks) while unavailable; `foveaStatus` is a static string from fovea::StatusLabel() (compared by pointer).
    int foveaMode{0};
    bool foveaAvailable{};
    const wchar_t* foveaStatus{L""};
    // D028 locomotion rows: walk speed in percent of the game's (50..200) and snap turn step (0 = smooth, 30/45/60).
    int walkSpeed{100};
    int snapDeg{0};
    // E042: smooth turn speed in percent of the game's (50..200), cinema screen size in degrees (vertical).
    int turnSpeed{100};
    int screenDeg{38};
    int sharpen{-1};         // E043: percent (-1 = game value, no button selected)
    int vignette{0};         // E044: 0 off / 1 low / 2 high
    bool controls{};         // E044: the body shows the controller layout instead of the settings
    int tilt{0};             // E049: 0 right (turn) stick, 1 left (off) hand
    int leftHanded{0}, swapSticks{0};   // D034
    int scale{100};          // E050: resolution in % (RenderScale x 100)
    int aa{0};               // E052: 0 off, 1 FXAA, 2 TAA, 3 DLAA
    bool dlaaAvailable{};    // E086: NGX DLAA compiled and available on this GPU
    int dlaaWindow{}, dlaaArea{42};
    int dlssPreset{1};       // E086: 0 Low (Preset F), 1 High (Preset K)
    int dlssJitter{1};       // E086: 0 Off, 1 On
    int triggers{1};         // E064: adaptive triggers 0 off / 1 on
    int haptics{1};          // E064: 0 off / 1 light / 2 medium / 3 strong
    int framegen{0};         // E066: 0 repeat / 1 synthesized (Quality mode); E068: 2 extrapolated
    bool framegenAvailable{};   // E066: txfg built in (row greyed otherwise)
    int colour{0};           // E078: 0 off / 1 soft / 2 vivid
    int seated{0};           // E079: 0 standing / 1 seated
    int canted{0};           // E085: the choice (next start)
    int cantedActive{0};     // E085: in effect this session
    int upscale{0};          // E073: 0 off / 67 / 50 (the choice; applies at the next start)
    int upscaleActive{0};    // E073: percent in effect this session (0 = native)
    bool recentred{};        // shows "Recentred" for a moment after the button
    // D032: save state line (static strings, compared by pointer).
    const wchar_t* saveStatus{L""};
    bool operator==(const Model& o) const
    {
        return expanded == o.expanded && hover == o.hover && aimMode == o.aimMode && active == o.active &&
               foveaMode == o.foveaMode && foveaAvailable == o.foveaAvailable && foveaStatus == o.foveaStatus &&
               walkSpeed == o.walkSpeed && snapDeg == o.snapDeg && turnSpeed == o.turnSpeed && screenDeg == o.screenDeg && sharpen == o.sharpen && vignette == o.vignette && colour == o.colour && seated == o.seated && canted == o.canted && cantedActive == o.cantedActive && controls == o.controls && tilt == o.tilt && leftHanded == o.leftHanded && swapSticks == o.swapSticks && scale == o.scale && aa == o.aa && dlaaAvailable == o.dlaaAvailable && dlaaWindow == o.dlaaWindow && dlaaArea == o.dlaaArea && dlssPreset == o.dlssPreset && dlssJitter == o.dlssJitter && triggers == o.triggers && haptics == o.haptics && framegen == o.framegen && framegenAvailable == o.framegenAvailable && upscale == o.upscale && upscaleActive == o.upscaleActive &&
               recentred == o.recentred && saveStatus == o.saveStatus;
    }
};
inline int Height(const Model& m) { return m.expanded ? ExpandedHeight : HeaderHeight; }
// u, v in 0..1 of the visible panel (collapsed: header only).
int HitElement(const Model& m, float u, float v);
// Applies a click; returns what to set (-1 each when unchanged) and the one-shot actions.
struct ClickResult {
    int aim{-1}; int fovea{-1}; int walkSpeed{-1}; int snap{-1}; int turnSpeed{-1}; int screen{-1}; int sharpen{-1}; int vignette{-1}; int tilt{-1}; int scale{-1}; int aa{-1}; int triggers{-1}; int haptics{-1}; int framegen{-1}; int upscale{-1}; int colour{-1}; int seated{-1}; int canted{-1}; int dlaaWindow{-1}, dlaaArea{-1}; int dlssPreset{-1}; int dlssJitter{-1}; int leftHanded{-1}, swapSticks{-1};
    bool recentre{}; bool reset{};
    bool Changed() const { return aim >= 0 || fovea >= 0 || walkSpeed >= 0 || snap >= 0 || turnSpeed >= 0 || screen >= 0 || sharpen >= 0 || vignette >= 0 || tilt >= 0 || scale >= 0 || aa >= 0 || triggers >= 0 || haptics >= 0 || framegen >= 0 || upscale >= 0 || colour >= 0 || seated >= 0 || canted >= 0 || dlaaWindow >= 0 || dlssPreset >= 0 || dlssJitter >= 0 || leftHanded >= 0 || swapSticks >= 0; }
};
ClickResult Click(Model& m, int element);
int AimModeOf(int element);   // -1 for non-option elements
// E085: label of the canted-eye row (two lines: name + comfort hint; 'next start' when the choice differs).
inline const wchar_t* CantLabel(const Model& m)
{
    return m.canted != m.cantedActive ? L"Canted eye cameras (next start)\nOff if you see double / eyes strain"
                                      : L"Canted eye cameras\nOff if you see double / eyes strain";
}
// D034: the texts that name a hand, a stick or a button, for the hand and stick choice (both renderers and the hint).
struct ControlRow { const wchar_t* input; const wchar_t* action; };
struct HandTexts {
    ControlRow rows[9];             // Controls page: input -> action
    const wchar_t* walkLabel;       // settings page rows
    const wchar_t* snapLabel;
    const wchar_t* tiltLabel;       // Controls page tilt row and its two buttons
    const wchar_t* tiltStick;
    const wchar_t* tiltHand;
    const wchar_t* tiltHint;        // in-game hint (xr_icon)
};
HandTexts TextsFor(bool leftHanded, bool swapSticks);
int FoveaOf(int element);     // -1 for non-foveation elements
int WalkSpeedOf(int element); // percent for a walk-speed slider cell, -1 otherwise
int SnapOf(int element);      // 0/30/45/60 for the snap buttons, -1 otherwise
int TurnSpeedOf(int element); // percent for a turn-speed slider cell, -1 otherwise
int ScreenOf(int element);    // degrees for a screen-size button, -1 otherwise
int SharpenOf(int element);   // percent for a sharpening button, -1 otherwise
int VignetteOf(int element);  // 0/1/2 for a vignette button, -1 otherwise
// Centre of an element in panel uv (for L3 steps and tests); false for elements not on the panel.
bool CentreOf(const Model& m, int element, float& u, float& v);
// RGBA8 (sRGB-encoded, premultiplied alpha; transparent outside the drawn boxes), Width x ExpandedHeight
// rows; a collapsed panel draws only the first HeaderHeight rows. False when GDI fails.
bool Render(const Model& m, std::vector<std::uint8_t>& rgba);
// Writes rgba (Width x ExpandedHeight) as a 32-bit BMP for L3 evidence.
bool SaveBmp(const std::vector<std::uint8_t>& rgba, const wchar_t* path);
// E045 skin (vr_panel_skin.cpp): user art from dir (panel_bg, header, button_*, controllers, icon_*.png).
// Render() uses it once loaded; without the background/header/buttons it keeps the plain look.
bool LoadSkin(const std::wstring& dir);
bool SkinLoaded();
bool RenderSkinned(const Model& m, std::vector<std::uint8_t>& rgba);
// E048 own button hints (replace the game's pad-picture prompts): plaque + Sense controller picture + gold ring + text.
constexpr int HintWidth = 720, HintHeight = 180;
enum Hint : int { HintNone = 0, HintLeftStick, HintRightStick, HintL2, HintR2, HintCross, HintCircle, HintTriangle, HintSquare, HintBothTriggers, HintL3R3 };
bool RenderHint(int highlight, const wchar_t* text, std::vector<std::uint8_t>& rgba);
}
