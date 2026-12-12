#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace gaze_dlaa {
struct Point { float u = .5f, v = .5f; };
struct Window {
    uint32_t x{}, y{}, w{}, h{};
    float dx{}, dy{};
    bool reset{};
};

// Area is a percentage of one eye, independent of the VRS ring radius.
// Round down to four pixels. Keep the same dimensions while moving gaze.
inline Window Place(uint32_t w, uint32_t h, Point p, Window previous, bool reset, int area = 42) noexcept {
    const double scale = std::sqrt(std::clamp(area, 20, 60) * .01);
    const auto extent = [scale](uint32_t size) { return static_cast<uint32_t>(size * scale) & ~3u; };
    const auto origin = [](float uv, uint32_t size, uint32_t span) {
        const float u = std::isfinite(uv) ? std::clamp(uv, 0.f, 1.f) : .5f;
        return static_cast<uint32_t>(std::clamp(std::round(u * size - .5f * span), 0.f,
                                                static_cast<float>(size - span)));
    };
    Window r{};
    r.w = extent(w);
    r.h = extent(h);
    r.x = origin(p.u, w, r.w);
    r.y = origin(p.v, h, r.h);
    // Previous minus current in window coordinates adds current minus previous origin.
    const float dx = static_cast<float>(r.x) - previous.x;
    const float dy = static_cast<float>(r.y) - previous.y;
    r.reset = reset || previous.w != r.w || previous.h != r.h ||
              std::abs(dx) > r.w * .25f || std::abs(dy) > r.h * .25f;
    if (!r.reset) { r.dx = dx; r.dy = dy; }
    return r;
}

struct Constants {
    uint32_t w, h, src_x, src_y;
    uint32_t x, y, rw, rh;
    uint32_t focus_x, dst_x;
    float jitter_x, jitter_y;
};
static_assert(sizeof(Constants) == 48);

// Eye-local input and output bounds. Reconstruct the periphery from the source,
// using a small contrast-dependent filter. Only the transition reads both paths.
inline constexpr char kComposite[] = R"hlsl(
cbuffer Params : register(b0) {
    uint2 size, src;
    uint2 origin, extent;
    uint focusX, dstX;
    float2 jitter;
};
Texture2D<float4> scene : register(t0);
Texture2D<float4> focus : register(t1);
RWTexture2D<float4> outputTex : register(u0);
SamplerState linearClamp : register(s0);
float4 peripheral(float2 p, float2 inv) {
    p = clamp(p, .5, float2(size) - .5);
    return scene.SampleLevel(linearClamp, (src + p) * inv, 0);
}
[numthreads(8,8,1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= size)) return;
    uint2 dst = uint2(dstX, 0) + id.xy;
    int2 q = int2(id.xy) - int2(origin);
    float4 center = 0;
    float weight = 0;
    if (all(q >= 0) && all(q < int2(extent))) {
        center = focus.Load(int3(q + int2(focusX, 0), 0));
        // No visible seam at a window edge that coincides with the eye boundary.
        float2 pad = max(8., float2(extent) * .09);
        float2 lo = (q + .5) / pad;
        float2 hi = (int2(extent) - q - .5) / pad;
        lo = float2(origin.x ? lo.x : 1, origin.y ? lo.y : 1);
        hi = float2(origin.x + extent.x < size.x ? hi.x : 1, origin.y + extent.y < size.y ? hi.y : 1);
        float2 d = min(lo, hi);
        weight = smoothstep(0., 1., min(d.x, d.y));
        if (weight >= 1.) { outputTex[dst] = center; return; }
    }
    uint sw, sh;
    scene.GetDimensions(sw, sh);
    float2 inv = 1. / float2(sw, sh);
    float2 p = id.xy + .5 + jitter;
    float4 c = peripheral(p, inv);
    float3 avg = (peripheral(p + float2(-.65, 0), inv).rgb + peripheral(p + float2(.65, 0), inv).rgb +
                  peripheral(p + float2(0, -.65), inv).rgb + peripheral(p + float2(0, .65), inv).rgb) * .25;
    float contrast = dot(abs(avg - c.rgb), float3(.299, .587, .114));
    c.rgb = lerp(c.rgb, avg, .65 * smoothstep(.015, .12, contrast));
    outputTex[dst] = lerp(c, center, weight);
}
)hlsl";
}  // namespace gaze_dlaa
