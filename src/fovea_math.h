// Pure helpers for foveated shading (docs/FOVEATED.md, host-tested in tests/fovea_smoke.cpp).
// Method reference: Borderlands 3 VR src/foveation_math.h and Tiny Tina VR src/gfx/fovea_math.h
// (rate map of 16x16 tiles, palette 0 = full rate, 1 = 2x2, 2 = 4x4). Rapture differences:
// rings are measured as true angles from the centre direction (our eye pixels are not square:
// 2560x1440 over a near-square FOV), and the part of each eye outside the lens FOV (the D021
// symmetric-cover waste) is always 4x4.
#pragma once
#include <cmath>
#include <cstdint>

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

// Mode in effect: 0 off, 1 fixed, 2 eye tracked. Eye tracked without a fresh gaze runs the fixed pattern.
inline int EffectiveMode(int selected, bool gazeFresh)
{
    if (selected <= 0) return 0;
    if (selected >= 2) return gazeFresh ? 2 : 1;
    return 1;
}
}
