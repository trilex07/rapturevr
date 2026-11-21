// See eye_aa.h.
#include "eye_aa.h"
#include <Windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstdarg>
#include <cstdio>
#include <unordered_map>

namespace eyeaa {
namespace {
using Microsoft::WRL::ComPtr;
std::filesystem::path logPath;
bool failed{}, ready{};
ComPtr<ID3D11Device> device;
ComPtr<ID3DDeviceContextState> ownState;
ComPtr<ID3D11VertexShader> vs;
ComPtr<ID3D11PixelShader> ps;
ComPtr<ID3D11PixelShader> psCopy;   // E056: plain bilinear copy for the desktop mirror
ComPtr<ID3D11SamplerState> sampler;
ComPtr<ID3D11Buffer> constants;
ComPtr<ID3D11RasterizerState> raster;
std::unordered_map<ID3D11Texture2D*, ComPtr<ID3D11ShaderResourceView>> srvs;
std::unordered_map<ID3D11Texture2D*, ComPtr<ID3D11RenderTargetView>> rtvs;
std::unordered_map<ID3D11Texture2D*, bool> refused;
long applied{};
DWORD lastReport{};

void Log(const char* format, ...)
{
    FILE* file{};
    if (_wfopen_s(&file, logPath.c_str(), L"a") || !file) return;
    va_list arguments;
    va_start(arguments, format);
    vfprintf(file, format, arguments);
    va_end(arguments);
    fclose(file);
}

// Fullscreen triangle + FXAA (Lottes' FXAA 2 "PC" variant, luma from the encoded colour).
const char* kShader = R"(
cbuffer C : register(b0) { float2 rcp; float2 pad; };
Texture2D tex : register(t0);
SamplerState smp : register(s0);
struct V { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
V vsmain(uint id : SV_VertexID) {
    V o; float2 t = float2((id << 1) & 2, id & 2);
    o.uv = t; o.pos = float4(t * float2(2, -2) + float2(-1, 1), 0, 1); return o;
}
float4 pscopy(V i) : SV_Target { return float4(tex.SampleLevel(smp, i.uv, 0).rgb, 1); }
float L(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }
float3 S(float2 uv) { return tex.SampleLevel(smp, uv, 0).rgb; }
float4 psmain(V i) : SV_Target {
    float3 m = S(i.uv);
    float3 nw = S(i.uv + float2(-1, -1) * rcp), ne = S(i.uv + float2(1, -1) * rcp);
    float3 sw = S(i.uv + float2(-1, 1) * rcp), se = S(i.uv + float2(1, 1) * rcp);
    float lm = L(m), lnw = L(nw), lne = L(ne), lsw = L(sw), lse = L(se);
    float lmin = min(lm, min(min(lnw, lne), min(lsw, lse)));
    float lmax = max(lm, max(max(lnw, lne), max(lsw, lse)));
    if (lmax - lmin < max(0.0312, lmax * 0.125)) return float4(m, 1);
    float2 dir = float2(-((lnw + lne) - (lsw + lse)), (lnw + lsw) - (lne + lse));
    float reduce = max((lnw + lne + lsw + lse) * (0.25 / 8.0), 1.0 / 128.0);
    float rmin = 1.0 / (min(abs(dir.x), abs(dir.y)) + reduce);
    dir = clamp(dir * rmin, -8.0, 8.0) * rcp;
    float3 a = 0.5 * (S(i.uv + dir * (1.0 / 3.0 - 0.5)) + S(i.uv + dir * (2.0 / 3.0 - 0.5)));
    float3 b = a * 0.5 + 0.25 * (S(i.uv - dir * 0.5) + S(i.uv + dir * 0.5));
    float lb = L(b);
    return float4((lb < lmin || lb > lmax) ? a : b, 1);
}
)";

DXGI_FORMAT Unorm(DXGI_FORMAT f)
{
    switch (f) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return DXGI_FORMAT_B8G8R8A8_UNORM;
    default: return f;
    }
}
bool Typeless(DXGI_FORMAT f) { return f == DXGI_FORMAT_R8G8B8A8_TYPELESS || f == DXGI_FORMAT_B8G8R8A8_TYPELESS; }

bool Init(ID3D11DeviceContext* context)
{
    context->GetDevice(&device);
    ComPtr<ID3D11Device1> device1;
    if (FAILED(device.As(&device1))) { Log("eye-aa: no ID3D11Device1; off\n"); return false; }
    const D3D_FEATURE_LEVEL level = device->GetFeatureLevel();
    if (FAILED(device1->CreateDeviceContextState(0, &level, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device), nullptr, &ownState))) {
        Log("eye-aa: CreateDeviceContextState failed; off\n"); return false;
    }
    HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    using CompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);
    auto compile = compiler ? reinterpret_cast<CompileFn>(GetProcAddress(compiler, "D3DCompile")) : nullptr;
    if (!compile) { Log("eye-aa: d3dcompiler_47.dll not available; off\n"); return false; }
    ComPtr<ID3DBlob> vsb, psb, pcb, err;
    if (FAILED(compile(kShader, strlen(kShader), "eye_aa", nullptr, nullptr, "vsmain", "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vsb, &err)) ||
        FAILED(compile(kShader, strlen(kShader), "eye_aa", nullptr, nullptr, "psmain", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &psb, &err)) ||
        FAILED(compile(kShader, strlen(kShader), "eye_aa", nullptr, nullptr, "pscopy", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &pcb, &err))) {
        Log("eye-aa: shader compile failed: %s\n", err ? static_cast<const char*>(err->GetBufferPointer()) : "?"); return false;
    }
    if (FAILED(device->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs)) ||
        FAILED(device->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps)) ||
        FAILED(device->CreatePixelShader(pcb->GetBufferPointer(), pcb->GetBufferSize(), nullptr, &psCopy))) { Log("eye-aa: shader create failed; off\n"); return false; }
    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = 16; bd.Usage = D3D11_USAGE_DEFAULT; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
    if (FAILED(device->CreateSamplerState(&sd, &sampler)) || FAILED(device->CreateBuffer(&bd, nullptr, &constants)) ||
        FAILED(device->CreateRasterizerState(&rd, &raster))) { Log("eye-aa: state objects failed; off\n"); return false; }
    Log("eye-aa: ready (FXAA, isolated context state, feature level 0x%x)\n", level);
    return true;
}
}

void Configure(const std::filesystem::path& log) { logPath = log; }

bool Apply(ID3D11DeviceContext* context, ID3D11Texture2D* src, ID3D11Texture2D* dst)
{
    if (failed || !context || !src || !dst) return false;
    if (!ready) { if (!Init(context)) { failed = true; return false; } ready = true; }
    D3D11_TEXTURE2D_DESC sdsc{}, ddsc{};
    src->GetDesc(&sdsc); dst->GetDesc(&ddsc);
    if (sdsc.Width != ddsc.Width || sdsc.Height != ddsc.Height || sdsc.SampleDesc.Count != 1) return false;
    // E053: views keep their textures alive; after a resolution change drop them all (old eye images and swapchain
    // images would otherwise stay allocated for the whole process).
    static UINT lastW{}, lastH{};
    if (sdsc.Width != lastW || sdsc.Height != lastH) { srvs.clear(); rtvs.clear(); refused.clear(); lastW = sdsc.Width; lastH = sdsc.Height; }
    if (refused.count(dst)) return false;
    auto& rtv = rtvs[dst];
    if (!rtv) {
        // Keep the bytes: write through a UNORM view (needs a typeless or UNORM destination).
        if (!(ddsc.BindFlags & D3D11_BIND_RENDER_TARGET) || (!Typeless(ddsc.Format) && Unorm(ddsc.Format) != ddsc.Format)) {
            refused[dst] = true; rtvs.erase(dst);
            Log("eye-aa: destination format %d bind 0x%x cannot be written as UNORM; plain copy\n", static_cast<int>(ddsc.Format), ddsc.BindFlags);
            return false;
        }
        D3D11_RENDER_TARGET_VIEW_DESC rv{};
        rv.Format = Unorm(ddsc.Format); rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        if (FAILED(device->CreateRenderTargetView(dst, &rv, &rtv))) { refused[dst] = true; rtvs.erase(dst); return false; }
        if (rtvs.size() > 64) { rtvs.clear(); srvs.clear(); }
    }
    auto& srv = srvs[src];
    if (!srv) {
        if (!(sdsc.BindFlags & D3D11_BIND_SHADER_RESOURCE)) { srvs.erase(src); return false; }
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.Format = Unorm(sdsc.Format); sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; sv.Texture2D.MipLevels = 1;
        if (FAILED(device->CreateShaderResourceView(src, &sv, &srv))) { srvs.erase(src); return false; }
    }
    ComPtr<ID3D11DeviceContext1> context1;
    if (FAILED(context->QueryInterface(IID_PPV_ARGS(&context1)))) return false;
    ComPtr<ID3DDeviceContextState> previous;
    context1->SwapDeviceContextState(ownState.Get(), &previous);
    const float rcp[4] = {1.f / sdsc.Width, 1.f / sdsc.Height, 0, 0};
    context->UpdateSubresource(constants.Get(), 0, nullptr, rcp, 0, 0);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->IASetInputLayout(nullptr);
    context->VSSetShader(vs.Get(), nullptr, 0);
    context->PSSetShader(ps.Get(), nullptr, 0);
    context->PSSetConstantBuffers(0, 1, constants.GetAddressOf());
    context->PSSetShaderResources(0, 1, srv.GetAddressOf());
    context->PSSetSamplers(0, 1, sampler.GetAddressOf());
    context->RSSetState(raster.Get());
    D3D11_VIEWPORT vp{0, 0, static_cast<float>(sdsc.Width), static_cast<float>(sdsc.Height), 0, 1};
    context->RSSetViewports(1, &vp);
    context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    context->OMSetDepthStencilState(nullptr, 0);
    context->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
    context->Draw(3, 0);
    ID3D11ShaderResourceView* none{};
    context->PSSetShaderResources(0, 1, &none);
    ID3D11RenderTargetView* noRt{};
    context->OMSetRenderTargets(1, &noRt, nullptr);
    context1->SwapDeviceContextState(previous.Get(), nullptr);
    ++applied;
    const DWORD now = GetTickCount();
    if (!lastReport) lastReport = now;
    if (now - lastReport >= 10000) { Log("eye-aa: passes=%ld (last 10 s)\n", applied); applied = 0; lastReport = now; }
    return true;
}

bool Blit(ID3D11DeviceContext* context, ID3D11Texture2D* src, ID3D11Texture2D* dst, const D3D11_VIEWPORT& rect)
{
    if (failed || !context || !src || !dst) return false;
    if (!ready) { if (!Init(context)) { failed = true; return false; } ready = true; }
    D3D11_TEXTURE2D_DESC sdsc{}, ddsc{};
    src->GetDesc(&sdsc); dst->GetDesc(&ddsc);
    if (!(sdsc.BindFlags & D3D11_BIND_SHADER_RESOURCE) || !(ddsc.BindFlags & D3D11_BIND_RENDER_TARGET) || ddsc.SampleDesc.Count != 1) return false;
    static std::unordered_map<ID3D11Texture2D*, ComPtr<ID3D11RenderTargetView>> mirrorRtvs;
    static std::unordered_map<ID3D11Texture2D*, ComPtr<ID3D11ShaderResourceView>> mirrorSrvs;
    static UINT lastW{}, lastH{};
    if (sdsc.Width != lastW || sdsc.Height != lastH || mirrorRtvs.size() > 8 || mirrorSrvs.size() > 8) { mirrorRtvs.clear(); mirrorSrvs.clear(); lastW = sdsc.Width; lastH = sdsc.Height; }
    auto& rtv = mirrorRtvs[dst];
    if (!rtv) {
        D3D11_RENDER_TARGET_VIEW_DESC rv{};
        rv.Format = Unorm(ddsc.Format); rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;   // bytes kept, as for FXAA
        if (FAILED(device->CreateRenderTargetView(dst, &rv, &rtv))) { mirrorRtvs.erase(dst); return false; }
    }
    auto& srv = mirrorSrvs[src];
    if (!srv) {
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.Format = Unorm(sdsc.Format); sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; sv.Texture2D.MipLevels = 1;
        if (FAILED(device->CreateShaderResourceView(src, &sv, &srv))) { mirrorSrvs.erase(src); return false; }
    }
    ComPtr<ID3D11DeviceContext1> context1;
    if (FAILED(context->QueryInterface(IID_PPV_ARGS(&context1)))) return false;
    ComPtr<ID3DDeviceContextState> previous;
    context1->SwapDeviceContextState(ownState.Get(), &previous);
    const float black[4] = {0, 0, 0, 1};
    context->ClearRenderTargetView(rtv.Get(), black);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->IASetInputLayout(nullptr);
    context->VSSetShader(vs.Get(), nullptr, 0);
    context->PSSetShader(psCopy.Get(), nullptr, 0);
    context->PSSetShaderResources(0, 1, srv.GetAddressOf());
    context->PSSetSamplers(0, 1, sampler.GetAddressOf());
    context->RSSetState(raster.Get());
    context->RSSetViewports(1, &rect);
    context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    context->OMSetDepthStencilState(nullptr, 0);
    context->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
    context->Draw(3, 0);
    ID3D11ShaderResourceView* none{};
    context->PSSetShaderResources(0, 1, &none);
    ID3D11RenderTargetView* noRt{};
    context->OMSetRenderTargets(1, &noRt, nullptr);
    context1->SwapDeviceContextState(previous.Get(), nullptr);
    return true;
}
}
