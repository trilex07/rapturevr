// L1: laser geometry, VR panel model/raster (incl. D028 walk speed / snap rows), settings clamp, snap filter, and the GetCursorPos import-slot check (E031).
#include <Windows.h>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include "laser_math.h"
#include "menu_pointer.h"
#include "snap_turn.h"
#include "vr_panel.h"
#include "vr_settings.h"

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)
static bool Near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) < e; }

int main(int argc, char** argv)
{
    using namespace laser;
    // Screen 2 m ahead, facing the viewer (identity orientation faces +Z, viewer at origin looks -Z).
    const Pose screen{{}, {0.f, 0.f, -2.f}};
    Hit h = Intersect({0, 0, 0}, {0, 0, -1}, screen, 2.4f, 1.35f);
    CHECK(h.hit && Near(h.t, 2.f) && Near(h.u, 0.5f) && Near(h.v, 0.5f));
    // Up-left aim -> u < 0.5, v < 0.5 (top-left origin).
    h = Intersect({0, 0, 0}, Unit({-0.2f, 0.15f, -1.f}), screen, 2.4f, 1.35f);
    CHECK(h.hit && h.u < 0.5f && h.v < 0.5f);
    CHECK(Near(h.u, 0.5f - 0.4f / 2.4f, 2e-3f) && Near(h.v, 0.5f - 0.3f / 1.35f, 2e-3f));
    // Pointing away, from behind, and outside the quad: no hit.
    CHECK(!Intersect({0, 0, 0}, {0, 0, 1}, screen, 2.4f, 1.35f).hit);
    CHECK(!Intersect({0, 0, -3}, {0, 0, 1}, screen, 2.4f, 1.35f).hit);
    CHECK(!Intersect({0, 0, 0}, Unit({1.f, 0.f, -1.f}), screen, 2.4f, 1.35f).hit);
    // Rotated screen (yaw 90 deg left: faces +X), viewer at +X looking -X.
    const float a = 0.70710678f;
    const Pose side{{a, 0, a, 0}, {-2.f, 0.f, 0.f}};
    h = Intersect({0, 0, 0}, {-1, 0, 0}, side, 2.4f, 1.35f);
    CHECK(h.hit && Near(h.u, 0.5f) && Near(h.v, 0.5f) && Near(h.point.x, -2.f));
    // Panel under the screen.
    const Pose panel = Offset(screen, 0.f, -1.f, 0.01f);
    CHECK(Near(panel.p.y, -1.f) && Near(panel.p.z, -1.99f));
    // Ray quad: Y axis along the ray, face towards the eye.
    Pose rq; float len{};
    CHECK(RayQuad({0.2f, -0.3f, -0.3f}, {0.f, 0.f, -2.f}, {0, 0, 0}, rq, len));
    const V3 y = vrm::Rotate(rq.q, {0, 1, 0}), z = vrm::Rotate(rq.q, {0, 0, 1});
    const V3 along = Unit(Sub({0.f, 0.f, -2.f}, {0.2f, -0.3f, -0.3f}));
    CHECK(Near(Dot(y, along), 1.f) && Near(Dot(z, along), 0.f) && Dot(z, Sub({0, 0, 0}, rq.p)) > 0.f);
    CHECK(Near(len, std::sqrt(0.04f + 0.09f + 1.7f * 1.7f)));

    // Panel model.
    vrpanel::Model m;
    CHECK(vrpanel::HitElement(m, 0.5f, 0.5f) == vrpanel::Header);
    CHECK(vrpanel::Click(m, vrpanel::Header).aim == -1 && m.expanded);
    const float vOpt = 190.f / vrpanel::ExpandedHeight;
    CHECK(vrpanel::HitElement(m, 0.1f, vOpt) == vrpanel::OptGame);
    CHECK(vrpanel::HitElement(m, 0.9f, vOpt) == vrpanel::OptHead);
    CHECK(vrpanel::HitElement(m, 0.5f, vOpt) == vrpanel::None);   // gap between the two buttons
    CHECK(vrpanel::HitElement(m, 0.5f, 120.f / vrpanel::ExpandedHeight) == vrpanel::None);
    CHECK(vrpanel::Click(m, vrpanel::OptHead).aim == 1 && m.aimMode == 1);
    CHECK(vrpanel::Click(m, vrpanel::OptHead).aim == -1);
    CHECK(vrpanel::Click(m, vrpanel::OptGame).aim == 0);
    // Foveation row: no hits or clicks while unavailable; Off / Fixed / Eye tracked once available.
    const float vFov = 387.f / vrpanel::ExpandedHeight;
    CHECK(vrpanel::HitElement(m, 0.5f, vFov) == vrpanel::None);
    CHECK(vrpanel::Click(m, vrpanel::FovFixed).fovea == -1 && m.foveaMode == 0);
    m.foveaAvailable = true;
    CHECK(vrpanel::HitElement(m, 0.1f, vFov) == vrpanel::FovOff);
    CHECK(vrpanel::HitElement(m, 0.5f, vFov) == vrpanel::FovFixed);
    CHECK(vrpanel::HitElement(m, 0.9f, vFov) == vrpanel::FovEye);
    CHECK(vrpanel::Click(m, vrpanel::FovEye).fovea == 2 && m.foveaMode == 2);
    CHECK(vrpanel::Click(m, vrpanel::FovEye).fovea == -1);
    CHECK(vrpanel::Click(m, vrpanel::FovOff).fovea == 0);
    m.foveaMode = 1;
    m.foveaStatus = L"NVIDIA VRS – fixed";
    // Footer: choice differs from the mode in effect (aim mechanism not available) -> still selected, footer drawn.
    m.aimMode = 1; m.active = 0;
    std::vector<std::uint8_t> rgba;
    m.hover = vrpanel::OptGame;
    CHECK(vrpanel::Render(m, rgba) && rgba.size() == size_t(vrpanel::Width) * vrpanel::ExpandedHeight * 4);
    CHECK(rgba[3] == 0);                                       // rounded corner transparent
    const size_t mid = (size_t(40) * vrpanel::Width + 384) * 4;
    CHECK(rgba[mid + 3] > 200);                                // header opaque
    CHECK(rgba[(size_t(260) * vrpanel::Width + 40) * 4 + 3] > 200);   // footer row inside the body box
    const std::filesystem::path scratch = argc > 1 ? argv[1] : ".";
    std::error_code error;
    std::filesystem::create_directories(scratch, error);
    CHECK(vrpanel::SaveBmp(rgba, (scratch / L"panel-expanded.bmp").c_str()));
    vrpanel::Model off = m;
    off.foveaAvailable = false;
    off.foveaStatus = L"Unavailable (no NVIDIA VRS)";
    CHECK(vrpanel::Render(off, rgba) && vrpanel::SaveBmp(rgba, (scratch / L"panel-fovea-unavailable.bmp").c_str()));
    vrpanel::Model collapsed;
    CHECK(vrpanel::Render(collapsed, rgba));
    CHECK(rgba[(size_t(200) * vrpanel::Width + 384) * 4 + 3] == 0);   // body not drawn when collapsed
    CHECK(vrpanel::HitElement(collapsed, 0.5f, 0.9f) == vrpanel::Header);
    CHECK(vrpanel::HitElement(collapsed, 0.5f, 1.2f) == vrpanel::None);

    // D028 walk speed slider (cells of 10 % from 50 to 250) and snap turn buttons.
    vrpanel::Model loco;
    loco.expanded = true;
    const float vBar = 577.f / vrpanel::ExpandedHeight, vSnap = 713.f / vrpanel::ExpandedHeight;
    CHECK(vrpanel::HitElement(loco, 0.03f, vBar) == vrpanel::SpeedFirst);
    CHECK(vrpanel::HitElement(loco, 0.97f, vBar) == vrpanel::SpeedLast);
    CHECK(vrpanel::WalkSpeedOf(vrpanel::SpeedFirst) == 50 && vrpanel::WalkSpeedOf(vrpanel::SpeedLast) == 250);
    CHECK(vrpanel::WalkSpeedOf(vrpanel::HitElement(loco, 0.5f, vBar)) == 150);   // middle cell
    CHECK(vrpanel::WalkSpeedOf(vrpanel::Header) == -1);
    vrpanel::ClickResult lr = vrpanel::Click(loco, vrpanel::HitElement(loco, 0.97f, vBar));
    CHECK(lr.walkSpeed == 250 && loco.walkSpeed == 250 && lr.aim == -1 && lr.fovea == -1 && lr.snap == -1);
    CHECK(vrpanel::Click(loco, vrpanel::SpeedLast).walkSpeed == -1);   // unchanged
    CHECK(vrpanel::HitElement(loco, 0.1f, vSnap) == vrpanel::SnapOff);
    CHECK(vrpanel::HitElement(loco, 0.37f, vSnap) == vrpanel::Snap30);
    CHECK(vrpanel::HitElement(loco, 0.62f, vSnap) == vrpanel::Snap45);
    CHECK(vrpanel::HitElement(loco, 0.9f, vSnap) == vrpanel::Snap60);
    CHECK(vrpanel::HitElement(loco, 0.255f, vSnap) == vrpanel::None);   // gap between Off and 30
    lr = vrpanel::Click(loco, vrpanel::Snap45);
    CHECK(lr.snap == 45 && loco.snapDeg == 45 && lr.walkSpeed == -1);
    CHECK(vrpanel::Click(loco, vrpanel::SnapOff).snap == 0 && loco.snapDeg == 0);
    vrpanel::Model locoCollapsed;
    CHECK(vrpanel::Click(locoCollapsed, vrpanel::Snap60).snap == -1 && locoCollapsed.snapDeg == 0);   // collapsed: ignored
    loco.walkSpeed = 140; loco.snapDeg = 30; loco.hover = vrpanel::SpeedFirst + 12;
    CHECK(vrpanel::Render(loco, rgba) && vrpanel::SaveBmp(rgba, (scratch / L"panel-locomotion.bmp").c_str()));
    CHECK(rgba[(size_t(577) * vrpanel::Width + 40) * 4 + 3] > 200);    // slider drawn
    CHECK(rgba[(size_t(713) * vrpanel::Width + 100) * 4 + 3] > 200);   // snap buttons drawn
    vrsettings::SetWalkSpeedPercent(400);
    CHECK(vrsettings::WalkSpeedPercent() == 250);
    vrsettings::SetWalkSpeedPercent(10);
    CHECK(vrsettings::WalkSpeedPercent() == 50);
    vrsettings::SetWalkSpeedPercent(134);
    CHECK(vrsettings::WalkSpeedPercent() == 130);
    vrsettings::SetSnapTurnDeg(45);
    CHECK(vrsettings::SnapTurnDeg() == 45);
    vrsettings::SetSnapTurnDeg(40);
    CHECK(vrsettings::SnapTurnDeg() == 0);

    // Snap turn filter: off = untouched; on = one step per flick, re-arm at centre, stick X never passes; tilt passes.
    snap::State st;
    snap::Result sr = snap::Filter(st, 0, 30000, 0);
    CHECK(sr.turnDeg == 0 && !sr.zeroStickX);
    sr = snap::Filter(st, 30, 30000, 0);
    CHECK(sr.turnDeg == 30 && sr.zeroStickX);
    sr = snap::Filter(st, 30, 32000, 0);
    CHECK(sr.turnDeg == 0 && sr.zeroStickX);                       // held: no repeat
    sr = snap::Filter(st, 30, 12000, 0);
    CHECK(sr.turnDeg == 0);                                        // between re-arm and fire: still disarmed
    sr = snap::Filter(st, 30, -25000, 0);
    CHECK(sr.turnDeg == 0);                                        // not re-armed yet (no centre)
    snap::Filter(st, 30, 2000, 0);                                 // centre: re-arm
    sr = snap::Filter(st, 60, -25000, 0);
    CHECK(sr.turnDeg == -60 && sr.zeroStickX);
    snap::Filter(st, 60, 0, 0);
    sr = snap::Filter(st, 45, 30000, 200);                         // left trigger held = tilt: passes, no snap
    CHECK(sr.turnDeg == 0 && !sr.zeroStickX);
    sr = snap::Filter(st, 45, 30000, 0);                           // trigger released with the stick still out: no snap
    CHECK(sr.turnDeg == 0 && sr.zeroStickX);
    snap::Filter(st, 45, 0, 0);
    CHECK(snap::Filter(st, 45, 21000, 0).turnDeg == 45);

    // Settings clamp.
    vrsettings::SetAimMode(7);
    CHECK(vrsettings::AimMode() == vrsettings::AimController);
    vrsettings::SetAimMode(-3);
    CHECK(vrsettings::AimMode() == vrsettings::AimGame);

    // Import slot check on this test's own import of user32!GetCursorPos.
    POINT p{};
    GetCursorPos(&p);
    void* real = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetCursorPos"));
    void** slot = menuptr::FindImportSlot(GetModuleHandleW(nullptr), "user32.dll", "GetCursorPos", real);
    CHECK(slot && *slot == real);
    CHECK(!menuptr::FindImportSlot(GetModuleHandleW(nullptr), "user32.dll", "GetCursorPos", reinterpret_cast<void*>(&main)));   // refusal
    CHECK(!menuptr::FindImportSlot(GetModuleHandleW(nullptr), "nosuch.dll", "GetCursorPos", real));

    std::printf(failures ? "laser_smoke: %d failure(s)\n" : "laser_smoke: ok\n", failures);
    return failures ? 1 : 0;
}
