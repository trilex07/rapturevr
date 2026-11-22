#pragma once
// E065: place the game's 2D HUD (Scaleform subtitles and other text drawn into the eye images at screen pixels) in
// the headset. The game lays it out for a flat screen: drawn at the same pixels in both canted eyes (E055, ±9°) it lands
// ~45° below the gaze (subtitles at ~88 % of the height, vertical half-tangent 1.329) and 18° apart between the eyes,
// so it cannot be read or fused. Each HUD draw gets a per-eye viewport (and scissor) that maps one anchor point of the
// game's canvas onto the projection of a head-locked point (pitch below the gaze, distance D) in that eye, with a
// uniform scale. Same scale in both eyes -> constant disparity -> the whole canvas fuses at ~D.
// Pure math, no D3D: tested offline (tests/hud_place_smoke.cpp).
#include <cmath>

namespace hudplace {

struct Quat { double x, y, z, w; };
struct Vec3 { double x, y, z; };
struct Fov { double left, right, up, down; };   // radians, OpenXR convention (left/down negative)

inline Vec3 Rotate(const Quat& q, const Vec3& v)
{
    // v' = q v q*
    const double tx = 2 * (q.y * v.z - q.z * v.y), ty = 2 * (q.z * v.x - q.x * v.z), tz = 2 * (q.x * v.y - q.y * v.x);
    return {v.x + q.w * tx + (q.y * tz - q.z * ty), v.y + q.w * ty + (q.z * tx - q.x * tz), v.z + q.w * tz + (q.x * ty - q.y * tx)};
}
inline Quat Conj(const Quat& q) { return {-q.x, -q.y, -q.z, q.w}; }

// Head frame from the two eye poses: midpoint, orientation = normalised sum (canted eyes are ±c about the head).
inline void HeadFrom(const Quat q[2], const Vec3 p[2], Quat& head, Vec3& pos)
{
    Quat b = q[1];
    if (q[0].x * b.x + q[0].y * b.y + q[0].z * b.z + q[0].w * b.w < 0) b = {-b.x, -b.y, -b.z, -b.w};
    Quat h{q[0].x + b.x, q[0].y + b.y, q[0].z + b.z, q[0].w + b.w};
    const double n = std::sqrt(h.x * h.x + h.y * h.y + h.z * h.z + h.w * h.w);
    head = n > 1e-9 ? Quat{h.x / n, h.y / n, h.z / n, h.w / n} : q[0];
    pos = {(p[0].x + p[1].x) / 2, (p[0].y + p[1].y) / 2, (p[0].z + p[1].z) / 2};
}

// Pixel (fractions 0..1 of the eye image, y down) where eye `eq/ep` with `fov` sees the head-locked point at
// `pitchDeg` below the head's forward axis (negative = down), `yawDeg` right, distance `dist` m. False if behind.
inline bool ProjectHeadPoint(const Quat& head, const Vec3& headPos, const Quat& eq, const Vec3& ep, const Fov& fov,
                             double yawDeg, double pitchDeg, double dist, double& u, double& v)
{
    const double pi = 3.14159265358979323846;
    const double ty = std::tan(yawDeg * pi / 180), tp = std::tan(pitchDeg * pi / 180);
    const double len = std::sqrt(ty * ty + tp * tp + 1);
    const Vec3 local{dist * ty / len, dist * tp / len, -dist / len};   // OpenXR: x right, y up, -z forward
    const Vec3 r = Rotate(head, local);
    const Vec3 world{headPos.x + r.x, headPos.y + r.y, headPos.z + r.z};
    const Vec3 d = Rotate(Conj(eq), {world.x - ep.x, world.y - ep.y, world.z - ep.z});
    if (d.z > -1e-6) return false;
    const double x = d.x / -d.z, y = d.y / -d.z;
    const double l = std::tan(fov.left), rr = std::tan(fov.right), up = std::tan(fov.up), dn = std::tan(fov.down);
    if (rr - l < 1e-9 || up - dn < 1e-9) return false;
    u = (x - l) / (rr - l);
    v = (up - y) / (up - dn);
    return true;
}

// Viewport remap: the game's viewport (x, y, w, h in pixels of a target w x h) is replaced so that the canvas point at
// fractions (ax, ay) of the target lands at pixel (tx, ty) and everything scales by s about it.
struct Rect { double x, y, w, h; };
inline Rect Remap(const Rect& vp, double targetW, double targetH, double ax, double ay, double tx, double ty, double s)
{
    return {tx + s * (vp.x - ax * targetW), ty + s * (vp.y - ay * targetH), s * vp.w, s * vp.h};
}
// The same affine map for a pixel coordinate (scissor edges).
inline double MapX(double px, double targetW, double ax, double tx, double s) { return tx + s * (px - ax * targetW); }
inline double MapY(double py, double targetH, double ay, double ty, double s) { return ty + s * (py - ay * targetH); }

}
