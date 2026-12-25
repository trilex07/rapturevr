// L1 check of src/eye_aa.cpp (E052) on a WARP device: FXAA softens a hard diagonal edge, leaves flat areas byte-exact,
// writes a typeless destination through a UNORM view, and restores the caller's pipeline state.
#include <Windows.h>
#include <d3d11.h>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "eye_aa.h"

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)

int main(int, char** argv)
{
    ID3D11Device* device{}; ID3D11DeviceContext* context{};
    D3D_FEATURE_LEVEL level{};
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, &level, &context))) {
        std::printf("eye_aa: no WARP device; skipped\n"); return 0;
    }
    char tmp[MAX_PATH]{}; GetTempPathA(MAX_PATH, tmp);
    eyeaa::Configure(std::filesystem::path(tmp) / "eye_aa_smoke.log");
    const int W = 64, H = 64;
    std::vector<unsigned char> px(W * H * 4);
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {   // hard diagonal: white above, black below
        const unsigned char v = x > y ? 255 : 0;
        unsigned char* p = &px[(y * W + x) * 4]; p[0] = p[1] = p[2] = v; p[3] = 255;
    }
    D3D11_TEXTURE2D_DESC d{};
    d.Width = W; d.Height = H; d.MipLevels = d.ArraySize = 1; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_DEFAULT;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    D3D11_SUBRESOURCE_DATA init{px.data(), W * 4, 0};
    ID3D11Texture2D* src{}; CHECK(SUCCEEDED(device->CreateTexture2D(&d, &init, &src)));
    D3D11_TEXTURE2D_DESC dd = d; dd.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;   // like an sRGB-capable XR swapchain image
    ID3D11Texture2D* dst{}; CHECK(SUCCEEDED(device->CreateTexture2D(&dd, nullptr, &dst)));
    // A caller state to verify restoration.
    D3D11_VIEWPORT callerVp{1, 2, 3, 4, 0, 1};
    context->RSSetViewports(1, &callerVp);
    CHECK(eyeaa::Apply(context, src, dst));
    D3D11_VIEWPORT after{}; UINT n = 1; context->RSGetViewports(&n, &after);
    CHECK(n == 1 && after.TopLeftX == 1 && after.TopLeftY == 2 && after.Width == 3 && after.Height == 4);
    D3D11_TEXTURE2D_DESC sd = d; sd.Usage = D3D11_USAGE_STAGING; sd.BindFlags = 0; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ; sd.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
    ID3D11Texture2D* stage{}; CHECK(SUCCEEDED(device->CreateTexture2D(&sd, nullptr, &stage)));
    context->CopyResource(stage, dst);
    D3D11_MAPPED_SUBRESOURCE m{};
    CHECK(SUCCEEDED(context->Map(stage, 0, D3D11_MAP_READ, 0, &m)));
    auto at = [&](int x, int y) { return static_cast<const unsigned char*>(m.pData)[y * m.RowPitch + x * 4]; };
    CHECK(at(50, 10) == 255 && at(10, 50) == 0);            // flat areas unchanged
    int softened = 0;
    for (int i = 4; i < 60; ++i) { const int v = at(i + 1, i); if (v > 10 && v < 245) ++softened; }   // pixels on the edge
    std::printf("eye_aa: %d of 56 edge pixels softened\n", softened);
    CHECK(softened > 20);
    context->Unmap(stage, 0);
    // More destinations than the view caches hold: the one that empties them must still be written.
    std::vector<ID3D11Texture2D*> many(150);
    for (auto& t : many) CHECK(SUCCEEDED(device->CreateTexture2D(&dd, nullptr, &t)));
    int missed = 0;
    for (auto* t : many) {
        const bool applied = eyeaa::Apply(context, src, t);
        context->CopyResource(stage, t);
        if (!applied || FAILED(context->Map(stage, 0, D3D11_MAP_READ, 0, &m))) { ++missed; continue; }
        if (at(50, 10) != 255) ++missed;
        context->Unmap(stage, 0);
    }
    std::printf("eye_aa: %d of %zu destinations not written\n", missed, many.size());
    CHECK(missed == 0);
    for (auto* t : many) t->Release();
    stage->Release(); dst->Release(); src->Release(); context->Release(); device->Release();
    std::printf(failures ? "eye_aa: %d failure(s)\n" : "eye_aa: ok\n", failures);
    (void)argv;
    return failures ? 1 : 0;
}
