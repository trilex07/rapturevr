// L1 check of the E063 temporal pass in src/eye_aa.cpp on a WARP device:
//  1. a static image (identity rotation) stays byte-identical to the first output across frames (no drift, no blur);
//  2. a vertical line that moves one pixel because the eye turned (known rotation) is reprojected: the output has the
//     line at the new column and no ghost at the old one;
//  3. a pixel that alternates between two values frame to frame (shimmer) is damped: its output swing is smaller than the
//     input swing.
#define NOMINMAX
#include <Windows.h>
#include <algorithm>
#include <cstdlib>
#include <d3d11.h>
#include <cmath>
#include <cstdio>
#include <vector>
#include "eye_aa.h"

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)

namespace {
const int W = 64, H = 64;
ID3D11Device* device{};
ID3D11DeviceContext* context{};

ID3D11Texture2D* Make(const std::vector<unsigned char>& px, DXGI_FORMAT f, bool init)
{
    D3D11_TEXTURE2D_DESC d{};
    d.Width = W; d.Height = H; d.MipLevels = d.ArraySize = 1; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_DEFAULT;
    d.Format = f; d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    D3D11_SUBRESOURCE_DATA data{px.data(), W * 4, 0};
    ID3D11Texture2D* t{};
    device->CreateTexture2D(&d, init ? &data : nullptr, &t);
    return t;
}
std::vector<unsigned char> Read(ID3D11Texture2D* t)
{
    D3D11_TEXTURE2D_DESC d{}; t->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* s{}; device->CreateTexture2D(&d, nullptr, &s);
    context->CopyResource(s, t);
    D3D11_MAPPED_SUBRESOURCE m{};
    std::vector<unsigned char> out(W * H * 4);
    if (SUCCEEDED(context->Map(s, 0, D3D11_MAP_READ, 0, &m))) {
        for (int y = 0; y < H; ++y) memcpy(&out[y * W * 4], static_cast<unsigned char*>(m.pData) + y * m.RowPitch, W * 4);
        context->Unmap(s, 0);
    }
    s->Release();
    return out;
}
std::vector<unsigned char> Line(int column, unsigned char bg)
{
    std::vector<unsigned char> px(W * H * 4);
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {
        unsigned char* p = &px[(y * W + x) * 4];
        p[0] = p[1] = p[2] = x == column ? 230 : bg; p[3] = 255;
    }
    return px;
}
eyeaa::TemporalView View(float yaw)
{
    eyeaa::TemporalView v;
    const float t = std::tan(0.5f);   // ~28.6 deg half-angle each way
    v.tan[0] = -t; v.tan[1] = t; v.tan[2] = t; v.tan[3] = -t;
    // OpenXR eye axes in world, turned by yaw about +Y: x = (cos, 0, -sin), y = (0, 1, 0), z = (sin, 0, cos).
    const float c = std::cos(yaw), s = std::sin(yaw);
    const float r[9] = {c, 0, -s, 0, 1, 0, s, 0, c};
    for (int i = 0; i < 9; ++i) v.rot[i] = r[i];
    return v;
}
}

int main()
{
    D3D_FEATURE_LEVEL level{};
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, &level, &context))) {
        std::printf("eye_taa: no WARP device; skipped\n"); return 0;
    }
    char tmp[MAX_PATH]{}; GetTempPathA(MAX_PATH, tmp);
    eyeaa::Configure(std::filesystem::path(tmp) / "eye_taa_smoke.log");
    eyeaa::TemporalOptions o; o.alpha = 0.12f; o.gamma = 1.25f; o.fxaa = false;
    eyeaa::ConfigureTemporal(o);
    ID3D11Texture2D* dst = Make(Line(0, 0), DXGI_FORMAT_R8G8B8A8_TYPELESS, false);

    // 1. static
    ID3D11Texture2D* a = Make(Line(20, 40), DXGI_FORMAT_R8G8B8A8_UNORM, true);
    CHECK(eyeaa::ApplyTemporal(context, a, dst, 0, View(0)));
    const auto first = Read(dst);
    for (int i = 0; i < 5; ++i) CHECK(eyeaa::ApplyTemporal(context, a, dst, 0, View(0)));
    const auto later = Read(dst);
    int diff = 0;
    for (size_t i = 0; i < first.size(); ++i) diff = std::max(diff, std::abs(first[i] - later[i]));
    for (size_t i = 0; i < first.size(); i += 4)
        if (diff > 1 && std::abs(first[i] - later[i]) == diff) { std::printf("  at x=%d y=%d %d -> %d\n", int(i / 4 % W), int(i / 4 / W), first[i], later[i]); break; }
    std::printf("eye_taa: static max byte change %d\n", diff);
    CHECK(diff <= 1);

    // 2. the eye turns so the line moves from column 20 to column 21: one pixel = 2t/W in tangent at the centre.
    eyeaa::ResetTemporal();
    for (int i = 0; i < 4; ++i) CHECK(eyeaa::ApplyTemporal(context, a, dst, 0, View(0)));
    const float px = 2 * std::tan(0.5f) / W;
    const float yaw = std::atan(px * (20.5f - W / 2.f)) - std::atan(px * (21.5f - W / 2.f));   // turn left a little
    ID3D11Texture2D* b = Make(Line(21, 40), DXGI_FORMAT_R8G8B8A8_UNORM, true);
    CHECK(eyeaa::ApplyTemporal(context, b, dst, 0, View(-yaw)));
    const auto moved = Read(dst);
    const int at21 = moved[(32 * W + 21) * 4], at20 = moved[(32 * W + 20) * 4];
    std::printf("eye_taa: after the turn column 21 = %d, column 20 = %d (background 40)\n", at21, at20);
    CHECK(at21 > 180 && at20 < 80);

    // 3. shimmer: one pixel alternates 40 / 200 every frame, the rest static.
    eyeaa::ResetTemporal();
    auto on = Line(-1, 40), off = Line(-1, 40);
    for (int y = 30; y < 34; ++y) for (int x = 30; x < 34; ++x) if ((x + y) % 2) { unsigned char* p = &on[(y * W + x) * 4]; p[0] = p[1] = p[2] = 200; }
    for (int y = 30; y < 34; ++y) for (int x = 30; x < 34; ++x) if ((x + y) % 2 == 0) { unsigned char* p = &off[(y * W + x) * 4]; p[0] = p[1] = p[2] = 200; }
    ID3D11Texture2D* s0 = Make(on, DXGI_FORMAT_R8G8B8A8_UNORM, true);
    ID3D11Texture2D* s1 = Make(off, DXGI_FORMAT_R8G8B8A8_UNORM, true);
    int lo = 255, hi = 0;
    for (int i = 0; i < 16; ++i) {
        CHECK(eyeaa::ApplyTemporal(context, i % 2 ? s1 : s0, dst, 0, View(0)));
        if (i >= 10) { const int v = Read(dst)[(31 * W + 32) * 4]; lo = std::min(lo, v); hi = std::max(hi, v); }
    }
    std::printf("eye_taa: shimmer swing %d (input 160)\n", hi - lo);
    CHECK(hi - lo < 80);

    // 4. sharpening pass (EyeTaaSharpen): a soft step gets steeper, but nothing leaves the neighbourhood range (no halo).
    o.sharpen = 0.8f; eyeaa::ConfigureTemporal(o); eyeaa::ResetTemporal();
    std::vector<unsigned char> ramp(W * H * 4);
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {
        unsigned char* p = &ramp[(y * W + x) * 4];
        p[0] = p[1] = p[2] = static_cast<unsigned char>(x < 30 ? 40 : x == 30 ? 60 : x == 31 ? 120 : x == 32 ? 180 : 200); p[3] = 255;
    }
    ID3D11Texture2D* r0 = Make(ramp, DXGI_FORMAT_R8G8B8A8_UNORM, true);
    for (int i = 0; i < 3; ++i) CHECK(eyeaa::ApplyTemporal(context, r0, dst, 0, View(0)));
    const auto sh = Read(dst);
    int mn = 255, mx = 0;
    for (int x = 0; x < W; ++x) { mn = std::min<int>(mn, sh[(32 * W + x) * 4]); mx = std::max<int>(mx, sh[(32 * W + x) * 4]); }
    const int before = ramp[(32 * W + 31) * 4] - ramp[(32 * W + 30) * 4], after = sh[(32 * W + 31) * 4] - sh[(32 * W + 30) * 4];
    std::printf("eye_taa: sharpen step %d -> %d, range %d..%d (input 40..200)\n", before, after, mn, mx);
    CHECK(after > before && mn >= 39 && mx <= 201);
    r0->Release();

    s0->Release(); s1->Release(); b->Release(); a->Release(); dst->Release(); context->Release(); device->Release();
    std::printf(failures ? "eye_taa: %d failure(s)\n" : "eye_taa: ok\n", failures);
    return failures ? 1 : 0;
}
