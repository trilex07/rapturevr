// L1 test of xr_decoupled_device.h: cross-device shared fence + 3-slot stereo color/MV/depth ring.
#include <Windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <cstdint>
#include <cstdio>
#include "xr_decoupled_device.h"

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)

int main()
{
    Microsoft::WRL::ComPtr<ID3D11Device> dev;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx;
    D3D_FEATURE_LEVEL fl{};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &dev, &fl, &ctx);
    if (FAILED(hr) || !dev || !ctx) {
        std::printf("xr_decoupled_smoke: no hardware D3D11 device (0x%08lX); skipped\n", static_cast<unsigned long>(hr));
        return 0;
    }

    xrdecoupled::Device dec;
    if (!dec.Init(dev.Get())) {
        std::printf("xr_decoupled_smoke: Init skipped (driver lacks shared D3D11 fence support)\n");
        return 0;
    }
    CHECK(dec.EnsureRing(64, 48));
    CHECK(dec.EnsureMotionRing(64, 48));

    // Verify LRU round-robin across all 3 slots and preservation of motionTried.
    for (int expected = 0; expected < 3; ++expected) {
        const int s = dec.AcquireWriteSlot();
        CHECK(s == expected);
        dec.ring[s].motionTried = true;
        dec.ring[s].motionOk = true;
        const std::uint64_t fval = dec.SignalGameAndFlush();
        CHECK(fval != 0);
        dec.PublishSlot(s, fval);
        const int r = dec.PromoteReadySlot(0, 50);
        CHECK(r == expected);
        CHECK(dec.ring[r].motionTried);
        dec.FinishReadingSlot(r);
    }

    // EnsureMotionRing must preserve motionTried on fast path and refuse resize while a slot is being read.
    const int held = dec.AcquireWriteSlot();
    CHECK(held == 0);
    CHECK(dec.ring[held].motionTried);
    const std::uint64_t heldFence = dec.SignalGameAndFlush();
    dec.PublishSlot(held, heldFence);
    const int promotedHeld = dec.PromoteReadySlot(0, 50);
    CHECK(promotedHeld == held);
    CHECK(dec.EnsureMotionRing(64, 48));
    CHECK(dec.ring[held].motionTried);
    CHECK(!dec.EnsureMotionRing(128, 96));
    dec.FinishReadingSlot(promotedHeld);

    // 300-frame multi-device stress across color, MV, nearness shared textures and shared fence.
    D3D11_TEXTURE2D_DESC cd{};
    cd.Width = 64; cd.Height = 48; cd.MipLevels = 1; cd.ArraySize = 1;
    cd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; cd.SampleDesc.Count = 1;
    cd.Usage = D3D11_USAGE_DEFAULT; cd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> srcColor, dstColor;
    CHECK(SUCCEEDED(dev->CreateTexture2D(&cd, nullptr, &srcColor)));
    cd.Format = DXGI_FORMAT_R16G16_FLOAT;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> srcMv;
    CHECK(SUCCEEDED(dev->CreateTexture2D(&cd, nullptr, &srcMv)));
    cd.Format = DXGI_FORMAT_R32_FLOAT;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> srcNr;
    CHECK(SUCCEEDED(dev->CreateTexture2D(&cd, nullptr, &srcNr)));

    cd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    CHECK(SUCCEEDED(dec.xrDevice->CreateTexture2D(&cd, nullptr, &dstColor)));

    std::uint64_t lastSerial = dec.ring[promotedHeld].serial;
    for (int frame = 0; frame < 300; ++frame) {
        const int s = dec.AcquireWriteSlot();
        CHECK(s >= 0 && s < 3);
        if (s < 0) break;
        for (int e = 0; e < 2; ++e) {
            ctx->CopyResource(dec.ring[s].gameTex[e].Get(), srcColor.Get());
            ctx->CopyResource(dec.ring[s].gameMv[e].Get(), srcMv.Get());
            ctx->CopyResource(dec.ring[s].gameNr[e].Get(), srcNr.Get());
        }
        const std::uint64_t fval = dec.SignalGameAndFlush();
        CHECK(fval != 0);
        dec.PublishSlot(s, fval);
        const int r = dec.PromoteReadySlot(lastSerial, 100);
        CHECK(r == s);
        if (r < 0) break;
        lastSerial = dec.ring[r].serial;
        dec.xrContext->CopyResource(dstColor.Get(), dec.ring[r].xrTex[0].Get());
        dec.xrContext->Flush();
        dec.FinishReadingSlot(r);
    }

    std::uint64_t gDone{}, xDone{};
    HRESULT gHr{}, xHr{};
    dec.Diagnose(gDone, xDone, gHr, xHr);
    CHECK(gDone != UINT64_MAX);
    CHECK(xDone != UINT64_MAX);
    CHECK(SUCCEEDED(gHr));
    CHECK(SUCCEEDED(xHr));
    dec.Reset();

    std::printf(failures ? "xr_decoupled_smoke: %d FAILED\n" : "xr_decoupled_smoke: ok (300 frames)\n", failures);
    return failures ? 1 : 0;
}
