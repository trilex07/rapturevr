// Phase 6 (E031): the mod's own "VR Settings" panel, shown under the cinema screen whenever a menu /
// video is on it (XrVrPanel=1, needs XrLaser=1). Collapsed it is one button ("VR Settings"); English per the user (e31-hmd1); the laser
// + right trigger opens it and picks the walking direction (vr_settings AimMode: game / head), foveated rendering (D027),
// walk speed (slider, 50..200 %) and snap turn (Off / 30 / 45 / 60 degrees) (D028).
//
// Model and CPU raster only (GDI into a 32-bit buffer, premultiplied RGBA for an sRGB swap chain);
// no XR or D3D here, so tests/laser_smoke.cpp covers it at L1. src/xr_laser.cpp puts it on a quad layer.
#pragma once
#include <cstdint>
#include <vector>

namespace vrpanel {
constexpr int Width = 768, HeaderHeight = 80, ExpandedHeight = 762;
enum Element : int { None = 0, Header = 1, OptHead = 2, OptController = 3, OptGame = 4, FovOff = 5, FovFixed = 6, FovEye = 7,
                     SnapOff = 8, Snap30 = 9, Snap45 = 10, Snap60 = 11,
                     // D028 walk-speed slider: one cell per 10 % from 50 % (SpeedFirst) to 200 % (SpeedLast).
                     SpeedFirst = 20, SpeedLast = 35 };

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
    bool operator==(const Model& o) const
    {
        return expanded == o.expanded && hover == o.hover && aimMode == o.aimMode && active == o.active &&
               foveaMode == o.foveaMode && foveaAvailable == o.foveaAvailable && foveaStatus == o.foveaStatus &&
               walkSpeed == o.walkSpeed && snapDeg == o.snapDeg;
    }
};
inline int Height(const Model& m) { return m.expanded ? ExpandedHeight : HeaderHeight; }
// u, v in 0..1 of the visible panel (collapsed: header only).
int HitElement(const Model& m, float u, float v);
// Applies a click; returns the new aim / foveation mode / walk speed / snap step to set (-1 each when unchanged).
struct ClickResult { int aim{-1}; int fovea{-1}; int walkSpeed{-1}; int snap{-1}; };
ClickResult Click(Model& m, int element);
int AimModeOf(int element);   // -1 for non-option elements
int FoveaOf(int element);     // -1 for non-foveation elements
int WalkSpeedOf(int element); // percent for a slider cell, -1 otherwise
int SnapOf(int element);      // 0/30/45/60 for the snap buttons, -1 otherwise
// RGBA8 (sRGB-encoded, premultiplied alpha; transparent outside the drawn boxes), Width x ExpandedHeight
// rows; a collapsed panel draws only the first HeaderHeight rows. False when GDI fails.
bool Render(const Model& m, std::vector<std::uint8_t>& rgba);
// Writes rgba (Width x ExpandedHeight) as a 32-bit BMP for L3 evidence.
bool SaveBmp(const std::vector<std::uint8_t>& rgba, const wchar_t* path);
}
