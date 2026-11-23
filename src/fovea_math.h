// Pure helpers for foveated shading (docs/FOVEATED.md, host-tested in tests/fovea_smoke.cpp).
// Method reference: Borderlands 3 VR src/foveation_math.h and Tiny Tina VR src/gfx/fovea_math.h
// (rate map of 16x16 tiles, palette 0 = full rate, 1 = 2x2, 2 = 4x4). Rapture differences:
// rings are measured as true angles from the centre direction (our eye pixels are not square:
// 2560x1440 over a near-square FOV), and the part of each eye outside the lens FOV (the D021
// symmetric-cover waste) is always 4x4.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace fovea {
// Tangents of an eye frustum: l < 0 < r, d < 0 < u (OpenXR angles -> tan).
struct Tangents { float l{}, r{}, u{}, d{}; };

inline bool ValidTangents(const Tangents& t)
{
    return std::isfinite(t.l + t.r + t.u + t.d) && t.r - t.l > 0.05f && t.u - t.d > 0.05f && t.r - t.l < 20.f && t.u - t.d < 20.f;
}

// Gaze direction in view space (-Z forward, +X right, +Y up) -> tangent of the gaze centre.
// False for a direction that does not point forward enough or is not finite.
inline bool GazeTangent(const float d[3], float& cx, float& cy)
{
    if (!std::isfinite(d[0] + d[1] + d[2]) || d[2] > -0.2f) return false;
    cx = d[0] / -d[2];
    cy = d[1] / -d[2];
    return std::fabs(cx) < 4.f && std::fabs(cy) < 4.f;
}

// Palette index of one tile. (tx, ty): tangent of the tile centre; (cx, cy): tangent of the full-rate
// centre; lens: the runtime FOV of the eye (outside it: 2); inner/outer: ring radii in degrees.
inline std::uint8_t TileRate(float tx, float ty, float cx, float cy, const Tangents& lens, float innerDeg, float outerDeg)
{
    if (tx < lens.l || tx > lens.r || ty > lens.u || ty < lens.d) return 2;
    const float dot = tx * cx + ty * cy + 1.f;
    const float len = std::sqrt((tx * tx + ty * ty + 1.f) * (cx * cx + cy * cy + 1.f));
    float c = dot / len;
    c = c > 1.f ? 1.f : c < -1.f ? -1.f : c;
    const float deg = std::acos(c) * 57.2957795f;
    return deg <= innerDeg ? 0 : deg <= outerDeg ? 1 : 2;
}

// Fills tiles[th][tw] for an eye image of w x h pixels rendered with `rendered` tangents.
inline void BuildMap(std::uint8_t* tiles, std::uint32_t tw, std::uint32_t th, std::uint32_t w, std::uint32_t h,
                     const Tangents& rendered, const Tangents& lens, float cx, float cy, float innerDeg, float outerDeg)
{
    for (std::uint32_t y = 0; y < th; ++y)
        for (std::uint32_t x = 0; x < tw; ++x) {
            const float px = (static_cast<float>(x) * 16.f + 8.f) / static_cast<float>(w);
            const float py = (static_cast<float>(y) * 16.f + 8.f) / static_cast<float>(h);
            const float tx = rendered.l + (px > 1.f ? 1.f : px) * (rendered.r - rendered.l);
            const float ty = rendered.u - (py > 1.f ? 1.f : py) * (rendered.u - rendered.d);
            tiles[y * tw + x] = TileRate(tx, ty, cx, cy, lens, innerDeg, outerDeg);
        }
}

// E057: any number of rings. Palette index k (0..count-1) = inside edgeDeg[k], index count = beyond the last edge,
// index 15 = outside the lens (or outside the lens ellipse when lensCull > 0). rate[] / outsideRate are
// NV_PIXEL_SHADING_RATE values: 0 cull (no shading), 5 1x1, 6 1x2, 7 2x1, 8 2x2, 9 2x4, 10 4x2, 11 4x4.
struct Zones {
    int count{2};
    float edgeDeg[7]{26, 42};
    std::uint8_t rate[8]{5, 8, 11};
    std::uint8_t outsideRate{11};
    float lensCull{};   // > 0: tiles outside the ellipse (lens half-extents x lensCull) use outsideRate; 0 = rectangle only
};
constexpr std::uint8_t kOutsideIndex = 15;

inline int RateFromName(const char* s, std::size_t n)
{
    static const struct { const char* name; int rate; } names[] = {{"cull", 0}, {"1x1", 5}, {"1x2", 6}, {"2x1", 7}, {"2x2", 8},
                                                                    {"2x4", 9}, {"4x2", 10}, {"4x4", 11}};
    for (const auto& e : names) if (std::strlen(e.name) == n && !std::strncmp(e.name, s, n)) return e.rate;
    return -1;
}

// "18:1x1,26:1x2,34:2x2,42:2x4,*:4x4[,lens:100,out:cull]": ascending edges in degrees, '*' = beyond the last edge (required, last).
// False (zones unchanged) on any malformed entry.
inline bool ParseZones(const char* text, Zones& out)
{
    Zones z = out;
    z.count = 0;
    bool star = false;
    const char* p = text;
    while (*p) {
        while (*p == ' ' || *p == ',') ++p;
        if (!*p) break;
        const char* colon = std::strchr(p, ':');
        if (!colon) return false;
        const char* end = colon + 1;
        while (*end && *end != ',' && *end != ' ') ++end;
        if (!std::strncmp(p, "lens:", 5) || !std::strncmp(p, "out:", 4)) {   // optional: lens ellipse (percent), outside rate
            if (*p == 'l') { const int pct = std::atoi(colon + 1); if (pct && (pct < 80 || pct > 200)) return false; z.lensCull = pct / 100.f; }
            else { const int r = RateFromName(colon + 1, static_cast<std::size_t>(end - colon - 1)); if (r < 0) return false; z.outsideRate = static_cast<std::uint8_t>(r); }
            p = end;
            continue;
        }
        const int rate = RateFromName(colon + 1, static_cast<std::size_t>(end - colon - 1));
        if (rate < 0 || star) return false;   // nothing but lens:/out: after '*'
        if (*p == '*') { star = true; z.rate[z.count] = static_cast<std::uint8_t>(rate); }
        else {
            if (z.count >= 7) return false;
            char* stop{};
            const float deg = std::strtof(p, &stop);
            if (stop != colon || !(deg > 0.f && deg < 90.f) || (z.count && deg <= z.edgeDeg[z.count - 1])) return false;
            z.edgeDeg[z.count] = deg;
            z.rate[z.count] = static_cast<std::uint8_t>(rate);
            ++z.count;
        }
        p = end;
    }
    if (!star || !z.count) return false;
    out = z;
    return true;
}

inline std::uint8_t ZoneIndex(float tx, float ty, float cx, float cy, const Tangents& lens, const Zones& z)
{
    if (tx < lens.l || tx > lens.r || ty > lens.u || ty < lens.d) return kOutsideIndex;
    if (z.lensCull > 0.f) {
        const float mx = (lens.l + lens.r) * 0.5f, my = (lens.u + lens.d) * 0.5f;
        const float hx = (lens.r - lens.l) * 0.5f * z.lensCull, hy = (lens.u - lens.d) * 0.5f * z.lensCull;
        const float ex = (tx - mx) / hx, ey = (ty - my) / hy;
        if (ex * ex + ey * ey > 1.f) return kOutsideIndex;
    }
    const float dot = tx * cx + ty * cy + 1.f;
    const float len = std::sqrt((tx * tx + ty * ty + 1.f) * (cx * cx + cy * cy + 1.f));
    float c = dot / len;
    c = c > 1.f ? 1.f : c < -1.f ? -1.f : c;
    const float deg = std::acos(c) * 57.2957795f;
    for (int k = 0; k < z.count; ++k) if (deg <= z.edgeDeg[k]) return static_cast<std::uint8_t>(k);
    return static_cast<std::uint8_t>(z.count);
}

inline void BuildMapZones(std::uint8_t* tiles, std::uint32_t tw, std::uint32_t th, std::uint32_t w, std::uint32_t h,
                          const Tangents& rendered, const Tangents& lens, float cx, float cy, const Zones& z)
{
    for (std::uint32_t y = 0; y < th; ++y)
        for (std::uint32_t x = 0; x < tw; ++x) {
            const float px = (static_cast<float>(x) * 16.f + 8.f) / static_cast<float>(w);
            const float py = (static_cast<float>(y) * 16.f + 8.f) / static_cast<float>(h);
            const float tx = rendered.l + (px > 1.f ? 1.f : px) * (rendered.r - rendered.l);
            const float ty = rendered.u - (py > 1.f ? 1.f : py) * (rendered.u - rendered.d);
            tiles[y * tw + x] = ZoneIndex(tx, ty, cx, cy, lens, z);
        }
}

// E061: mask-shaped cull. `loop` = the runtime's visibility-mask line loop (XR_KHR_visibility_mask: boundary of the
// area seen through the lens), moved into the rendered eye frame (tangents x right, y up). A tile is culled
// (kMaskIndex) only when its centre lies outside the loop AND farther from every loop edge than the tile's
// half-diagonal plus `marginPx` pixels, so no tile touching the visible area is ever culled. Returns culled tiles.
constexpr std::uint8_t kMaskIndex = 14;
inline bool PointInLoop(float px, float py, const float* xy, int n)
{
    bool inside = false;
    for (int i = 0, j = n - 1; i < n; j = i++) {
        const float xi = xy[2 * i], yi = xy[2 * i + 1], xj = xy[2 * j], yj = xy[2 * j + 1];
        if ((yi > py) != (yj > py) && px < xi + (py - yi) * (xj - xi) / (yj - yi)) inside = !inside;
    }
    return inside;
}
inline float DistanceToLoop(float px, float py, const float* xy, int n, float sx, float sy)
{
    // distance in pixels (tangent deltas scaled by sx/sy pixels per tangent unit)
    float best = 1e30f;
    for (int i = 0, j = n - 1; i < n; j = i++) {
        const float ax = xy[2 * j] * sx, ay = xy[2 * j + 1] * sy, bx = xy[2 * i] * sx, by = xy[2 * i + 1] * sy;
        const float qx = px * sx, qy = py * sy;
        const float dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy;
        float t = l2 > 0 ? ((qx - ax) * dx + (qy - ay) * dy) / l2 : 0.f;
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        const float ex = ax + t * dx - qx, ey = ay + t * dy - qy;
        const float d = std::sqrt(ex * ex + ey * ey);
        if (d < best) best = d;
    }
    return best;
}
inline std::uint32_t ApplyMaskCull(std::uint8_t* tiles, std::uint32_t tw, std::uint32_t th, std::uint32_t w, std::uint32_t h,
                                   const Tangents& rendered, const float* loop, int n, float marginPx)
{
    if (!loop || n < 3 || !w || !h) return 0;
    const float sx = static_cast<float>(w) / (rendered.r - rendered.l), sy = static_cast<float>(h) / (rendered.u - rendered.d);
    const float halfDiag = 8.f * 1.41421356f + marginPx;
    std::uint32_t culled = 0;
    for (std::uint32_t y = 0; y < th; ++y)
        for (std::uint32_t x = 0; x < tw; ++x) {
            const float cxp = static_cast<float>(x) * 16.f + 8.f, cyp = static_cast<float>(y) * 16.f + 8.f;
            const float tx = rendered.l + cxp / sx, ty = rendered.u - cyp / sy;
            if (PointInLoop(tx, ty, loop, n)) continue;
            if (DistanceToLoop(tx, ty, loop, n, sx, sy) <= halfDiag) continue;
            tiles[y * tw + x] = kMaskIndex;
            ++culled;
        }
    return culled;
}
// Direction (x, y, -1) of the runtime's view frame -> tangents of the rendered frame turned by yaw `c` (about +Y,
// + = to the right... as vr_camera's cant: rotation by -c about +Y) and pitch `cp` (about +X). False behind the eye.
inline bool ViewToCanted(float x, float y, float c, float cp, float& ox, float& oy)
{
    // inverse of R = Ry(-c) * Rx(cp): first Ry(+c), then Rx(-cp)
    float dx = x, dy = y, dz = -1.f;
    const float cs = std::cos(c), sn = std::sin(c);
    float rx = cs * dx + sn * dz, rz = -sn * dx + cs * dz;   // Ry(+c)
    dx = rx; dz = rz;
    const float cps = std::cos(-cp), cpn = std::sin(-cp);
    const float ry = cps * dy - cpn * dz; rz = cpn * dy + cps * dz;   // Rx(-cp)
    dy = ry; dz = rz;
    if (dz >= -1e-4f) return false;
    ox = dx / -dz; oy = dy / -dz;
    return true;
}

inline float RateShare(int rate)
{
    switch (rate) { case 0: return 0.f; case 5: return 1.f; case 6: case 7: return 0.5f; case 8: return 0.25f;
                    case 9: case 10: return 0.125f; case 11: return 0.0625f; default: return 1.f; }
}

// Palette for the viewport rates: entries 0..count = the zones, 15 = outside, the rest 4x4.
inline void ZonePalette(const Zones& z, int out[16])
{
    for (int i = 0; i < 16; ++i) out[i] = 11;
    for (int k = 0; k <= z.count; ++k) out[k] = z.rate[k];
    out[kOutsideIndex] = z.outsideRate;
    out[kMaskIndex] = 0;   // E061 mask cull: never shaded
}

inline float ShadedShareZones(const std::uint8_t* tiles, std::uint32_t count, const Zones& z)
{
    if (!count) return 0;
    int pal[16];
    ZonePalette(z, pal);
    double sum = 0;
    for (std::uint32_t i = 0; i < count; ++i) sum += RateShare(pal[tiles[i] & 15]);
    return static_cast<float>(sum / count);
}

// Share of full-rate shading work a map asks for (1x1 = 1, 2x2 = 1/4, 4x4 = 1/16). Diagnostic.
inline float ShadedShare(const std::uint8_t* tiles, std::uint32_t count)
{
    if (!count) return 0;
    double sum = 0;
    for (std::uint32_t i = 0; i < count; ++i) sum += tiles[i] == 0 ? 1.0 : tiles[i] == 1 ? 0.25 : 0.0625;
    return static_cast<float>(sum / count);
}

// A render target belongs to the eye scene when its size is the scene size (small slack for padding).
inline bool SceneSized(std::uint32_t w, std::uint32_t h, std::uint32_t sceneW, std::uint32_t sceneH)
{
    return sceneW && sceneH && w >= sceneW && w <= sceneW + 32 && h >= sceneH && h <= sceneH + 32;
}

// E073: angle (degrees) between two tangent directions (x, y, -1).
inline float TangentAngleDeg(float ax, float ay, float bx, float by)
{
    const double dot = static_cast<double>(ax) * bx + static_cast<double>(ay) * by + 1.0;
    const double cr = std::sqrt((ax * by - ay * bx) * static_cast<double>(ax * by - ay * bx) + (ax - bx) * static_cast<double>(ax - bx) + (ay - by) * static_cast<double>(ay - by));
    return static_cast<float>(std::atan2(cr, dot) * 57.29577951308232);   // atan2(|a x b|, a.b): exact at small angles too
}

// E073: saccade-aware gaze smoothing on unit view-space directions. A jump larger than saccadeDeg is taken at once
// (the zone must reach a new fixation without lag); smaller moves (fixation noise of the tracker, drift) are averaged
// exponentially with time constant tauMs. tauMs <= 0: no smoothing.
struct GazeFilter { bool have{}; float d[3]{0, 0, -1}; };
inline void FilterGaze(GazeFilter& f, const float raw[3], float dtMs, float saccadeDeg, float tauMs, float out[3])
{
    float r[3]{raw[0], raw[1], raw[2]};
    const float n = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
    if (!(n > 1e-6f)) { std::memcpy(out, f.d, sizeof f.d); return; }
    for (float& v : r) v /= n;
    float c = f.d[0] * r[0] + f.d[1] * r[1] + f.d[2] * r[2];
    c = c > 1.f ? 1.f : c < -1.f ? -1.f : c;
    const float deg = std::acos(c) * 57.2957795f;
    if (!f.have || tauMs <= 0.f || deg > saccadeDeg || dtMs <= 0.f || dtMs > 500.f) std::memcpy(f.d, r, sizeof r);
    else {
        const float a = 1.f - std::exp(-dtMs / tauMs);
        float m[3];
        for (int i = 0; i < 3; ++i) m[i] = f.d[i] + (r[i] - f.d[i]) * a;
        const float mn = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
        for (int i = 0; i < 3; ++i) f.d[i] = m[i] / mn;
    }
    f.have = true;
    std::memcpy(out, f.d, sizeof f.d);
}

// E073: ring edges under the perf guard: every edge x k, but the first (1x1) edge never below min(its own value,
// innerMinDeg); later edges stay at least 2 deg outside the previous one.
inline void GuardEdges(Zones& z, float k, float innerMinDeg)
{
    if (k == 1.0f) return;
    for (int i = 0; i < z.count; ++i) {
        float e = z.edgeDeg[i] * k;
        if (i == 0) { const float floor = z.edgeDeg[0] < innerMinDeg ? z.edgeDeg[0] : innerMinDeg; if (e < floor) e = floor; }
        else if (e < z.edgeDeg[i - 1] + 2.f) e = z.edgeDeg[i - 1] + 2.f;
        z.edgeDeg[i] = e;
    }
}

// Mode in effect: 0 off, 1 fixed, 2 eye tracked. Eye tracked without a fresh gaze runs the fixed pattern.
inline int EffectiveMode(int selected, bool gazeFresh)
{
    if (selected <= 0) return 0;
    if (selected >= 2) return gazeFresh ? 2 : 1;
    return 1;
}
}
