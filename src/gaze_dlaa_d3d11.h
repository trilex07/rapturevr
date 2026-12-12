#pragma once
#include "gaze_dlaa.h"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstring>

namespace gaze_dlaa {
using Microsoft::WRL::ComPtr;

inline constexpr char kMotion[] = R"hlsl(
cbuffer Params : register(b0) { uint2 origin, extent; float2 delta; float2 pad; };
Texture2D<float2> motion : register(t0);
RWTexture2D<float2> local : register(u0);
[numthreads(8,8,1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (all(id.xy < extent))
        local[id.xy] = motion.Load(int3(origin + id.xy, 0)) + delta;
}
)hlsl";

struct Pipeline11 {
    uint32_t width{}, height{}, focus_w{}, focus_h{};
    Window previous[2]{};
    ComPtr<ID3D11ComputeShader> motion, composite;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11Texture2D> local_mv[2], focus[2];
    ComPtr<ID3D11ShaderResourceView> focus_srv[2], color_srv[2], mv_srv[2];
    ComPtr<ID3D11UnorderedAccessView> local_uav[2], dst_uav[2];
    ID3D11Texture2D* last_color[2]{};
    ID3D11Texture2D* last_mv[2]{};

    bool Init(ID3D11Device* dev, uint32_t w, uint32_t h, Window r,
              const ComPtr<ID3D11Texture2D> (&outputs)[2]) noexcept {
        HMODULE mod = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!mod) return false;
        auto compile = reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(mod, "D3DCompile"));
        auto shader = [&](const char* text, ID3D11ComputeShader** out) {
            ComPtr<ID3DBlob> blob;
            return compile && SUCCEEDED(compile(text, std::strlen(text), nullptr, nullptr, nullptr,
                "main", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, nullptr)) &&
                SUCCEEDED(dev->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, out));
        };
        bool ok = shader(kMotion, &motion) && shader(kComposite, &composite);
        FreeLibrary(mod);
        D3D11_BUFFER_DESC cb{};
        cb.ByteWidth = sizeof(Constants);
        cb.Usage = D3D11_USAGE_DEFAULT;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
        if (!ok || FAILED(dev->CreateBuffer(&cb, nullptr, &constants)) ||
            FAILED(dev->CreateSamplerState(&sd, &sampler))) return false;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = r.w; td.Height = r.h;
        td.ArraySize = td.MipLevels = td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        for (int e = 0; e < 2; ++e) {
            td.Format = DXGI_FORMAT_R16G16_FLOAT;
            if (FAILED(dev->CreateTexture2D(&td, nullptr, &local_mv[e])) ||
                FAILED(dev->CreateUnorderedAccessView(local_mv[e].Get(), nullptr, &local_uav[e]))) return false;
            D3D11_TEXTURE2D_DESC dst{};
            outputs[e]->GetDesc(&dst);
            td.Format = dst.Format;
            if (FAILED(dev->CreateTexture2D(&td, nullptr, &focus[e])) ||
                FAILED(dev->CreateShaderResourceView(focus[e].Get(), nullptr, &focus_srv[e])) ||
                FAILED(dev->CreateUnorderedAccessView(outputs[e].Get(), nullptr, &dst_uav[e]))) return false;
        }
        width = w; height = h; focus_w = r.w; focus_h = r.h;
        return true;
    }

    bool Inputs(ID3D11Device* dev, int e, ID3D11Texture2D* color, ID3D11Texture2D* mv) noexcept {
        if (last_color[e] != color) {
            if (FAILED(dev->CreateShaderResourceView(color, nullptr, color_srv[e].ReleaseAndGetAddressOf()))) return false;
            last_color[e] = color;
        }
        if (last_mv[e] != mv) {
            if (FAILED(dev->CreateShaderResourceView(mv, nullptr, mv_srv[e].ReleaseAndGetAddressOf()))) return false;
            last_mv[e] = mv;
        }
        return true;
    }

    void Dispatch(ID3D11DeviceContext* ctx, int e, Window r, bool blend, float jx=0, float jy=0) noexcept {
        const Constants c{width, height, 0, 0, r.x, r.y, r.w, r.h, 0, 0, jx, jy};
        struct MotionParams { uint32_t x, y, w, h; float dx, dy, pad[6]; };
        const MotionParams m{r.x, r.y, r.w, r.h, r.dx, r.dy, {}};
        static_assert(sizeof(c) == sizeof(m));
        ctx->UpdateSubresource(constants.Get(), 0, nullptr, blend ? static_cast<const void*>(&c) : &m, 0, 0);
        ctx->CSSetConstantBuffers(0, 1, constants.GetAddressOf());
        ctx->CSSetShader(blend ? composite.Get() : motion.Get(), nullptr, 0);
        ctx->CSSetSamplers(0, 1, sampler.GetAddressOf());
        ID3D11ShaderResourceView* inputs[]{blend ? color_srv[e].Get() : mv_srv[e].Get(),
                                           blend ? focus_srv[e].Get() : nullptr};
        ctx->CSSetShaderResources(0, 2, inputs);
        ID3D11UnorderedAccessView* output = blend ? dst_uav[e].Get() : local_uav[e].Get();
        ctx->CSSetUnorderedAccessViews(0, 1, &output, nullptr);
        ctx->Dispatch(((blend ? width : r.w) + 7) / 8, ((blend ? height : r.h) + 7) / 8, 1);
        output = nullptr;
        inputs[0] = inputs[1] = nullptr;
        ctx->CSSetUnorderedAccessViews(0, 1, &output, nullptr);
        ctx->CSSetShaderResources(0, 2, inputs);
    }
};
}  // namespace gaze_dlaa
