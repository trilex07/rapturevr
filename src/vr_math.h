// Phase 3: pose arithmetic between OpenXR and CryEngine. Header-only, no engine or
// runtime dependencies, unit-tested in tests/vr_math_smoke.cpp (L1).
//
// OpenXR:   +X right, +Y up,      -Z forward (metres).
// CryEngine: +X right, +Y forward, +Z up      (metres; world scale is a separate factor).
// CryEngine Matrix34 is row-major 3x4: columns 0..2 are the camera's right/forward/up
// axes in world space, column 3 is the position (CCamera convention, verified against
// KCD1VR's method; the Rapture layout itself is checked in the live process, E023).
#pragma once
#include <cmath>

namespace vrm {
struct V3 { float x{}, y{}, z{}; };
struct Q { float w{1}, x{}, y{}, z{}; };   // arithmetic order w,x,y,z (not a memory layout)

inline Q Normalize(Q q)
{
    const float n = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
    if (!(n > 1e-6f)) return {};
    return {q.w / n, q.x / n, q.y / n, q.z / n};
}
inline Q Mul(const Q& a, const Q& b)
{
    return {a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
            a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w};
}
inline Q Conj(const Q& q) { return {q.w, -q.x, -q.y, -q.z}; }
inline V3 Rotate(const Q& q, const V3& v)
{
    const Q r = Mul(Mul(q, Q{0, v.x, v.y, v.z}), Conj(q));
    return {r.x, r.y, r.z};
}
// Change of basis OpenXR -> Cry: a +90 degree rotation about X maps -Z(fwd) to +Y and +Y(up) to +Z.
inline Q XrToCry(const Q& xr)
{
    constexpr float h = 0.70710678118654752f;
    const Q basis{h, h, 0, 0};
    return Normalize(Mul(Mul(basis, xr), Conj(basis)));
}
inline V3 XrToCry(const V3& p) { return {p.x, -p.z, p.y}; }

// Yaw about Cry +Z of a rotation (heading of its forward axis +Y projected on the ground).
inline float YawOf(const Q& q)
{
    const V3 f = Rotate(q, {0, 1, 0});
    return std::atan2(-f.x, f.y);
}
inline Q YawQ(float yaw) { return {std::cos(yaw * 0.5f), 0, 0, std::sin(yaw * 0.5f)}; }
// Pitch of the forward axis above the ground plane (positive = looking up).
inline float PitchOf(const Q& q)
{
    const V3 f = Rotate(q, {0, 1, 0});
    return std::asin(f.z > 1.f ? 1.f : f.z < -1.f ? -1.f : f.z);
}
// Yaw about +Z, then pitch about the camera's right axis; no roll.
inline Q YawPitchQ(float yaw, float pitch)
{
    const Q p{std::cos(pitch * 0.5f), std::sin(pitch * 0.5f), 0, 0};
    return Normalize(Mul(YawQ(yaw), p));
}
inline float WrapPi(float a)
{
    constexpr float pi = 3.14159265358979f;
    a = std::fmod(a + pi, 2 * pi);
    if (a < 0) a += 2 * pi;
    return a - pi;
}

// E039: the game's view-angle Ang3 (pitch, roll, yaw; radians, E032). The stored yaw is not kept in (-180, 180]:
// -209.57 deg in e32-hmd1, -183.75 deg after ~800 deg of stick turning in e38-aim4 (so the game wraps it loosely,
// not unbounded). Compare modulo 360; bound the raw yaw at 100 rad as a sanity limit: e37-aim1 accepted a stale
// object of the player class holding yaw 1497 rad (85768 deg, 0.97 deg from the camera modulo 360) and froze once
// it was written every frame.
inline bool PlausibleViewAngles(const float x[3])
{
    return std::isfinite(x[0]) && std::isfinite(x[1]) && std::isfinite(x[2]) && std::fabs(x[1]) < 0.02f && std::fabs(x[0]) < 1.6f &&
        std::fabs(x[2]) < 100.f;
}
// Differences in degrees between stored view angles and a camera's pitch/yaw (radians); the yaw modulo 360.
// The wrap is done in double: a float sum of a large unwrapped yaw loses the fraction.
inline void ViewAnglesDelta(const float x[3], float camPitch, float camYaw, float& dyDeg, float& dpDeg)
{
    constexpr double twoPi = 6.283185307179586;
    double d = std::fmod(static_cast<double>(x[2]) - camYaw, twoPi);
    if (d > twoPi / 2) d -= twoPi;
    if (d < -twoPi / 2) d += twoPi;
    dyDeg = static_cast<float>(std::fabs(d) * 57.29577951308232);
    dpDeg = std::fabs(x[0] - camPitch) * 57.29578f;
}

// Rotation <-> Matrix34 columns (right, forward, up).
inline void ToMatrix(const Q& q, const V3& pos, float m[12])
{
    const V3 r = Rotate(q, {1, 0, 0}), f = Rotate(q, {0, 1, 0}), u = Rotate(q, {0, 0, 1});
    m[0] = r.x; m[1] = f.x; m[2] = u.x; m[3] = pos.x;
    m[4] = r.y; m[5] = f.y; m[6] = u.y; m[7] = pos.y;
    m[8] = r.z; m[9] = f.z; m[10] = u.z; m[11] = pos.z;
}
inline Q FromMatrix(const float m[12])
{
    // Standard rotation-matrix to quaternion on the 3x3 part.
    const float m00 = m[0], m01 = m[1], m02 = m[2], m10 = m[4], m11 = m[5], m12 = m[6], m20 = m[8], m21 = m[9], m22 = m[10];
    const float t = m00 + m11 + m22;
    Q q;
    if (t > 0) {
        const float s = std::sqrt(t + 1.0f) * 2;
        q = {0.25f * s, (m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s};
    } else if (m00 > m11 && m00 > m22) {
        const float s = std::sqrt(1.0f + m00 - m11 - m22) * 2;
        q = {(m21 - m12) / s, 0.25f * s, (m01 + m10) / s, (m02 + m20) / s};
    } else if (m11 > m22) {
        const float s = std::sqrt(1.0f + m11 - m00 - m22) * 2;
        q = {(m02 - m20) / s, (m01 + m10) / s, 0.25f * s, (m12 + m21) / s};
    } else {
        const float s = std::sqrt(1.0f + m22 - m00 - m11) * 2;
        q = {(m10 - m01) / s, (m02 + m20) / s, (m12 + m21) / s, 0.25f * s};
    }
    return Normalize(q);
}

// One eye's world camera from the game's centre camera.
//  body:   game camera rotation with pitch/roll removed (yaw only) — mouse/stick turning stays.
//  headXr: OpenXR head (view-centre) orientation relative to the recentre origin.
//  eyeOffXr: this eye's position relative to the head centre, in head-local OpenXR axes (metres).
//  headPosXr: head position relative to the recentre origin in recentre-local OpenXR axes (6DoF; zero when off).
struct EyeOut { Q rot; V3 pos; };
inline EyeOut EyeCamera(const Q& body, const V3& gamePos, const Q& headXr, const V3& eyeOffXr,
                        const V3& headPosXr, float worldScale)
{
    const Q head = XrToCry(headXr);
    const Q rot = Normalize(Mul(body, head));
    V3 off = XrToCry(eyeOffXr);
    off = {off.x * worldScale, off.y * worldScale, off.z * worldScale};
    const V3 eyeWorld = Rotate(rot, off);
    V3 hp = XrToCry(headPosXr);
    hp = Rotate(body, {hp.x * worldScale, hp.y * worldScale, hp.z * worldScale});
    return {rot, {gamePos.x + hp.x + eyeWorld.x, gamePos.y + hp.y + eyeWorld.y, gamePos.z + hp.z + eyeWorld.z}};
}

// VrAimMode (vr_aim.cpp): the game's view is written to body yaw + target each frame. Whatever the
// game added since our last write (its own stick turning, scripted turns) is turning of the body.
struct AimFrame { float bodyYaw; float writeYaw; float writePitch; };
inline AimFrame AimStep(float bodyYaw, float gameYaw, bool haveLastWrite, float lastWriteYaw,
                        const Q& targetRelBody, float pitchLimit)
{
    if (haveLastWrite) bodyYaw = WrapPi(bodyYaw + WrapPi(gameYaw - lastWriteYaw));
    else bodyYaw = gameYaw;
    float pitch = PitchOf(targetRelBody);
    if (pitch > pitchLimit) pitch = pitchLimit;
    if (pitch < -pitchLimit) pitch = -pitchLimit;
    return {bodyYaw, WrapPi(bodyYaw + YawOf(targetRelBody)), pitch};
}

// E072 head walk without a memory write: the game walks along its own camera (= the eye body yaw in mode 0), so a
// stick vector rotated by the head's yaw relative to that body walks where the head looks. yaw: Cry yaw, + = left.
// XInput axes: lx + = right, ly + = forward. Length kept; components clamped to the axis range.
inline void RotateStick(short lx, short ly, float yaw, short* ox, short* oy)
{
    const float c = std::cos(yaw), s = std::sin(yaw);
    const float x = lx * c - ly * s, y = lx * s + ly * c;
    const auto clamp = [](float v) { return static_cast<short>(v > 32767.f ? 32767 : v < -32767.f ? -32767 : std::lround(v)); };
    *ox = clamp(x);
    *oy = clamp(y);
}

// Symmetric fallback: the smallest symmetric frustum containing an asymmetric XR fov.
struct Fov { float left{}, right{}, up{}, down{}; };   // radians, OpenXR signs (left/down negative)
inline Fov SymmetricCover(const Fov& f)
{
    const float h = std::fmax(std::fabs(f.left), std::fabs(f.right));
    const float v = std::fmax(std::fabs(f.up), std::fabs(f.down));
    return {-h, h, v, -v};
}
}
