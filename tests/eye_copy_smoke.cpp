#include "gpu_eye_copy.h"
#include <wrl/client.h>
#include <cstdio>

using Microsoft::WRL::ComPtr;
int main()
{
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
        &device, nullptr, &context))) return 1;
    auto texture = [&](UINT width, UINT colour, DXGI_FORMAT format=DXGI_FORMAT_R8G8B8A8_UNORM) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = width; d.Height = 2; d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
        d.Format = format;
        d.BindFlags = D3D11_BIND_RENDER_TARGET;
        const UINT pixels[]{colour, colour, colour, colour};
        D3D11_SUBRESOURCE_DATA data{pixels, width * 4, 0};
        ComPtr<ID3D11Texture2D> result;
        if (FAILED(device->CreateTexture2D(&d, &data, &result))) result.Reset();
        return result;
    };
    auto left = texture(2, 0xff0000ff), right = texture(2, 0xffff0000);
    auto outLeft = texture(2, 0xff00ff00), outRight = texture(2, 0xff00ff00);
    auto badRight = texture(1, 0xff00ff00);
    if (!left || !right || !outLeft || !outRight || !badRight) return 1;
    auto pixel = [&](ID3D11Texture2D* input) {
        D3D11_TEXTURE2D_DESC d{}; input->GetDesc(&d);
        d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> readback;
        if (FAILED(device->CreateTexture2D(&d, nullptr, &readback))) return UINT{0};
        context->CopyResource(readback.Get(), input);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(readback.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return UINT{0};
        const UINT result = *static_cast<UINT*>(mapped.pData);
        context->Unmap(readback.Get(), 0);
        return result;
    };
    const std::array sources{left.Get(), right.Get()};
    if (gfx::CopyStereoPair(context.Get(), sources, {outLeft.Get(), badRight.Get()}) != gfx::EyeCopyResult::DifferentLayout ||
        pixel(outLeft.Get()) != 0xff00ff00) { puts("Rejected pair partially copied"); return 1; }
    // E057: validate-only (the FXAA pass writes the destinations): accepted, nothing copied.
    if (gfx::CopyStereoPair(context.Get(), sources, {outLeft.Get(), outRight.Get()}, false) != gfx::EyeCopyResult::Copied ||
        pixel(outLeft.Get()) != 0xff00ff00) { puts("Validate-only pair copied"); return 1; }
    if (gfx::CopyStereoPair(context.Get(), {left.Get(), left.Get()}, {outLeft.Get(), outRight.Get()}) !=
        gfx::EyeCopyResult::AliasedPair) return 1;
    ComPtr<ID3D11RenderTargetView> bound;
    if (FAILED(device->CreateRenderTargetView(badRight.Get(), nullptr, &bound))) return 1;
    ID3D11RenderTargetView* raw = bound.Get();
    context->OMSetRenderTargets(1, &raw, nullptr);
    if (gfx::CopyStereoPair(context.Get(), sources, {outLeft.Get(), outRight.Get()}) != gfx::EyeCopyResult::Copied) return 1;
    ComPtr<ID3D11RenderTargetView> after;
    context->OMGetRenderTargets(1, &after, nullptr);
    if (after.Get() != bound.Get() || pixel(outLeft.Get()) != 0xff0000ff || pixel(outRight.Get()) != 0xffff0000) return 1;
    auto srgbLeft=texture(2,0,DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
    auto srgbRight=texture(2,0,DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
    if (!srgbLeft || !srgbRight || gfx::CopyStereoPair(context.Get(),sources,{srgbLeft.Get(),srgbRight.Get()}) !=
        gfx::EyeCopyResult::Copied || pixel(srgbLeft.Get())!=0xff0000ff || pixel(srgbRight.Get())!=0xffff0000) return 1;
    ComPtr<ID3D11Device> other;
    ComPtr<ID3D11DeviceContext> otherContext;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
        &other, nullptr, &otherContext))) return 1;
    if (gfx::CopyStereoPair(otherContext.Get(), sources, {outLeft.Get(), outRight.Get()}) != gfx::EyeCopyResult::DifferentDevice) return 1;
    puts("Stereo GPU copy: correct eyes, atomic validation, unchanged target state, foreign-device refusal");
    return 0;
}
