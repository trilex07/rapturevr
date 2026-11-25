// See video_wide.h.
#include "video_wide.h"
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <wrl/client.h>

namespace videowide {
namespace {
using Microsoft::WRL::ComPtr;

const char kShader[] = R"(
Texture2D texY : register(t0);
Texture2D texU : register(t1);
Texture2D texV : register(t2);
SamplerState smp : register(s0);
cbuffer C : register(b0) { float4 mul; };
struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
VSOut vsmain(uint id : SV_VertexID)
{
    VSOut o;
    o.uv = float2(id & 1, id >> 1);
    o.pos = float4(o.uv.x * 2 - 1, 1 - o.uv.y * 2, 0, 1);
    return o;
}
float Plane(Texture2D t, float2 uv) { float4 s = t.Sample(smp, uv); return max(s.r, s.a); }   // A8 or R8 plane
float4 psmain(VSOut i) : SV_Target
{
    const float y = 1.164 * (Plane(texY, i.uv) - 16.0 / 255.0);
    const float u = Plane(texU, i.uv) - 128.0 / 255.0, v = Plane(texV, i.uv) - 128.0 / 255.0;
    float3 rgb = float3(y + 1.596 * v, y - 0.813 * v - 0.391 * u, y + 2.018 * u);
    return float4(saturate(rgb) * mul.rgb, mul.a);
}
)";

struct State {
    std::filesystem::path log;
    bool tried{}, ok{};
    ComPtr<ID3D11Device> device;
    ComPtr<ID3DDeviceContextState> own;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11Buffer> constants, staging;
    UINT stagingBytes{};
    int logs{};
};
State& s = *new State;

void Log(const char* format, ...)
{
    if (s.log.empty()) return;
    FILE* file{};
    if (_wfopen_s(&file, s.log.c_str(), L"a") || !file) return;
    va_list a; va_start(a, format); vfprintf(file, format, a); va_end(a);
    fclose(file);
}

bool Init(ID3D11DeviceContext* context)
{
    if (s.tried) return s.ok;
    s.tried = true;
    context->GetDevice(&s.device);
    ComPtr<ID3D11Device1> device1;
    if (!s.device || FAILED(s.device.As(&device1))) { Log("video-wide: no ID3D11Device1; off\n"); return false; }
    const D3D_FEATURE_LEVEL level = s.device->GetFeatureLevel();
    if (FAILED(device1->CreateDeviceContextState(0, &level, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device), nullptr, &s.own))) {
        Log("video-wide: CreateDeviceContextState failed; off\n"); return false;
    }
    HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    using CompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);
    auto compile = compiler ? reinterpret_cast<CompileFn>(GetProcAddress(compiler, "D3DCompile")) : nullptr;
    if (!compile) { Log("video-wide: d3dcompiler_47.dll not available; off\n"); return false; }
    ComPtr<ID3DBlob> vsb, psb, err;
    if (FAILED(compile(kShader, strlen(kShader), "video_wide", nullptr, nullptr, "vsmain", "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vsb, &err)) ||
        FAILED(compile(kShader, strlen(kShader), "video_wide", nullptr, nullptr, "psmain", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &psb, &err))) {
        Log("video-wide: shader compile failed: %s\n", err ? static_cast<const char*>(err->GetBufferPointer()) : "?"); return false;
    }
    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = 16; bd.Usage = D3D11_USAGE_DEFAULT; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
    if (FAILED(s.device->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &s.vs)) ||
        FAILED(s.device->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &s.ps)) ||
        FAILED(s.device->CreateSamplerState(&sd, &s.sampler)) || FAILED(s.device->CreateBuffer(&bd, nullptr, &s.constants)) ||
        FAILED(s.device->CreateRasterizerState(&rd, &s.raster))) { Log("video-wide: object create failed; off\n"); return false; }
    s.ok = true;
    Log("video-wide: ready (own YUV pass for the 16:9 cinema screen)\n");
    return true;
}

// The game's video pixel shader gets its colour transform (fades) in constant buffer 0. Layout not known: of the first
// two float4, one that is ~0 is taken as the additive term and the other as the multiplier; anything else = no fade.
void GameMultiplier(ID3D11DeviceContext* context, float mul[4])
{
    mul[0] = mul[1] = mul[2] = mul[3] = 1.f;
    ComPtr<ID3D11Buffer> cb;
    context->PSGetConstantBuffers(0, 1, &cb);
    if (!cb) return;
    D3D11_BUFFER_DESC d{}; cb->GetDesc(&d);
    if (d.ByteWidth < 32 || d.ByteWidth > 4096) return;
    if (!s.staging || s.stagingBytes != d.ByteWidth) {
        D3D11_BUFFER_DESC sd{}; sd.ByteWidth = d.ByteWidth; sd.Usage = D3D11_USAGE_STAGING; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        s.staging.Reset();
        if (FAILED(s.device->CreateBuffer(&sd, nullptr, &s.staging))) return;
        s.stagingBytes = d.ByteWidth;
    }
    context->CopyResource(s.staging.Get(), cb.Get());
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(context->Map(s.staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return;
    float f[8]; std::memcpy(f, m.pData, sizeof f);
    context->Unmap(s.staging.Get(), 0);
    auto zero = [](const float* v) { return std::fabs(v[0]) < 1e-3f && std::fabs(v[1]) < 1e-3f && std::fabs(v[2]) < 1e-3f && std::fabs(v[3]) < 1e-3f; };
    auto unit = [](const float* v) { for (int i = 0; i < 4; ++i) if (!(v[i] >= -1e-3f && v[i] <= 1.001f)) return false; return true; };
    const float* pick = zero(f) && unit(f + 4) ? f + 4 : zero(f + 4) && unit(f) ? f : nullptr;
    if (pick) std::memcpy(mul, pick, 4 * sizeof(float));
    if (s.logs < 6) {
        ++s.logs;
        Log("video-wide: game ps cb0 %u bytes: (%.3f %.3f %.3f %.3f) (%.3f %.3f %.3f %.3f) -> mul (%.3f %.3f %.3f %.3f)%s\n", d.ByteWidth,
            f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7], mul[0], mul[1], mul[2], mul[3], pick ? "" : " (layout not recognised, no fade)");
    }
}
}

void SetLog(const std::filesystem::path& log) { s.log = log; }

bool Draw(ID3D11DeviceContext* context, ID3D11ShaderResourceView* y, ID3D11ShaderResourceView* u, ID3D11ShaderResourceView* v, const D3D11_VIEWPORT& rect)
{
    if (!context || !y || !u || !v || !Init(context)) return false;
    ComPtr<ID3D11DeviceContext1> context1;
    if (FAILED(context->QueryInterface(IID_PPV_ARGS(&context1)))) return false;
    ComPtr<ID3D11RenderTargetView> rtv;
    context->OMGetRenderTargets(1, &rtv, nullptr);
    if (!rtv) return false;
    ComPtr<ID3D11BlendState> blend; FLOAT factor[4]{}; UINT mask{};
    context->OMGetBlendState(&blend, factor, &mask);
    float mul[4];
    GameMultiplier(context, mul);
    context->UpdateSubresource(s.constants.Get(), 0, nullptr, mul, 0, 0);

    ComPtr<ID3DDeviceContextState> previous;
    context1->SwapDeviceContextState(s.own.Get(), &previous);
    ID3D11RenderTargetView* target = rtv.Get();
    context->OMSetRenderTargets(1, &target, nullptr);
    context->OMSetBlendState(blend.Get(), factor, mask);
    context->RSSetViewports(1, &rect);
    context->RSSetState(s.raster.Get());
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    context->VSSetShader(s.vs.Get(), nullptr, 0);
    context->PSSetShader(s.ps.Get(), nullptr, 0);
    ID3D11ShaderResourceView* views[3]{y, u, v};
    context->PSSetShaderResources(0, 3, views);
    ID3D11SamplerState* sampler = s.sampler.Get();
    context->PSSetSamplers(0, 1, &sampler);
    ID3D11Buffer* constants = s.constants.Get();
    context->PSSetConstantBuffers(0, 1, &constants);
    context->Draw(4, 0);
    ID3D11ShaderResourceView* none[3]{};
    context->PSSetShaderResources(0, 3, none);
    ID3D11RenderTargetView* noTarget{};
    context->OMSetRenderTargets(1, &noTarget, nullptr);
    context1->SwapDeviceContextState(previous.Get(), nullptr);
    return true;
}
}
