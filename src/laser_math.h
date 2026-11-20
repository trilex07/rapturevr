// Phase 6 (E031): laser pointer geometry, all in OpenXR coordinates (+X right, +Y up, -Z forward).
// Header-only, unit-tested in tests/laser_smoke.cpp (L1). A quad layer lies in the XY plane of its pose
// and faces +Z; (u, v) are 0..1 from the quad's top-left corner, matching the image's pixel rows.
#pragma once
#include "vr_math.h"

namespace laser {
using vrm::V3;
using vrm::Q;
inline V3 Add(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 Sub(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 Scale(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 Cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline V3 Unit(V3 a)
{
    const float n = std::sqrt(Dot(a, a));
    return n > 1e-6f ? Scale(a, 1.f / n) : V3{};
}

struct Pose { Q q; V3 p; };
struct Hit { bool hit{}; float t{}; float u{}, v{}; V3 point; };

// Ray (origin, unit direction) against a quad of width w and height h. Only hits from the front side
// (the side +Z of the quad faces), within maxT metres, inside the quad (with an optional margin in uv).
inline Hit Intersect(V3 origin, V3 dir, const Pose& quad, float w, float h, float maxT = 20.f, float margin = 0.f)
{
    Hit out;
    const Q inv = vrm::Conj(quad.q);
    const V3 o = vrm::Rotate(inv, Sub(origin, quad.p)), d = vrm::Rotate(inv, dir);
    if (!(d.z < -1e-4f) || !(o.z > 0.f)) return out;
    const float t = -o.z / d.z;
    if (t > maxT) return out;
    const float x = o.x + d.x * t, y = o.y + d.y * t;
    const float u = x / w + 0.5f, v = 0.5f - y / h;
    if (u < -margin || u > 1.f + margin || v < -margin || v > 1.f + margin) return out;
    out.hit = true; out.t = t; out.u = u; out.v = v; out.point = Add(origin, Scale(dir, t));
    return out;
}

// Pose of a quad offset (dx right, dy up, dz towards the viewer) in another quad's frame.
inline Pose Offset(const Pose& base, float dx, float dy, float dz)
{
    return {base.q, Add(base.p, vrm::Rotate(base.q, {dx, dy, dz}))};
}

// Rotation whose columns are the given orthonormal axes (x, y, z).
inline Q FromAxes(V3 x, V3 y, V3 z)
{
    const float trace = x.x + y.y + z.z;
    Q q;
    if (trace > 0.f) {
        const float s = std::sqrt(trace + 1.f) * 2.f;
        q = {0.25f * s, (y.z - z.y) / s, (z.x - x.z) / s, (x.y - y.x) / s};
    } else if (x.x > y.y && x.x > z.z) {
        const float s = std::sqrt(1.f + x.x - y.y - z.z) * 2.f;
        q = {(y.z - z.y) / s, 0.25f * s, (y.x + x.y) / s, (z.x + x.z) / s};
    } else if (y.y > z.z) {
        const float s = std::sqrt(1.f + y.y - x.x - z.z) * 2.f;
        q = {(z.x - x.z) / s, (y.x + x.y) / s, 0.25f * s, (z.y + y.z) / s};
    } else {
        const float s = std::sqrt(1.f + z.z - x.x - y.y) * 2.f;
        q = {(x.y - y.x) / s, (z.x + x.z) / s, (z.y + y.z) / s, 0.25f * s};
    }
    return vrm::Normalize(q);
}

// Pose for a thin ray quad from `from` to `to`: its Y axis runs along the ray and its face turns
// towards `eye` (billboard about the ray axis), so the ray is visible whichever side the runtime draws.
inline bool RayQuad(V3 from, V3 to, V3 eye, Pose& out, float& length)
{
    const V3 along = Sub(to, from);
    length = std::sqrt(Dot(along, along));
    if (length < 1e-3f) return false;
    const V3 y = Scale(along, 1.f / length);
    const V3 mid = Scale(Add(from, to), 0.5f);
    V3 toEye = Sub(eye, mid);
    V3 z = Sub(toEye, Scale(y, Dot(toEye, y)));
    if (Dot(z, z) < 1e-8f) return false;
    z = Unit(z);
    const V3 x = Cross(y, z);
    out = {FromAxes(x, y, z), mid};
    return true;
}
}
