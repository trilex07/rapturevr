// L1 checks for src/vr_math.h: basis change, yaw split, matrix round trip, eye offsets.
#include "vr_math.h"
#include "render_size.h"
#include <cstdio>
#include <cstdlib>

using namespace vrm;
static int failures = 0;
static void Near(float a, float b, const char* what, float eps = 1e-4f)
{
    if (std::fabs(a - b) > eps) { std::printf("FAIL %s: %f vs %f\n", what, a, b); ++failures; }
}
static Q AxisAngle(V3 axis, float angle)
{
    const float s = std::sin(angle / 2);
    return Normalize({std::cos(angle / 2), axis.x * s, axis.y * s, axis.z * s});
}

int main()
{
    constexpr float pi = 3.14159265358979f;
    // Identity XR head looks along Cry +Y.
    {
        const V3 f = Rotate(XrToCry(Q{}), {0, 1, 0});
        Near(f.x, 0, "id fwd x"); Near(f.y, 1, "id fwd y"); Near(f.z, 0, "id fwd z");
    }
    // XR head turned left 90 deg (about XR +Y) looks along Cry -X.
    {
        const V3 f = Rotate(XrToCry(AxisAngle({0, 1, 0}, pi / 2)), {0, 1, 0});
        Near(f.x, -1, "left fwd x"); Near(f.y, 0, "left fwd y");
        Near(YawOf(XrToCry(AxisAngle({0, 1, 0}, pi / 2))), pi / 2, "left yaw");
    }
    // XR head pitched up 30 deg (about XR +X) looks up in Cry (+Z component positive).
    {
        const V3 f = Rotate(XrToCry(AxisAngle({1, 0, 0}, pi / 6)), {0, 1, 0});
        Near(f.z, std::sin(pi / 6), "pitch up z"); Near(f.y, std::cos(pi / 6), "pitch up y");
    }
    // XR positions: forward (-Z) -> Cry +Y, up (+Y) -> Cry +Z.
    {
        const V3 p = XrToCry(V3{0.1f, 0.2f, -0.3f});
        Near(p.x, 0.1f, "pos x"); Near(p.y, 0.3f, "pos y"); Near(p.z, 0.2f, "pos z");
    }
    // Yaw extraction of a yaw*pitch rotation returns the yaw.
    {
        const Q q = Mul(YawQ(0.7f), AxisAngle({1, 0, 0}, 0.4f));
        Near(YawOf(q), 0.7f, "yaw of yaw*pitch");
    }
    // Matrix round trip.
    {
        const Q q = Normalize(Mul(YawQ(-2.1f), AxisAngle({1, 0, 0}, -0.3f)));
        float m[12]{};
        ToMatrix(q, {1, 2, 3}, m);
        const Q back = FromMatrix(m);
        const float dot = std::fabs(q.w * back.w + q.x * back.x + q.y * back.y + q.z * back.z);
        Near(dot, 1, "matrix round trip");
        Near(m[3], 1, "m pos x"); Near(m[11], 3, "m pos z");
    }
    // Eye offsets: with body yaw 90 deg left and head identity, the left eye (-x in XR) sits at Cry -Y... i.e.
    // the body's right axis is -Y after a 90 deg left turn, so the left eye is at +Y? Check numerically:
    {
        const EyeOut l = EyeCamera(YawQ(pi / 2), {0, 0, 0}, Q{}, {-0.032f, 0, 0}, {}, 1);
        const EyeOut r = EyeCamera(YawQ(pi / 2), {0, 0, 0}, Q{}, {0.032f, 0, 0}, {}, 1);
        // right axis after +90 yaw = (cos90, sin90, 0) = (0,1,0); left eye at -0.032*(0,1,0).
        Near(l.pos.y, -0.032f, "left eye y"); Near(r.pos.y, 0.032f, "right eye y");
        Near(r.pos.x - l.pos.x, 0, "eye x equal");
        // world scale doubles the separation
        const EyeOut r2 = EyeCamera(YawQ(pi / 2), {0, 0, 0}, Q{}, {0.032f, 0, 0}, {}, 2);
        Near(r2.pos.y, 0.064f, "scaled eye");
    }
    // 6DoF: head moved 0.1 m forward (XR -Z) with body yaw 0 -> Cry +Y.
    {
        const EyeOut e = EyeCamera(Q{}, {5, 5, 5}, Q{}, {}, {0, 0, -0.1f}, 1);
        Near(e.pos.y, 5.1f, "head forward");
    }
    // Symmetric cover.
    {
        const Fov s = SymmetricCover({-0.9f, 0.8f, 0.85f, -0.95f});
        Near(s.left, -0.9f, "sym l"); Near(s.right, 0.9f, "sym r"); Near(s.up, 0.95f, "sym u"); Near(s.down, -0.95f, "sym d");
    }
    // Yaw/pitch round trip and wrap.
    {
        const Q q = YawPitchQ(2.5f, -0.6f);
        Near(YawOf(q), 2.5f, "yp yaw"); Near(PitchOf(q), -0.6f, "yp pitch");
        Near(WrapPi(3 * pi / 2), -pi / 2, "wrap +"); Near(WrapPi(-3 * pi / 2), pi / 2, "wrap -");
    }
    // VrAimMode step: first frame takes the game yaw; the game's own turn since our write goes to the body;
    // target = body + head yaw, pitch = head pitch (clamped).
    {
        const Q head = YawPitchQ(0.5f, 0.3f);
        AimFrame a = AimStep(0, 1.0f, false, 0, head, 1.4f);
        Near(a.bodyYaw, 1.0f, "aim first body"); Near(a.writeYaw, 1.5f, "aim first yaw"); Near(a.writePitch, 0.3f, "aim first pitch");
        // game shows our write plus a stick turn of 0.1
        AimFrame b = AimStep(a.bodyYaw, a.writeYaw + 0.1f, true, a.writeYaw, head, 1.4f);
        Near(b.bodyYaw, 1.1f, "aim stick to body"); Near(b.writeYaw, 1.6f, "aim yaw follows");
        // no stick: body unchanged even across the +-pi seam
        AimFrame c = AimStep(3.0f, WrapPi(3.0f + 0.5f), true, WrapPi(3.0f + 0.5f), head, 1.4f);
        Near(c.bodyYaw, 3.0f, "aim seam body"); Near(c.writeYaw, WrapPi(3.5f), "aim seam yaw");
        AimFrame d = AimStep(0, 0, true, 0, YawPitchQ(0, 1.5f), 1.2f);
        Near(d.writePitch, 1.2f, "aim pitch clamp");
    }
    // E039: view-angle matching modulo 360 (stored yaw beyond +-180 deg seen: -209.57 e32-hmd1, -183.75 e38-aim4).
    {
        constexpr float d = pi / 180;
        const float far[3] = {0, 0, (-49.2f - 4 * 360) * d};   // -1489.2 deg = -26 rad: refused by the old 20 rad bound
        if (!PlausibleViewAngles(far)) { std::printf("FAIL unwrapped yaw -26 rad not plausible\n"); ++failures; }
        float dy{}, dp{};
        ViewAnglesDelta(far, -0.67f * d, -49.2f * d, dy, dp);
        Near(dy, 0, "unwrapped yaw delta", 0.05f); Near(dp, 0.67f, "pitch delta", 0.01f);
        const float wrapped[3] = {0, 0, -209.57f * d};   // e32-hmd1: camera 150.64 (150.43 + small turn)
        ViewAnglesDelta(wrapped, 0, 150.43f * d, dy, dp);
        Near(dy, 0, "e32-hmd1 wrap", 0.01f);
        const float other[3] = {0, 0, 1039.19f * d};   // e36-hmd1 nearest: -40.81 mod 360 vs camera -49.20
        ViewAnglesDelta(other, 0, -49.2f * d, dy, dp);
        Near(dy, 8.39f, "e36-hmd1 nearest", 0.02f);
        const float big[3] = {0, 0, 1497.f}, roll[3] = {0, 0.1f, 0}, nan[3] = {0, 0, std::nanf("")}, pitchBad[3] = {2.f, 0, 0};
        if (PlausibleViewAngles(big) || PlausibleViewAngles(roll) || PlausibleViewAngles(nan) || PlausibleViewAngles(pitchBad)) {
            std::printf("FAIL plausibility bounds\n");
            ++failures;
        }
    }
    // E040/D030: render size from the runtime recommendation: 16:9, equal pixel count x scale^2, multiples of 8.
    {
        const auto at = [&](unsigned w, unsigned h, double scale, int ew, int eh, const char* what) {
            const rsize::Size s = rsize::FromRecommended(w, h, scale);
            if (s.width != ew || s.height != eh) { std::printf("FAIL %s: %dx%d vs %dx%d\n", what, s.width, s.height, ew, eh); ++failures; }
        };
        at(2676, 2728, 1.0, 3600, 2024, "psvr2 100%");          // 7.30 Mpx -> 3598x2026 -> multiples of 8
        at(1892, 1929, 1.0, 2544, 1432, "psvr2 ~50%");          // close to the tested 2560x1440
        at(2676, 2728, 0.7, 2520, 1416, "render scale 0.7");
        at(2676, 2728, 9.0, 3600, 2024, "scale out of range -> 1.0");
        at(300, 300, 1.0, 968, 544, "minimum height 540 -> 544");
        {   // E050: rendered-FOV aspect (PSVR2 symmetric cover ~1.386): same pixel count, square pixels
            const rsize::Size s = rsize::FromRecommended(2676, 2728, 1.0, 1.842 / 1.329);
            if (s.width != 3184 || s.height != 2296) { std::printf("FAIL fov aspect: %dx%d\n", s.width, s.height); ++failures; }
        }
        at(0, 2728, 1.0, 0, 0, "no recommendation");
        if (rsize::ParseScale(L"0.75") != 0.75 || rsize::ParseScale(L"abc") != 1.0 || rsize::ParseScale(L"5") != 1.0 ||
            rsize::ParseScale(L"") != 1.0) { std::printf("FAIL RenderScale parsing\n"); ++failures; }
    }
    // E072 head walk: stick forward with the head turned 90 deg left walks left; 90 right walks right; 180 walks back;
    // strafe right with the head left walks forward; length kept, clamped at the axis range.
    {
        const auto at = [&](short lx, short ly, float deg, int ex, int ey, const char* what) {
            short x{}, y{};
            vrm::RotateStick(lx, ly, deg / 57.29578f, &x, &y);
            if (std::abs(x - ex) > 2 || std::abs(y - ey) > 2) { std::printf("FAIL head walk %s: (%d,%d) vs (%d,%d)\n", what, x, y, ex, ey); ++failures; }
        };
        at(0, 30000, 0, 0, 30000, "no turn");
        at(0, 30000, 90, -30000, 0, "head left");
        at(0, 30000, -90, 30000, 0, "head right");
        at(0, 30000, 180, 0, -30000, "head back");
        at(30000, 0, 90, 0, 30000, "strafe right, head left");
        at(0, 32767, 45, -23170, 23170, "45 left");
        at(32767, 32767, 45, 0, 32767, "corner clamp");
    }
    std::printf(failures ? "vr_math: %d failures\n" : "vr_math: all checks passed\n", failures);
    return failures ? 1 : 0;
}
