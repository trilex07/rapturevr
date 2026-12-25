// L1: laser geometry, VR panel model/raster (incl. D028 walk speed / snap rows, E042 rows), settings clamp, D032 persistence,
// E042 DirectInput mouse injection, snap filter, and the GetCursorPos import-slot check (E031).
#include <Windows.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>
#include "laser_math.h"
#include "di_mouse.h"
#include "menu_pointer.h"
#include "snap_turn.h"
#include "vr_panel.h"
#include "vr_settings.h"
#include "xr_vignette.h"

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

    // Panel model (E042 layout: two columns, 1152 x 704). Element centres from CentreOf must hit the same element.
    vrpanel::Model m;
    CHECK(vrpanel::HitElement(m, 0.5f, 0.5f) == vrpanel::Header);
    CHECK(vrpanel::Click(m, vrpanel::Header).aim == -1 && m.expanded);
    float cu{}, cv{};
    auto hitsItself = [&](int element) {
        return vrpanel::CentreOf(m, element, cu, cv) && vrpanel::HitElement(m, cu, cv) == element;
    };
    CHECK(hitsItself(vrpanel::OptGame) && hitsItself(vrpanel::OptHead));
    const float vOpt = 190.f / vrpanel::ExpandedHeight;
    CHECK(vrpanel::HitElement(m, 292.f / vrpanel::Width, vOpt) == vrpanel::None);   // gap between Game and Head
    CHECK(vrpanel::HitElement(m, 0.2f, 120.f / vrpanel::ExpandedHeight) == vrpanel::None);   // label row
    CHECK(vrpanel::Click(m, vrpanel::OptHead).aim == 1 && m.aimMode == 1);
    CHECK(vrpanel::Click(m, vrpanel::OptHead).aim == -1);
    CHECK(vrpanel::Click(m, vrpanel::OptGame).aim == 0);
    // E066 Quality row: Repeat / Synth; no hits or clicks while txfg is not built in; AA buttons still hit themselves.
    CHECK(hitsItself(vrpanel::AaOff) && hitsItself(vrpanel::AaFxaa) && hitsItself(vrpanel::AaTaa));
    CHECK(vrpanel::CentreOf(m, vrpanel::FgSynth, cu, cv) && vrpanel::HitElement(m, cu, cv) == vrpanel::None);
    CHECK(vrpanel::Click(m, vrpanel::FgSynth).framegen == -1 && m.framegen == 0);
    m.framegenAvailable = true;
    CHECK(hitsItself(vrpanel::FgRepeat) && hitsItself(vrpanel::FgSynth));
    CHECK(vrpanel::Click(m, vrpanel::FgSynth).framegen == 1 && m.framegen == 1 && vrpanel::Click(m, vrpanel::FgSynth).framegen == -1);
    CHECK(vrpanel::Click(m, vrpanel::FgRepeat).framegen == 0 && m.framegen == 0);
    CHECK(hitsItself(vrpanel::FgExtrap) && vrpanel::Click(m, vrpanel::FgExtrap).framegen == 2 && m.framegen == 2);   // E068
    CHECK(vrpanel::Click(m, vrpanel::FgSynth).framegen == 1 && vrpanel::Click(m, vrpanel::FgRepeat).framegen == 0 && m.framegen == 0);
    // Foveation row: no hits or clicks while unavailable; Off / Fixed / Eye tracked once available.
    CHECK(vrpanel::CentreOf(m, vrpanel::FovFixed, cu, cv) && vrpanel::HitElement(m, cu, cv) == vrpanel::None);
    CHECK(vrpanel::Click(m, vrpanel::FovFixed).fovea == -1 && m.foveaMode == 0);
    m.foveaAvailable = true;
    CHECK(hitsItself(vrpanel::FovOff) && hitsItself(vrpanel::FovFixed) && hitsItself(vrpanel::FovEye));
    CHECK(vrpanel::Click(m, vrpanel::FovEye).fovea == 2 && m.foveaMode == 2);
    CHECK(vrpanel::Click(m, vrpanel::FovEye).fovea == -1);
    CHECK(vrpanel::Click(m, vrpanel::FovOff).fovea == 0);
    // E042 rows: turn speed slider, screen size, recentre, reset.
    for (int e = vrpanel::TurnFirst; e <= vrpanel::TurnLast; ++e) CHECK(hitsItself(e));
    for (int e = vrpanel::SpeedFirst; e <= vrpanel::SpeedLast; ++e) CHECK(hitsItself(e));
    for (int e = vrpanel::ScreenFirst; e <= vrpanel::ScreenLast; ++e) CHECK(hitsItself(e));
    CHECK(hitsItself(vrpanel::Snap30) && hitsItself(vrpanel::Recentre) && hitsItself(vrpanel::Reset));
    CHECK(vrpanel::TurnSpeedOf(vrpanel::TurnFirst) == 50 && vrpanel::TurnSpeedOf(vrpanel::TurnLast) == 200 && vrpanel::TurnSpeedOf(vrpanel::SpeedFirst) == -1);
    CHECK(vrpanel::ScreenOf(vrpanel::ScreenFirst) == 30 && vrpanel::ScreenOf(vrpanel::ScreenLast) == 54 && vrpanel::ScreenOf(vrpanel::Reset) == -1);
    vrpanel::ClickResult er = vrpanel::Click(m, vrpanel::TurnFirst + 3);
    CHECK(er.turnSpeed == 80 && m.turnSpeed == 80 && er.Changed() && !er.reset && !er.recentre);
    er = vrpanel::Click(m, vrpanel::ScreenFirst + 2);
    CHECK(er.screen == 46 && m.screenDeg == 46);
    er = vrpanel::Click(m, vrpanel::Recentre);
    CHECK(er.recentre && !er.Changed());
    er = vrpanel::Click(m, vrpanel::Reset);
    CHECK(er.reset && !er.Changed());
    m.foveaMode = 1;
    m.foveaStatus = L"NVIDIA VRS – fixed";
    m.saveStatus = L"Saved – kept after a restart.";
    // Footer: choice differs from the mode in effect (aim mechanism not available) -> still selected, footer drawn.
    m.aimMode = 1; m.active = 0;
    std::vector<std::uint8_t> rgba;
    m.hover = vrpanel::OptGame;
    CHECK(vrpanel::Render(m, rgba) && rgba.size() == size_t(vrpanel::Width) * vrpanel::ExpandedHeight * 4);
    CHECK(rgba[3] == 0);                                       // rounded corner transparent
    const size_t mid = (size_t(40) * vrpanel::Width + vrpanel::Width / 2) * 4;
    CHECK(rgba[mid + 3] > 200);                                // header opaque
    CHECK(rgba[(size_t(260) * vrpanel::Width + 40) * 4 + 3] > 200);   // footer row inside the body box
    CHECK(rgba[(size_t(650) * vrpanel::Width + 860) * 4 + 3] > 200);  // reset button drawn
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
    CHECK(!vrpanel::CentreOf(collapsed, vrpanel::Reset, cu, cv));

    // D028 walk speed slider (cells of 10 % from 50 to 200) and snap turn buttons.
    vrpanel::Model loco;
    loco.expanded = true;
    CHECK(vrpanel::CentreOf(loco, vrpanel::SpeedFirst, cu, cv));
    const float vBar = cv;
    CHECK(vrpanel::HitElement(loco, 0.02f, vBar) == vrpanel::SpeedFirst);
    CHECK(vrpanel::HitElement(loco, 0.48f, vBar) == vrpanel::SpeedLast);
    CHECK(vrpanel::WalkSpeedOf(vrpanel::SpeedFirst) == 50 && vrpanel::WalkSpeedOf(vrpanel::SpeedLast) == 200);
    CHECK(vrpanel::WalkSpeedOf(vrpanel::Header) == -1);
    vrpanel::ClickResult lr = vrpanel::Click(loco, vrpanel::SpeedLast);
    CHECK(lr.walkSpeed == 200 && loco.walkSpeed == 200 && lr.aim == -1 && lr.fovea == -1 && lr.snap == -1);
    CHECK(vrpanel::Click(loco, vrpanel::SpeedLast).walkSpeed == -1);   // unchanged
    CHECK(vrpanel::CentreOf(loco, vrpanel::Snap30, cu, cv));
    CHECK(vrpanel::HitElement(loco, 151.f / vrpanel::Width, cv) == vrpanel::None);   // gap between Off and 30
    lr = vrpanel::Click(loco, vrpanel::Snap45);
    CHECK(lr.snap == 45 && loco.snapDeg == 45 && lr.walkSpeed == -1);
    CHECK(vrpanel::Click(loco, vrpanel::SnapOff).snap == 0 && loco.snapDeg == 0);
    vrpanel::Model locoCollapsed;
    CHECK(vrpanel::Click(locoCollapsed, vrpanel::Snap60).snap == -1 && locoCollapsed.snapDeg == 0);   // collapsed: ignored
    loco.walkSpeed = 140; loco.snapDeg = 30; loco.hover = vrpanel::SpeedFirst + 12; loco.turnSpeed = 70; loco.screenDeg = 52;
    CHECK(vrpanel::Render(loco, rgba) && vrpanel::SaveBmp(rgba, (scratch / L"panel-locomotion.bmp").c_str()));
    CHECK(rgba[(size_t(381) * vrpanel::Width + 40) * 4 + 3] > 200);    // walk slider drawn
    CHECK(rgba[(size_t(517) * vrpanel::Width + 80) * 4 + 3] > 200);    // snap buttons drawn
    CHECK(rgba[(size_t(653) * vrpanel::Width + 40) * 4 + 3] > 200);    // turn slider drawn
    // E043/E044: sharpening + vignette row, Controls button and page.
    auto centreHits = [&](const vrpanel::Model& mm, int element) { return vrpanel::CentreOf(mm, element, cu, cv) && vrpanel::HitElement(mm, cu, cv) == element; };
    CHECK(centreHits(loco, vrpanel::SharpFirst + 2) && centreHits(loco, vrpanel::VigHigh) && centreHits(loco, vrpanel::Controls));
    lr = vrpanel::Click(loco, vrpanel::VigLow);
    CHECK(lr.vignette == 1 && loco.vignette == 1);
    lr = vrpanel::Click(loco, vrpanel::SharpFirst + 3);
    CHECK(lr.sharpen == 75 && loco.sharpen == 75);
    // E078 colour boost and E079 posture rows: hit at their centres, a click reports the new value once.
    CHECK(centreHits(loco, vrpanel::ColVivid) && centreHits(loco, vrpanel::PosSeat) && centreHits(loco, vrpanel::PosStand));
    CHECK(vrpanel::Click(loco, vrpanel::ColVivid).colour == 2 && loco.colour == 2 && vrpanel::Click(loco, vrpanel::ColVivid).colour == -1);
    CHECK(vrpanel::Click(loco, vrpanel::PosSeat).seated == 1 && loco.seated == 1 && vrpanel::Click(loco, vrpanel::PosSeat).seated == -1);
    CHECK(vrpanel::Click(loco, vrpanel::PosStand).seated == 0 && vrpanel::Click(loco, vrpanel::PosSeat).Changed());
    CHECK(vrpanel::Click(loco, vrpanel::Controls).Changed() == false && loco.controls);
    CHECK(vrpanel::CentreOf(loco, vrpanel::SharpFirst, cu, cv) && vrpanel::HitElement(loco, cu, cv) == vrpanel::None);   // page: settings hidden
    CHECK(vrpanel::Click(loco, vrpanel::VigOff).vignette == -1 && loco.vignette == 1);
    // E064: adaptive triggers and haptics strength rows on the Controls page.
    CHECK(centreHits(loco, vrpanel::TrigOff) && centreHits(loco, vrpanel::TrigOn) && centreHits(loco, vrpanel::HapFirst) && centreHits(loco, vrpanel::HapLast) && centreHits(loco, vrpanel::TiltHand));
    lr = vrpanel::Click(loco, vrpanel::TrigOff);
    CHECK(lr.triggers == 0 && loco.triggers == 0 && lr.Changed());
    CHECK(vrpanel::Click(loco, vrpanel::TrigOff).triggers == -1);
    lr = vrpanel::Click(loco, vrpanel::HapFirst + 3);
    CHECK(lr.haptics == 3 && loco.haptics == 3);
    lr = vrpanel::Click(loco, vrpanel::HapFirst);
    CHECK(lr.haptics == 0 && loco.haptics == 0);
    CHECK(vrpanel::Render(loco, rgba) && rgba[(size_t(843) * vrpanel::Width + 600) * 4 + 3] > 200 && rgba[(size_t(919) * vrpanel::Width + 1020) * 4 + 3] > 200);
    vrpanel::Click(loco, vrpanel::TrigOn); vrpanel::Click(loco, vrpanel::HapFirst + 1);
    // E085 canted eye cameras row (Controls page): hit at the centres, one report per change, label switches to 'next start'.
    CHECK(centreHits(loco, vrpanel::CantOff) && centreHits(loco, vrpanel::CantOn));
    CHECK(vrpanel::Click(loco, vrpanel::CantOn).canted == 1 && loco.canted == 1 && vrpanel::Click(loco, vrpanel::CantOn).canted == -1);
    CHECK(std::wcsstr(vrpanel::CantLabel(loco), L"next start") != nullptr);
    CHECK(vrpanel::Click(loco, vrpanel::CantOff).canted == 0 && std::wcsstr(vrpanel::CantLabel(loco), L"next start") == nullptr);
    {   // D034 left-handed mode and swap sticks rows: Controls page only, one report per change, texts follow the choice.
        vrpanel::Model hm; hm.expanded = true;
        for (int e = vrpanel::HandOff; e <= vrpanel::SwapOn; ++e) {
            CHECK(vrpanel::CentreOf(hm, e, cu, cv));
            const int under = vrpanel::HitElement(hm, cu, cv);
            CHECK(under < vrpanel::HandOff && !vrpanel::Click(hm, e).Changed());
        }
        hm.controls = true;
        for (int e = vrpanel::HandOff; e <= vrpanel::SwapOn; ++e) CHECK(centreHits(hm, e));
        CHECK(centreHits(hm, vrpanel::Controls) && centreHits(hm, vrpanel::CantOn));
        CHECK(!vrpanel::Click(hm, vrpanel::HandOff).Changed() && !vrpanel::Click(hm, vrpanel::SwapOff).Changed());
        vrpanel::ClickResult hr = vrpanel::Click(hm, vrpanel::HandOn);
        CHECK(hr.leftHanded == 1 && hr.swapSticks == -1 && hr.Changed() && hm.leftHanded == 1 && hm.swapSticks == 0);
        CHECK(!vrpanel::Click(hm, vrpanel::HandOn).Changed());
        hr = vrpanel::Click(hm, vrpanel::SwapOn);
        CHECK(hr.swapSticks == 1 && hr.leftHanded == -1 && hm.swapSticks == 1);
        CHECK(vrpanel::Render(hm, rgba) && vrpanel::SaveBmp(rgba, (scratch / L"panel-controls-left.bmp").c_str()));
        CHECK(vrpanel::Click(hm, vrpanel::HandOff).leftHanded == 0 && vrpanel::Click(hm, vrpanel::SwapOff).swapSticks == 0);
        const vrpanel::HandTexts r = vrpanel::TextsFor(false, false), l = vrpanel::TextsFor(true, true);
        CHECK(!std::wcscmp(r.tiltHint, L"L2 + right stick: tilt") && !std::wcscmp(l.tiltHint, L"R2 + left stick: tilt"));
        CHECK(!std::wcscmp(r.rows[2].input, L"Cross / right trigger") && !std::wcscmp(l.rows[2].input, L"Square / left trigger"));
        CHECK(!std::wcscmp(r.rows[5].input, L"Circle  [B]") && !std::wcscmp(l.rows[6].input, L"Circle  [B]"));
        CHECK(!std::wcscmp(r.walkLabel, L"Walk direction (left stick):") && !std::wcscmp(l.walkLabel, L"Walk direction (right stick):"));
    }
    loco.canted = 1;   // drawn with the 'next start' label in panel-controls.bmp
    CHECK(loco.triggers == 1 && loco.haptics == 1);
    CHECK(vrpanel::Render(loco, rgba) && vrpanel::SaveBmp(rgba, (scratch / L"panel-controls.bmp").c_str()));
    vrpanel::Click(loco, vrpanel::Controls);
    CHECK(!loco.controls);
    CHECK(vrpanel::Render(loco, rgba) && vrpanel::SaveBmp(rgba, (scratch / L"panel-comfort.bmp").c_str()));
    // E045: skinned panel from the repo art (assets/ui), same model states.
    {
        const std::filesystem::path art = std::filesystem::path(__FILE__).parent_path().parent_path() / L"assets" / L"ui";
        CHECK(vrpanel::LoadSkin(art.wstring()) && vrpanel::SkinLoaded());
        CHECK(vrpanel::Render(loco, rgba) && vrpanel::SaveBmp(rgba, (scratch / L"panel-skin-settings.bmp").c_str()));
        // E047: render time after the first (cached) draw; play2 showed ~0.5 s per render on the render thread.
        {
            LARGE_INTEGER f{}, t0{}, t1{};
            QueryPerformanceFrequency(&f);
            QueryPerformanceCounter(&t0);
            for (int i = 0; i < 10; ++i) { loco.hover = vrpanel::SnapOff + (i % 4); vrpanel::Render(loco, rgba); }
            QueryPerformanceCounter(&t1);
            const double ms = (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart / 10;
            std::printf("skinned panel render: %.1f ms per draw (cached)\n", ms);
            CHECK(ms < 60);
            loco.hover = vrpanel::None;
        }
        CHECK(rgba[(size_t(381) * vrpanel::Width + 40) * 4 + 3] > 200);
        loco.controls = true;
        CHECK(vrpanel::Render(loco, rgba) && vrpanel::SaveBmp(rgba, (scratch / L"panel-skin-controls.bmp").c_str()));
        CHECK(rgba[(size_t(1039) * vrpanel::Width + 700) * 4 + 3] > 200 && rgba[(size_t(1039) * vrpanel::Width + 1000) * 4 + 3] > 200);   // E085 row drawn
        loco.leftHanded = loco.swapSticks = 1;   // D034
        CHECK(vrpanel::Render(loco, rgba) && vrpanel::SaveBmp(rgba, (scratch / L"panel-skin-controls-left.bmp").c_str()));
        loco.leftHanded = loco.swapSticks = 0;
        loco.controls = false;
        std::vector<std::uint8_t> hint;
        CHECK(vrpanel::RenderHint(vrpanel::HintL2, L"L2 + right stick: tilt", hint) && hint.size() == size_t(vrpanel::HintWidth) * vrpanel::HintHeight * 4);
        {   // save as a panel-sized BMP for a look (hint in the top-left corner)
            std::vector<std::uint8_t> sheet(size_t(vrpanel::Width) * vrpanel::ExpandedHeight * 4, 0);
            const vrpanel::Hint kinds[4] = {vrpanel::HintL2, vrpanel::HintCross, vrpanel::HintRightStick, vrpanel::HintL3R3};
            const wchar_t* texts[4] = {L"L2 + right stick: tilt", L"Cross: walk faster", L"Right stick: turn", L"L3 + R3: recentre"};
            for (int k = 0; k < 4; ++k) {
                CHECK(vrpanel::RenderHint(kinds[k], texts[k], hint));
                for (int hy = 0; hy < vrpanel::HintHeight; ++hy)
                    std::memcpy(&sheet[(size_t(hy + k * (vrpanel::HintHeight + 20)) * vrpanel::Width) * 4], &hint[size_t(hy) * vrpanel::HintWidth * 4], size_t(vrpanel::HintWidth) * 4);
            }
            CHECK(vrpanel::SaveBmp(sheet, (scratch / L"hints.bmp").c_str()));
        }
        vrpanel::Model closed;
        CHECK(vrpanel::Render(closed, rgba) && vrpanel::SaveBmp(rgba, (scratch / L"panel-skin-collapsed.bmp").c_str()));
    }
    CHECK(xrvignette::AlphaAt(0, 2.f, 2.f) == 0 && xrvignette::AlphaAt(1, 0.f, 0.f) == 0 && xrvignette::AlphaAt(2, 0.3f, 0.f) == 0);
    CHECK(xrvignette::AlphaAt(1, 1.8f, 0.f) > 150 && xrvignette::AlphaAt(2, 1.8f, 0.f) > xrvignette::AlphaAt(1, 1.8f, 0.f));
    vrsettings::SetWalkSpeedPercent(400);
    CHECK(vrsettings::WalkSpeedPercent() == 200);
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

    // D032 persistence: strict parse over the INI values, serialise round trip, Load layering, save, reset.
    {
        vrsettings::Values base;   // aim 0, fovea 0, walk 100, snap 0, turn 100, screen 52
        std::vector<std::string> rejected;
        vrsettings::Values v = vrsettings::ParseOver(base, "[RaptureVR]\r\nVrAimMode=1\r\nVrWalkSpeed=150\r\n; comment\r\nVrSnapTurnDeg=45\r\n", &rejected);
        CHECK(v.aim == 1 && v.walk == 150 && v.snap == 45 && v.turn == 100 && v.screen == 52 && rejected.empty());
        rejected.clear();
        v = vrsettings::ParseOver(base,
                                  "VrAimMode=7\nVrWalkSpeed=155\nVrSnapTurnDeg=40\nVrTurnSpeed=abc\nXrScreenFovDegrees=12x\n"
                                  "FoveatedRendering=\nUnknownKey=3\njunk line\nVrTurnSpeed=999999999\nXrScreenFovDegrees=95\n",
                                  &rejected);
        CHECK(v == base && rejected.size() == 10);                      // every malformed / out-of-range line ignored
        v = vrsettings::ParseOver(base, "\xEF\xBB\xBF" "VrTurnSpeed = 80 \nXrScreenFovDegrees=38\nFoveatedRendering=2", &rejected);
        CHECK(v.turn == 80 && v.screen == 38 && v.fovea == 2);           // BOM, spaces, no final newline
        vrsettings::Values all{2, 1, 70, 60, 190, 46};
        CHECK(vrsettings::ParseOver(base, vrsettings::Serialize(all)) == all);
        all.triggers = 0; all.haptics = 3;   // E064
        CHECK(vrsettings::ParseOver(base, vrsettings::Serialize(all)) == all);
        CHECK(vrsettings::Valid("VrHaptics", 0) && vrsettings::Valid("VrHaptics", 3) && !vrsettings::Valid("VrHaptics", 4) && !vrsettings::Valid("VrAdaptiveTriggers", 2));
        CHECK(vrsettings::ParseOver(base, "VrHaptics=9\nVrAdaptiveTriggers=0").haptics == 1 && vrsettings::ParseOver(base, "VrAdaptiveTriggers=0").triggers == 0);
        all.framegen = 3;   // E066 / E086: 3 = native-first Auto
        CHECK(vrsettings::ParseOver(base, vrsettings::Serialize(all)) == all && vrsettings::ParseOver(base, "XrFrameGen=2").framegen == 2 && vrsettings::ParseOver(base, "XrFrameGen=3").framegen == 3 && vrsettings::ParseOver(base, "XrFrameGen=4").framegen == 0);
        CHECK(vrsettings::Valid("XrFrameGen", 1) && vrsettings::Valid("XrFrameGen", 2) && vrsettings::Valid("XrFrameGen", 3) && !vrsettings::Valid("XrFrameGen", 4));
        CHECK(vrsettings::Valid("VrAntiAliasing", 3) && !vrsettings::Valid("VrAntiAliasing", 4));
        {   // E086 panel buttons: DLAA + Auto Frame Gen
            vrpanel::Model pm; pm.expanded = true; pm.dlaaAvailable = true; pm.framegenAvailable = true;
            float pu{}, pv{};
            CHECK(vrpanel::CentreOf(pm, vrpanel::AaDlaa, pu, pv) && vrpanel::HitElement(pm, pu, pv) == vrpanel::AaDlaa);
            CHECK(vrpanel::Click(pm, vrpanel::AaDlaa).aa == 3 && pm.aa == 3);
            CHECK(vrpanel::CentreOf(pm,vrpanel::DlaaToggle,pu,pv) && vrpanel::HitElement(pm,pu,pv)==vrpanel::DlaaToggle);
            CHECK(!pm.dlaaWindow && pm.dlaaArea==42 && !vrpanel::Click(pm,vrpanel::DlaaMore).Changed());
            CHECK(vrpanel::Click(pm,vrpanel::DlaaToggle).Changed() && pm.dlaaWindow);
            CHECK(vrpanel::CentreOf(pm,vrpanel::DlaaLess,pu,pv) && vrpanel::HitElement(pm,pu,pv)==vrpanel::DlaaLess);
            for (int i=0;i<30;++i) vrpanel::Click(pm,vrpanel::DlaaLess);
            CHECK(pm.dlaaArea==20 && !vrpanel::Click(pm,vrpanel::DlaaLess).Changed());
            for (int i=0;i<50;++i) vrpanel::Click(pm,vrpanel::DlaaMore);
            CHECK(pm.dlaaArea==60 && !vrpanel::Click(pm,vrpanel::DlaaMore).Changed());
            vrsettings::Values testArea=base;
            testArea.dlaaWindow=1; testArea.dlaaArea=60;
            CHECK(vrsettings::ParseOver(base,vrsettings::Serialize(testArea))==testArea);
            CHECK(vrpanel::Click(pm,vrpanel::DlaaToggle).Changed() && !pm.dlaaWindow && pm.dlaaArea==60);
            CHECK(vrpanel::CentreOf(pm, vrpanel::FgAuto, pu, pv) && vrpanel::HitElement(pm, pu, pv) == vrpanel::FgAuto);
            CHECK(vrpanel::Click(pm, vrpanel::FgAuto).framegen == 3 && pm.framegen == 3);
            CHECK(vrpanel::CentreOf(pm, vrpanel::DlssLow, pu, pv) && vrpanel::HitElement(pm, pu, pv) == vrpanel::DlssLow);
            CHECK(vrpanel::Click(pm, vrpanel::DlssLow).dlssPreset == 0 && pm.dlssPreset == 0);
            CHECK(vrpanel::CentreOf(pm, vrpanel::DlssHigh, pu, pv) && vrpanel::HitElement(pm, pu, pv) == vrpanel::DlssHigh);
            CHECK(vrpanel::Click(pm, vrpanel::DlssHigh).dlssPreset == 1 && pm.dlssPreset == 1);
            CHECK(vrpanel::CentreOf(pm, vrpanel::JitterOff, pu, pv) && vrpanel::HitElement(pm, pu, pv) == vrpanel::JitterOff);
            CHECK(vrpanel::Click(pm, vrpanel::JitterOff).dlssJitter == 0 && pm.dlssJitter == 0);
            CHECK(vrpanel::CentreOf(pm, vrpanel::JitterOn, pu, pv) && vrpanel::HitElement(pm, pu, pv) == vrpanel::JitterOn);
            CHECK(vrpanel::Click(pm, vrpanel::JitterOn).dlssJitter == 1 && pm.dlssJitter == 1);
        }
        all.leftHanded = 1;   // D034: off by default, round trip, 0 / 1 only
        CHECK(!base.leftHanded && !base.swapSticks && vrsettings::ParseOver(base, vrsettings::Serialize(all)) == all && !(all == base));
        all.leftHanded = 0; all.swapSticks = 1;
        CHECK(vrsettings::ParseOver(base, vrsettings::Serialize(all)) == all);
        CHECK(vrsettings::ParseOver(base, "VrLeftHanded=2\nVrSwapSticks=-1") == base && vrsettings::ParseOver(base, "VrLeftHanded=1").leftHanded == 1);
        all.upscale = 67;   // E073 upscaler: 0 / 67 / 50 only
        CHECK(vrsettings::ParseOver(base, vrsettings::Serialize(all)) == all && vrsettings::ParseOver(base, "XrUpscale=50").upscale == 50 && vrsettings::ParseOver(base, "XrUpscale=60").upscale == 0);
        {   // E073 panel row: Controls page hit + click -> upscale choice
            vrpanel::Model pm; pm.expanded = true; pm.controls = true; pm.framegenAvailable = true;
            float pu{}, pv{};
            CHECK(vrpanel::CentreOf(pm, vrpanel::UpsQuality, pu, pv) && vrpanel::HitElement(pm, pu, pv) == vrpanel::UpsQuality);
            CHECK(vrpanel::Click(pm, vrpanel::UpsQuality).upscale == 67 && pm.upscale == 67 && vrpanel::Click(pm, vrpanel::UpsQuality).upscale == -1);
            CHECK(vrpanel::CentreOf(pm, vrpanel::HapLast, pu, pv) && vrpanel::HitElement(pm, pu, pv) == vrpanel::HapLast);
        }
        all.profile = 1;   // E056: the settings profile survives the round trip; a file without the key reads as profile 0
        CHECK(vrsettings::ParseOver(base, vrsettings::Serialize(all)).profile == 1 && vrsettings::ParseOver(base, "VrRenderScale=115").profile == 0);
        CHECK(vrsettings::Valid("VrSettingsProfile", 1) && !vrsettings::Valid("VrSettingsProfile", -1));
        // E060: 0 = Performance, 1 = Quality (half rate) survive a file round trip; 2..24 stay invalid.
        CHECK(vrsettings::ParseOver(base, "VrRenderScale=1").scale == vrsettings::RenderScaleQuality && vrsettings::ParseOver(base, "VrRenderScale=0").scale == 0);
        CHECK(vrsettings::Valid("VrRenderScale", 1) && !vrsettings::Valid("VrRenderScale", 2) && !vrsettings::Valid("VrRenderScale", 24));
        CHECK(vrsettings::Valid("VrTurnSpeed", 50) && !vrsettings::Valid("VrTurnSpeed", 40) && !vrsettings::Valid("VrTurnSpeed", 105));
        CHECK(vrsettings::Valid("XrScreenFovDegrees", 20) && !vrsettings::Valid("XrScreenFovDegrees", 91) && !vrsettings::Valid("Nope", 1));

        const std::filesystem::path dir = std::filesystem::path(argc > 1 ? argv[1] : ".") / L"persist";
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir, ec);
        const std::filesystem::path ini = dir / L"RaptureVR.ini", user = dir / L"user" / L"settings.ini";
        auto writeText = [](const std::filesystem::path& path, const char* text) {
            FILE* f{};
            if (_wfopen_s(&f, path.c_str(), L"wb") || !f) return false;
            fputs(text, f);
            fclose(f);
            return true;
        };
        const std::string iniText = "[RaptureVR]\r\nVrAimMode=1\r\nVrWalkSpeed=120\r\nVrSnapTurnDeg=30\r\nXrScreenFovDegrees=38\r\nVrSettingsFile=" +
                                    user.string() + "\r\n";
        CHECK(writeText(ini, iniText.c_str()));
        // No user file: INI values.
        std::string log;
        vrsettings::Load(ini, &log);
        CHECK(vrsettings::AimChoice() == 1 && vrsettings::WalkSpeedPercent() == 120 && vrsettings::SnapTurnDeg() == 30 &&
              vrsettings::TurnSpeedPercent() == 100 && vrsettings::ScreenFovDeg() == 38 && log.find("absent") != std::string::npos);
        CHECK(vrsettings::UserFile() == user);
        // Panel changes, saved, reloaded in a "new process" (Load again) -> kept over the INI.
        vrsettings::SetAimChoice(0); vrsettings::SetAimMode(0);
        vrsettings::SetWalkSpeedPercent(180); vrsettings::SetSnapTurnDeg(0); vrsettings::SetTurnSpeedPercent(60); vrsettings::SetScreenFovDeg(54);
        std::string err;
        CHECK(vrsettings::SaveUser(&err) && std::filesystem::exists(user) && !std::filesystem::exists(user.wstring() + L".tmp"));
        vrsettings::SetWalkSpeedPercent(100);
        vrsettings::Load(ini, &log);
        CHECK(vrsettings::AimChoice() == 0 && vrsettings::AimMode() == 0 && vrsettings::WalkSpeedPercent() == 180 && vrsettings::SnapTurnDeg() == 0 &&
              vrsettings::TurnSpeedPercent() == 60 && vrsettings::ScreenFovDeg() == 54 && log.find("loaded") != std::string::npos);
        CHECK(vrsettings::Defaults().walk == 120 && vrsettings::Defaults().aim == 1);
        // A damaged user file: the bad lines fall back to the INI, the good ones stay.
        CHECK(writeText(user, "VrWalkSpeed=9000\nVrTurnSpeed=70\nVrAimMode=head\n"));
        vrsettings::Load(ini, &log);
        CHECK(vrsettings::WalkSpeedPercent() == 120 && vrsettings::TurnSpeedPercent() == 70 && vrsettings::AimChoice() == 1 &&
              log.find("ignored 'VrWalkSpeed=9000'") != std::string::npos);
        // Binary junk: INI values.
        CHECK(writeText(user, "\x01\x02\xff\xfe=\x7f\n\n=5\n"));
        vrsettings::Load(ini, &log);
        CHECK(vrsettings::Choices() == vrsettings::Defaults());
        // Reset: INI values and the file removed; a second reset with no file is fine.
        vrsettings::SetTurnSpeedPercent(150);
        CHECK(vrsettings::SaveUser(&err));
        CHECK(vrsettings::ResetToDefaults(&err) && !std::filesystem::exists(user) && vrsettings::Choices() == vrsettings::Defaults());
        CHECK(vrsettings::ResetToDefaults(&err));
        // E056: INI profile 1 with Auto resolution; an old file (no profile) keeps its walk speed but not its resolution.
        {
            const std::string iniV1 = iniText + "VrSettingsProfile=1\r\nVrRenderScale=0\r\n";
            CHECK(writeText(ini, iniV1.c_str()));
            CHECK(writeText(user, "VrWalkSpeed=150\r\nVrRenderScale=115\r\n"));
            vrsettings::Load(ini, &log);
            CHECK(vrsettings::WalkSpeedPercent() == 150 && vrsettings::RenderScalePercent() == 0 && log.find("file profile 0 < INI profile 1") != std::string::npos);
            vrsettings::SetRenderScalePercent(100);   // a new panel choice is saved with profile 1 and kept next time
            CHECK(vrsettings::SaveUser(&err));
            vrsettings::Load(ini, &log);
            CHECK(vrsettings::RenderScalePercent() == 100 && log.find("file profile") == std::string::npos);
            CHECK(vrsettings::ResetToDefaults(&err));
            CHECK(writeText(ini, iniText.c_str()));
        }
        // Unwritable path (a directory where the file should be): save fails, values unchanged.
        std::filesystem::create_directories(user, ec);
        vrsettings::SetTurnSpeedPercent(90);
        CHECK(!vrsettings::SaveUser(&err) && vrsettings::TurnSpeedPercent() == 90);
        vrsettings::SetForTest(vrsettings::Values{}, {});   // nothing below touches a settings file
        std::filesystem::remove_all(dir, ec);
    }

    // E042 DirectInput mouse injection: pending laser movement becomes DIMOFS_X / DIMOFS_Y records after the real ones.
    {
        struct Rec { DWORD ofs, data, time, seq; UINT_PTR app; };
        Rec buffer[4]{};
        buffer[0] = {8, 0x80, 1, 41, 0};   // a real button record
        DWORD count = 1;
        dimouse::AddMove(5, -3);
        dimouse::InjectForTest(buffer, sizeof(Rec), count, 4);
        CHECK(count == 3 && buffer[1].ofs == 0 && static_cast<long>(buffer[1].data) == 5 && buffer[2].ofs == 4 &&
              static_cast<long>(buffer[2].data) == -3 && buffer[0].ofs == 8);
        count = 0;
        dimouse::InjectForTest(buffer, sizeof(Rec), count, 4);
        CHECK(count == 0);                                           // consumed once
        dimouse::AddMove(500, 0);                                    // clamped, Y zero -> one record
        dimouse::InjectForTest(buffer, sizeof(Rec), count, 4);
        CHECK(count == 1 && static_cast<long>(buffer[0].data) == 64);
        count = 4;
        dimouse::AddMove(1, 1);
        dimouse::InjectForTest(buffer, sizeof(Rec), count, 4);       // full buffer: nothing written past capacity
        CHECK(count == 4);
    }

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
