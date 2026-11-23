// L1 checks for D027 foveation: rate maps (src/fovea_math.h) with the PSVR2 FOV logged in e32-hmd1, gaze
// handling, mode fallback, and the NVAPI module's install / refusal on a real and a WARP D3D11 device.
#include "fovea_math.h"
#include "foveation.h"
#include "vr_settings.h"
#include "xrsim_mask_data.h"   // E061: SteamVR PSVR2 visibility-mask line loops (tools/xrsim/src)
#include <Windows.h>
#include <d3d11.h>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

using namespace fovea;
static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { std::printf("FAIL: " __VA_ARGS__); std::printf("\n"); ++failures; } } while (0)

// PSVR2 runtime FOV from e32-hmd1 (logged in radians: L -1.073 R 0.758 U/D 0.926) as tangents.
static Tangents Rendered() { return {-1.842f, 1.842f, 1.329f, -1.329f}; }   // D021 symmetric cover
static Tangents LensLeft() { return {-1.842f, 0.947f, 1.329f, -1.329f}; }
static Tangents LensRight() { return {-0.947f, 1.842f, 1.329f, -1.329f}; }
constexpr std::uint32_t W = 2560, H = 1440, TW = W / 16, TH = H / 16;

static float TileTx(std::uint32_t x) { const Tangents r = Rendered(); return r.l + (x * 16.f + 8.f) / W * (r.r - r.l); }

int main(int argc, char** argv)
{
    std::vector<std::uint8_t> left(TW * TH), right(TW * TH);
    BuildMap(left.data(), TW, TH, W, H, Rendered(), LensLeft(), 0, 0, 40, 55);
    BuildMap(right.data(), TW, TH, W, H, Rendered(), LensRight(), 0, 0, 40, 55);
    CHECK(left[(TH / 2) * TW + TW / 2] == 0, "centre tile of the left eye not full rate");
    CHECK(left[0] == 2 && left[TW * TH - 1] == 2, "left eye corners not 4x4");
    int outside = 0, outsideCoarse = 0, mirrored = 0;
    for (std::uint32_t y = 0; y < TH; ++y)
        for (std::uint32_t x = 0; x < TW; ++x) {
            if (TileTx(x) > 0.947f) { ++outside; outsideCoarse += left[y * TW + x] == 2; }
            mirrored += left[y * TW + x] == right[y * TW + (TW - 1 - x)];
        }
    CHECK(outside > 0 && outside == outsideCoarse, "left-eye tiles outside the lens FOV are not all 4x4 (%d of %d)", outsideCoarse, outside);
    CHECK(std::fabs(outside / float(TW) / TH - 0.244f) < 0.01f, "outside-lens share %.3f, expected ~0.244", outside / float(TW) / TH);
    CHECK(mirrored == int(TW * TH), "right eye is not the mirror image of the left (%d of %u)", mirrored, TW * TH);
    const float share = ShadedShare(left.data(), TW * TH);
    CHECK(share > 0.3f && share < 0.4f, "fixed 40/55 share %.2f out of range", share);
    std::printf("fixed 40/55 deg: shaded share %.2f, outside-lens tiles %.1f%%\n", share, 100.f * outside / (TW * TH));

    // Inner-only pattern (rings beyond the frustum): only the outside-lens block is coarse.
    std::vector<std::uint8_t> inner(TW * TH);
    BuildMap(inner.data(), TW, TH, W, H, Rendered(), LensLeft(), 0, 0, 80, 80);
    const float innerShare = ShadedShare(inner.data(), TW * TH);
    CHECK(std::fabs(innerShare - (1.f - 0.244f * (1.f - 1.f / 16))) < 0.02f, "inner-only share %.3f", innerShare);

    // Gaze: full rate follows the gaze; the lens centre falls into the 2x2 ring with eye-tracked radii.
    float d[3] = {0.3f, 0.f, -1.f};
    float cx{}, cy{};
    CHECK(GazeTangent(d, cx, cy) && std::fabs(cx - 0.3f) < 1e-5f && std::fabs(cy) < 1e-5f, "gaze tangent");
    std::vector<std::uint8_t> gaze(TW * TH);
    BuildMap(gaze.data(), TW, TH, W, H, Rendered(), LensLeft(), cx, cy, 15, 30);
    const std::uint32_t gx = static_cast<std::uint32_t>((0.3f + 1.842f) / 3.684f * W / 16);
    CHECK(gaze[(TH / 2) * TW + gx] == 0, "tile under the gaze not full rate");
    CHECK(gaze[(TH / 2) * TW + TW / 2] == 1, "lens centre (16.7 deg from the gaze) not 2x2");
    const float back[3] = {0, 0, 1}, nan3[3] = {NAN, 0, -1}, side[3] = {1, 0, -0.1f};
    CHECK(!GazeTangent(back, cx, cy) && !GazeTangent(nan3, cx, cy) && !GazeTangent(side, cx, cy), "bad gaze accepted");

    // Mode fallback and scene-size filter.
    CHECK(EffectiveMode(0, true) == 0 && EffectiveMode(1, false) == 1 && EffectiveMode(2, true) == 2 && EffectiveMode(2, false) == 1,
          "effective mode table");
    CHECK(SceneSized(2560, 1440, 2560, 1440) && SceneSized(2576, 1456, 2560, 1440) && !SceneSized(1280, 720, 2560, 1440) &&
          !SceneSized(2048, 2048, 2560, 1440), "scene-size filter");
    CHECK(!ValidTangents({0, 0, 0, 0}) && ValidTangents(Rendered()), "tangent validation");

    // Module install: settings default, then a WARP device (no NVIDIA VRS) and the hardware device.
    const std::filesystem::path scratch = argc > 1 ? argv[1] : "fovea_smoke_scratch";
    std::filesystem::create_directories(scratch);
    const auto log = scratch / "RaptureVR.log";
    std::filesystem::remove(log);
    CHECK(vrsettings::FoveationMode() == 0 && !vrsettings::FoveationAvailable(), "foveation settings default");
    vrsettings::SetFoveationMode(7);
    CHECK(vrsettings::FoveationMode() == 2, "foveation mode clamp");
    vrsettings::SetFoveationMode(1);
    CHECK(std::wstring(StatusLabel()).find(L"Not enabled") == 0, "status before Arm");
    Arm(log, Options{});
    ID3D11Device* device{};
    ID3D11DeviceContext* context{};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context);
    if (SUCCEEDED(hr)) {
        Install(device, context, nullptr);
        std::ifstream in(log);
        std::stringstream text;
        text << in.rdbuf();
        const bool installed = text.str().find("fovea: installed") != std::string::npos;
        const bool refused = text.str().find("fovea: REFUSED") != std::string::npos;
        CHECK(installed != refused, "install must log exactly one of installed / REFUSED");
        CHECK(installed == vrsettings::FoveationAvailable(), "FoveationAvailable does not match the install result");
        std::printf("hardware device: %s; status \"%ls\"\n", installed ? "NVAPI VRS installed" : "refused (no NVIDIA VRS)", StatusLabel());
        // A present without eye cameras must leave rates off and not fail.
        OnPresent(nullptr);
        OnTargets(context, 0, nullptr, nullptr);
        context->Release();
        device->Release();
    } else {
        std::printf("no hardware D3D11 device (0x%08lX); install part skipped\n", hr);
    }
    {   // E057: ring lists. Defaults must reproduce the two-ring map exactly; parser refuses malformed lists.
        Zones z; z.edgeDeg[0] = 40; z.edgeDeg[1] = 55;
        std::vector<std::uint8_t> zl(TW * TH);
        BuildMapZones(zl.data(), TW, TH, W, H, Rendered(), LensLeft(), 0, 0, z);
        int pal[16]; ZonePalette(z, pal);
        int same = 0;
        for (std::uint32_t i = 0; i < TW * TH; ++i) same += (pal[zl[i]] == 5 ? 0 : pal[zl[i]] == 8 ? 1 : 2) == left[i];
        CHECK(same == static_cast<int>(TW * TH), "default zones differ from the two-ring map (%d of %u)", same, TW * TH);
        Zones p;
        CHECK(ParseZones("18:1x1,26:1x2,34:2x2,42:2x4,*:4x4", p) && p.count == 4 && p.rate[1] == 6 && p.rate[4] == 11, "valid list refused");
        Zones c;
        CHECK(ParseZones("45:1x1,60:2x2,*:4x4,lens:100,out:cull", c) && c.lensCull == 1.0f && c.outsideRate == 0 && c.count == 2, "lens/out tokens refused");
        Zones q = p;
        CHECK(!ParseZones("26:1x1,18:2x2,*:4x4", q) && !ParseZones("18:1x1,26:2x2", q) && !ParseZones("18:3x3,*:4x4", q), "invalid list accepted");
        // Shading share on the canted 2672x2728 eye (symmetric tan 1.302 x 1.327, whole image = lens), gaze centred.
        const Tangents canted{-1.302f, 1.302f, 1.327f, -1.327f};
        const std::uint32_t cw = 2672, ch = 2728, ctw = (cw + 15) / 16, cth = (ch + 15) / 16;
        std::vector<std::uint8_t> t(ctw * cth);
        const char* lists[] = {"45:1x1,60:2x2,*:4x4", "26:1x1,42:2x2,*:4x4", "45:1x1,52:1x2,60:2x2,68:2x4,*:4x4",
                               "35:1x1,45:1x2,55:2x2,65:2x4,*:4x4", "18:1x1,26:1x2,34:2x2,42:2x4,*:4x4", "20:1x1,30:1x2,40:2x2,50:2x4,*:4x4"};
        for (const char* text : lists) {
            Zones zz; ParseZones(text, zz);
            for (float cull : {0.f, 1.0f, 1.1f}) {
                zz.lensCull = cull; zz.outsideRate = 0;
                BuildMapZones(t.data(), ctw, cth, cw, ch, canted, canted, 0, 0, zz);
                int outsideTiles = 0; for (auto v : t) outsideTiles += v == kOutsideIndex;
                std::printf("zones %-36s lensCull %.1f: shaded share %.3f, culled %.1f %%\n", text, cull,
                            ShadedShareZones(t.data(), ctw * cth, zz), 100.0 * outsideTiles / t.size());
            }
        }
    }
    {   // E061 mask cull on SteamVR's PSVR2 visibility mask: canted 2672x2728 eyes, nothing that touches the visible
        // area may be culled (every culled tile sampled 9x9 incl. its edges lies outside the loop).
        const float* loops[2] = {kMaskLoop0, kMaskLoop1};
        const int counts[2] = {static_cast<int>(sizeof kMaskLoop0 / (2 * sizeof(float))), static_cast<int>(sizeof kMaskLoop1 / (2 * sizeof(float)))};
        const std::uint32_t cw = 2672, ch = 2728, ctw = (cw + 15) / 16, cth = (ch + 15) / 16;
        for (int eye = 0; eye < 2; ++eye) {
            float l = 1e9f, r = -1e9f, u = -1e9f, dn = 1e9f;
            for (int i = 0; i < counts[eye]; ++i) {
                const float x = loops[eye][2 * i], y = loops[eye][2 * i + 1];
                l = std::fmin(l, x); r = std::fmax(r, x); u = std::fmax(u, y); dn = std::fmin(dn, y);
            }
            const float c = (std::atan(l) + std::atan(r)) * 0.5f, hw = std::tan((std::atan(r) - std::atan(l)) * 0.5f);
            const float hh = std::fmax(std::fabs(u), std::fabs(dn));
            const Tangents rendered{-hw, hw, hh, -hh};
            std::vector<float> canted;
            float maxY = 0;
            for (int i = 0; i < counts[eye]; ++i) {
                float ox = 0, oy = 0;
                CHECK(ViewToCanted(loops[eye][2 * i], loops[eye][2 * i + 1], c, 0.f, ox, oy), "mask: loop point behind the eye");
                canted.push_back(ox); canted.push_back(oy); maxY = std::fmax(maxY, std::fabs(oy));
            }
            CHECK(std::fabs(maxY - 1.521f) < 0.01f, "mask eye %d: canted loop max |y| %.3f, expected 1.521 (E059)", eye, maxY);
            for (float margin : {0.f, 16.f}) {
                std::vector<std::uint8_t> t(ctw * cth, 0);
                const std::uint32_t culled = ApplyMaskCull(t.data(), ctw, cth, cw, ch, rendered, canted.data(), counts[eye], margin);
                int bad = 0;
                for (std::uint32_t y = 0; y < cth; ++y)
                    for (std::uint32_t x = 0; x < ctw; ++x) {
                        if (t[y * ctw + x] != kMaskIndex) continue;
                        for (int sy = 0; sy <= 8; ++sy)
                            for (int sx = 0; sx <= 8; ++sx) {
                                const float px = x * 16.f + sx * 2.f, py = y * 16.f + sy * 2.f;
                                const float tx = rendered.l + px / cw * (rendered.r - rendered.l), ty = rendered.u - py / ch * (rendered.u - rendered.d);
                                if (PointInLoop(tx, ty, canted.data(), counts[eye])) ++bad;
                            }
                    }
                CHECK(bad == 0, "mask eye %d margin %.0f: %d visible samples in culled tiles", eye, margin, bad);
                const double maskShare = 100.0 * culled / t.size();
                CHECK(maskShare > 3.0 && maskShare < 7.7, "mask eye %d margin %.0f: culled %.1f %% (expected 3..7.7)", eye, margin, maskShare);
                std::printf("mask cull eye %d (cant %.2f deg) margin %.0f px: culled %u tiles = %.1f %% of the eye image, visible samples hit %d\n",
                            eye, c * 57.29578f, margin, culled, maskShare, bad);
            }
        }
    }
    {   // E073: gaze centre in the canted eye frame (PSVR2 fov L -61.5/+43.4 -> left eye c = -9.05 deg, right +9.05)
        const float c = (-1.073f + 0.758f) * 0.5f;
        float ox{}, oy{};
        CHECK(ViewToCanted(0.f, 0.f, c, 0.f, ox, oy), "E073 cant: straight gaze behind the eye");
        CHECK(std::fabs(std::atan(ox) * 57.29578f - 9.03f) < 0.1f && std::fabs(oy) < 1e-5f, "E073 cant: straight gaze in the left eye at %.2f deg (expected +9.03)", std::atan(ox) * 57.29578f);
        CHECK(ViewToCanted(0.f, 0.f, -c, 0.f, ox, oy) && std::fabs(std::atan(ox) * 57.29578f + 9.03f) < 0.1f, "E073 cant: right eye %.2f deg (expected -9.03)", std::atan(ox) * 57.29578f);
        // the zone built from the head tangent (pre-E073) misses a straight gaze by the cant; the canted centre by 0
        CHECK(std::fabs(TangentAngleDeg(0.f, 0.f, ox, oy) - 9.03f) < 0.1f, "E073 cant: head-tangent centre off by %.2f deg", TangentAngleDeg(0.f, 0.f, ox, oy));
        // TangentAngleDeg small angles (where acos in float rounds to 0)
        const float a = std::tan(0.05f * 0.0174533f);
        CHECK(std::fabs(TangentAngleDeg(0.3f, -0.2f, 0.3f + a * 1.1f, -0.2f) - 0.05f) < 0.01f, "E073 angle: 0.05 deg read %.4f", TangentAngleDeg(0.3f, -0.2f, 0.3f + a * 1.1f, -0.2f));
        // filter: fixation noise averaged, saccade taken at once
        GazeFilter f;
        float out[3]{};
        unsigned rng = 7u;
        auto rnd = [&]() { rng = rng * 1664525u + 1013904223u; return (rng >> 8) / 16777216.f - 0.5f; };
        double rawDev = 0, filtDev = 0;
        for (int i = 0; i < 400; ++i) {
            const float nx = rnd() * 0.035f, ny = rnd() * 0.035f;   // ~ +-1 deg uniform noise around (0.2, -0.1)
            const float dg[3]{0.2f + nx, -0.1f + ny, -1.f};
            FilterGaze(f, dg, 11.1f, 4.f, 60.f, out);
            if (i > 50) { rawDev += TangentAngleDeg(dg[0], dg[1], 0.2f, -0.1f); filtDev += TangentAngleDeg(out[0] / -out[2], out[1] / -out[2], 0.2f, -0.1f); }
        }
        CHECK(filtDev < rawDev * 0.5, "E073 filter: noise %.3f -> %.3f deg mean (expected < half)", rawDev / 349, filtDev / 349);
        const float jump[3]{-0.2f, 0.1f, -1.f};   // ~22 deg away
        FilterGaze(f, jump, 11.1f, 4.f, 60.f, out);
        CHECK(TangentAngleDeg(out[0] / -out[2], out[1] / -out[2], -0.2f, 0.1f) < 0.01f, "E073 filter: saccade not taken at once");
        std::printf("E073 gaze: cant %.2f deg per eye, filter noise %.2f -> %.2f deg\n", std::atan(-ox) * 57.29578f, rawDev / 349, filtDev / 349);
        // guard: x0.5 keeps the 1x1 edge at the floor, later edges outside it
        Zones z{};
        CHECK(ParseZones("30:1x1,38:1x2,46:2x2,*:4x4", z), "E073 zones parse");
        GuardEdges(z, 0.5f, 26.f);
        CHECK(z.edgeDeg[0] == 26.f && z.edgeDeg[1] == 28.f && z.edgeDeg[2] == 30.f, "E073 guard x0.5: %.1f %.1f %.1f (expected 26 28 30)", z.edgeDeg[0], z.edgeDeg[1], z.edgeDeg[2]);
        Zones z2{};
        ParseZones("30:1x1,38:1x2,46:2x2,*:4x4", z2);
        GuardEdges(z2, 0.8f, 26.f);
        CHECK(z2.edgeDeg[0] == 26.f && std::fabs(z2.edgeDeg[1] - 30.4f) < 0.01f && std::fabs(z2.edgeDeg[2] - 36.8f) < 0.01f, "E073 guard x0.8: %.1f %.1f %.1f", z2.edgeDeg[0], z2.edgeDeg[1], z2.edgeDeg[2]);
        // shading share of the old and new eye-tracked rings around a straight gaze (canted 3312x3376 eye, tan 1.302 x 1.329)
        const Tangents r{-1.302f, 1.302f, 1.329f, -1.329f};
        const std::uint32_t EW = 3312, EH = 3376, ETW = (EW + 15) / 16, ETH = (EH + 15) / 16;
        std::vector<std::uint8_t> tiles(ETW * ETH);
        float cgx{}, cgy{};
        ViewToCanted(0.f, -0.1f, c, 0.f, cgx, cgy);
        const char* lists[] = {"26:1x1,42:2x2,*:4x4", "30:1x1,38:1x2,46:2x2,*:4x4", "13:1x1,21:2x2,*:4x4", "26:1x1,28:1x2,30:2x2,*:4x4"};
        for (const char* l : lists) {
            Zones zz{};
            ParseZones(l, zz);
            BuildMapZones(tiles.data(), ETW, ETH, EW, EH, r, r, cgx, cgy, zz);
            std::printf("E073 share %-30s %.3f\n", l, ShadedShareZones(tiles.data(), ETW * ETH, zz));
        }
    }
    std::printf(failures ? "fovea_smoke: %d FAILURES\n" : "fovea_smoke: ok\n", failures);
    return failures ? 1 : 0;
}
