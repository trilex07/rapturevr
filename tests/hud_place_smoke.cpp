// E065: HUD placement math (src/hud_place.h) for the PSVR2 canted eyes (E055: ±9.05°, symmetric ±52.45° x ±53°).
#include "hud_place.h"

#include <cmath>
#include <cstdio>

namespace {
int failures = 0;
void Check(bool ok, const char* what, double a = 0, double b = 0)
{
    if (!ok) { ++failures; std::printf("FAIL %s (%.5f %.5f)\n", what, a, b); }
}
constexpr double pi = 3.14159265358979323846;
double Rad(double d) { return d * pi / 180; }
hudplace::Quat Yaw(double deg)   // rotation about +Y (OpenXR up); positive = turn left
{
    return {0, std::sin(Rad(deg) / 2), 0, std::cos(Rad(deg) / 2)};
}
hudplace::Quat Mul(const hudplace::Quat& a, const hudplace::Quat& b)
{
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
}

int main()
{
    using namespace hudplace;
    const double cant = 9.05, ipd = 0.064;
    const Fov fov{-Rad(52.45), Rad(52.45), Rad(53.0), -Rad(53.0)};
    const double yaws[] = {0.0, 70.0, -130.0};
    for (double headYaw : yaws) {
        const Quat h = Yaw(headYaw);
        const Vec3 hp{0.3, 1.6, -2.0};
        const Vec3 off = Rotate(h, {ipd / 2, 0, 0});
        Quat q[2] = {Mul(h, Yaw(cant)), Mul(h, Yaw(-cant))};   // left eye turned left (outward), right eye right
        Vec3 p[2] = {{hp.x - off.x, hp.y - off.y, hp.z - off.z}, {hp.x + off.x, hp.y + off.y, hp.z + off.z}};
        Quat head; Vec3 headPos;
        HeadFrom(q, p, head, headPos);
        Check(std::fabs(headPos.x - hp.x) < 1e-9 && std::fabs(headPos.z - hp.z) < 1e-9, "head midpoint");
        const Vec3 f = Rotate(head, {0, 0, -1}), fr = Rotate(h, {0, 0, -1});
        Check(std::fabs(f.x - fr.x) < 1e-9 && std::fabs(f.z - fr.z) < 1e-9, "head forward = mid of the canted eyes", f.x, fr.x);
        double u[2], v[2];
        for (int i = 0; i < 2; ++i) Check(ProjectHeadPoint(head, headPos, q[i], p[i], fov, 0, -17, 2.0, u[i], v[i]), "in front");
        // Vertical: 17° below the gaze, same row in both eyes (no vertical disparity).
        const double vExp = 0.5 + std::tan(Rad(17)) / (2 * std::tan(Rad(53)));
        Check(std::fabs(v[0] - vExp) < 0.004 && std::fabs(v[1] - vExp) < 0.004, "17 deg below -> row", v[0], vExp);
        Check(std::fabs(v[0] - v[1]) < 1e-6, "same row in both eyes", v[0], v[1]);
        // Horizontal: each canted eye sees the centre point off its own centre, inward (left eye right of centre).
        Check(u[0] > 0.55 && u[0] < 0.58 && u[1] < 0.45 && u[1] > 0.42, "canted offset", u[0], u[1]);
        Check(std::fabs((u[0] - 0.5) + (u[1] - 0.5)) < 1e-6, "mirror symmetric", u[0], u[1]);
        // Depth: the 2 m point needs more crossed disparity than the same direction at 200 m (finite, fusable).
        double uf[2], vf[2];
        ProjectHeadPoint(head, headPos, q[0], p[0], fov, 0, -17, 200.0, uf[0], vf[0]);
        ProjectHeadPoint(head, headPos, q[1], p[1], fov, 0, -17, 200.0, uf[1], vf[1]);
        const double dispNear = u[0] - u[1], dispFar = uf[0] - uf[1];
        const double tanPerU = 2 * std::tan(Rad(52.45));
        const double angle = (dispNear - dispFar) * tanPerU;   // vergence difference (rad, small angle) ~ ipd / distance along the ray
        Check(angle > 0.028 && angle < 0.037, "vergence ~ ipd / 2 m (tangent units, canted)", angle, ipd / 2.0);
    }
    // Viewport remap: anchor lands on the target, scale about it, scissor map consistent with the viewport.
    const Rect vp{0, 0, 2672, 2728};
    const Rect m = Remap(vp, 2672, 2728, 0.5, 0.88, 1520, 1680, 0.6);
    const double ax = m.x + (0.5 * 2672 - vp.x) / vp.w * m.w, ay = m.y + (0.88 * 2728 - vp.y) / vp.h * m.h;
    Check(std::fabs(ax - 1520) < 1e-9 && std::fabs(ay - 1680) < 1e-9, "anchor -> target", ax, ay);
    Check(std::fabs(m.w - 0.6 * 2672) < 1e-9, "scale");
    Check(std::fabs(MapX(0, 2672, 0.5, 1520, 0.6) - m.x) < 1e-9 && std::fabs(MapY(2728, 2728, 0.88, 1680, 0.6) - (m.y + m.h)) < 1e-9, "scissor = viewport map");
    std::printf("%s\n", failures ? "hud_place FAILED" : "hud_place OK");
    return failures ? 1 : 0;
}
