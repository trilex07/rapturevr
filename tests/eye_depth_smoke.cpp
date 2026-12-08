// L1 check of src/eye_depth.cpp (E074) on a WARP device: the camera motion-vector pass against the CPU reference and
// against hand-computed values (pure translation, pure rotation, sky), nearness, and restoration of the caller's
// compute state.
#include <Windows.h>
#include <d3d11.h>
#include <cmath>
#include <cstdio>
#include <vector>
#include "eye_depth.h"

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)

static eyedepth::Camera Cam(float yawDeg, float x, float y, float z, float t = 1.f)
{
    eyedepth::Camera c{};
    const float a = yawDeg * 3.14159265f / 180.f, ca = std::cos(a), sa = std::sin(a);
    // rotation about the world up axis (+y here); columns = eye x, y, z in world, rot[3*c + r]
    const float m[3][3] = {{ca, 0, sa}, {0, 1, 0}, {-sa, 0, ca}};   // m[row][col]
    for (int r = 0; r < 3; ++r) for (int k = 0; k < 3; ++k) c.rot[3 * k + r] = m[r][k];
    c.pos[0] = x; c.pos[1] = y; c.pos[2] = z;
    c.tan[0] = -t; c.tan[1] = t; c.tan[2] = t; c.tan[3] = -t;
    return c;
}

int main()
{
    ID3D11Device* device{}; ID3D11DeviceContext* context{};
    D3D_FEATURE_LEVEL level{};
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, &level, &context))) {
        std::printf("eye_depth: no WARP device; skipped\n"); return 0;
    }
    char tmp[MAX_PATH]{}; GetTempPathA(MAX_PATH, tmp);
    eyedepth::Configure(std::filesystem::path(tmp) / "eye_depth_smoke.log");
    const UINT W = 64, H = 48;
    const float zFar = 1000.f;
    std::vector<float> lin(W * H);
    for (UINT y = 0; y < H; ++y) for (UINT x = 0; x < W; ++x)
        lin[y * W + x] = y < 8 ? 1.0f : (2.0f + 0.05f * x + 0.1f * y) / zFar;   // top rows sky, else 2..8 m
    D3D11_TEXTURE2D_DESC d{};
    d.Width = W; d.Height = H; d.MipLevels = d.ArraySize = 1; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_DEFAULT;
    d.Format = DXGI_FORMAT_R32_TYPELESS; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;   // as the engine's typeless target
    D3D11_SUBRESOURCE_DATA init{lin.data(), W * 4, 0};
    ID3D11Texture2D* depth{}; CHECK(SUCCEEDED(device->CreateTexture2D(&d, &init, &depth)));
    ID3D11Texture2D* deps[2]{depth, depth};

    // caller compute state to verify restoration
    D3D11_BUFFER_DESC bd{}; bd.ByteWidth = 16; bd.Usage = D3D11_USAGE_DEFAULT; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    ID3D11Buffer* callerCb{}; CHECK(SUCCEEDED(device->CreateBuffer(&bd, nullptr, &callerCb)));
    context->CSSetConstantBuffers(0, 1, &callerCb);

    D3D11_TEXTURE2D_DESC sd{};
    auto readback = [&](ID3D11Texture2D* t, std::vector<float>& out, int comps, bool half) {
        t->GetDesc(&sd);
        D3D11_TEXTURE2D_DESC k = sd; k.Usage = D3D11_USAGE_STAGING; k.BindFlags = 0; k.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ID3D11Texture2D* st{}; device->CreateTexture2D(&k, nullptr, &st);
        context->CopyResource(st, t);
        D3D11_MAPPED_SUBRESOURCE m{}; context->Map(st, 0, D3D11_MAP_READ, 0, &m);
        out.assign(W * H * comps, 0.f);
        for (UINT y = 0; y < H; ++y) for (UINT x = 0; x < W; ++x) for (int c = 0; c < comps; ++c) {
            const unsigned char* row = static_cast<const unsigned char*>(m.pData) + y * m.RowPitch;
            if (half) {
                const unsigned short h = reinterpret_cast<const unsigned short*>(row)[x * comps + c];
                const int e = (h >> 10) & 31, f = h & 1023; const float sgn = (h & 0x8000) ? -1.f : 1.f;
                out[(y * W + x) * comps + c] = sgn * (e == 0 ? std::ldexp(static_cast<float>(f), -24) : std::ldexp(1.f + f / 1024.f, e - 15));
            } else out[(y * W + x) * comps + c] = reinterpret_cast<const float*>(row)[x * comps + c];
        }
        context->Unmap(st, 0); st->Release();
    };

    struct Case { const char* name; eyedepth::Camera cur, prev; };
    const Case cases[] = {
        {"translate x", Cam(0, 0.1f, 0, 0), Cam(0, 0, 0, 0)},
        {"translate z", Cam(0, 0, 0, -0.08f), Cam(0, 0, 0, 0)},
        {"yaw 3 deg", Cam(3, 0, 0, 0), Cam(0, 0, 0, 0)},
        {"walk + turn + canted", Cam(-9 + 2, 0.03f, 0.01f, -0.06f, 1.3f), Cam(-9, 0, 0, 0, 1.3f)},
    };
    for (const Case& c : cases) {
        const eyedepth::Camera cur[2]{c.cur, c.cur}, prev[2]{c.prev, c.prev};
        ID3D11Texture2D* mv[2]{}; ID3D11Texture2D* nr[2]{};
        CHECK(eyedepth::Build(context, deps, zFar, cur, prev, mv, nr));
        if (!mv[0]) continue;
        std::vector<float> m, n;
        readback(mv[0], m, 2, true);
        readback(nr[0], n, 1, false);
        float worst = 0;
        for (UINT y = 0; y < H; ++y) for (UINT x = 0; x < W; ++x) {
            float rx, ry, rn;
            eyedepth::ReferenceMotion(lin[y * W + x], zFar, c.cur, c.prev, W, H, static_cast<float>(x), static_cast<float>(y), rx, ry, rn);
            const float e = std::fabs(rx - m[(y * W + x) * 2]) + std::fabs(ry - m[(y * W + x) * 2 + 1]);
            worst = e > worst ? e : worst;
            CHECK(std::fabs(rn - n[y * W + x]) < 1e-5f);
        }
        std::printf("eye_depth: %-22s shader vs reference max |d| %.4f px; centre-row mv (%.3f, %.3f)\n", c.name, worst, m[(24 * W + 32) * 2], m[(24 * W + 32) * 2 + 1]);
        CHECK(worst < 0.05f);   // R16G16F rounding
    }
    {   // hand values: the camera moved +0.1 m right; a point at view depth z appears 0.1 m further right in the previous
        // frame: dtan = 0.1 / z, pixels = dtan / 2 * W (tangents -1..1). Sky: no translation -> 0.
        float rx, ry, rn;
        const UINT x = 32, y = 24; const float z = 2.0f + 0.05f * x + 0.1f * y;
        eyedepth::ReferenceMotion(z / zFar, zFar, Cam(0, 0.1f, 0, 0), Cam(0, 0, 0, 0), W, H, static_cast<float>(x), static_cast<float>(y), rx, ry, rn);
        CHECK(std::fabs(rx - 0.1f / z / 2.f * W) < 1e-3f); CHECK(std::fabs(ry) < 1e-4f);
        CHECK(std::fabs(rn - 0.05f / z) < 1e-6f);
        eyedepth::ReferenceMotion(1.0f, zFar, Cam(0, 0.1f, 0, 0), Cam(0, 0, 0, 0), W, H, 10.f, 2.f, rx, ry, rn);
        CHECK(std::fabs(rx) < 1e-4f && std::fabs(ry) < 1e-4f && rn == 0.f);
        // yaw +3 deg (turned left about +y): the centre pixel was 3 deg to the left... in the previous camera it lies at
        // tan(3 deg) to the left of centre -> negative x motion of tan(3)/2 * W px
        eyedepth::ReferenceMotion(1.0f, zFar, Cam(3, 0, 0, 0), Cam(0, 0, 0, 0), W, H, 31.5f, 23.5f, rx, ry, rn);
        CHECK(std::fabs(rx + std::tan(3.f * 3.14159265f / 180.f) / 2.f * W) < 1e-3f);
    }
    {   // foreign-device calls must be ignored cleanly without breaking the owner device
        ID3D11Device* otherDevice{}; ID3D11DeviceContext* otherContext{};
        D3D_FEATURE_LEVEL otherLevel{};
        if (SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &otherDevice, &otherLevel, &otherContext))) {
            ID3D11Texture2D* mv[2]{}; ID3D11Texture2D* nr[2]{};
            const eyedepth::Camera cur[2]{Cam(0, 0.1f, 0, 0), Cam(0, 0.1f, 0, 0)};
            const eyedepth::Camera prev[2]{Cam(0, 0, 0, 0), Cam(0, 0, 0, 0)};
            CHECK(!eyedepth::TakeFrame(otherContext, W, H));
            CHECK(!eyedepth::Build(otherContext, deps, zFar, cur, prev, mv, nr));
            CHECK(eyedepth::Build(context, deps, zFar, cur, prev, mv, nr));
            CHECK(mv[0] != nullptr && nr[0] != nullptr);
            otherContext->Release();
            otherDevice->Release();
        }
    }
    ID3D11Buffer* after{}; context->CSGetConstantBuffers(0, 1, &after);
    CHECK(after == callerCb);
    if (after) after->Release();
    callerCb->Release(); depth->Release(); context->Release(); device->Release();
    std::printf(failures ? "eye_depth: %d FAILED\n" : "eye_depth: ok\n", failures);
    return failures ? 1 : 0;
}
