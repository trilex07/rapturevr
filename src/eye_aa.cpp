// See eye_aa.h.
#include "eye_aa.h"
#include "vr_settings.h"
#include <Windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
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
// Views keep their textures alive, so the caches are bounded. Call before taking a reference into them.
void TrimViews(ID3D11Texture2D* dst) { if (rtvs.size() >= 64 && !rtvs.count(dst)) { rtvs.clear(); srvs.clear(); } }
long applied{};
DWORD lastReport{};
float fxaaRel = 0.125f, fxaaAbs = 0.0312f;   // E052 thresholds (E063: INI EyeFxaaThreshold / EyeFxaaThresholdMin)
// E063 temporal accumulation.
ComPtr<ID3D11PixelShader> psTaa;
ComPtr<ID3D11PixelShader> psSharp;   // E063: optional sharpening of the accumulated image (EyeTaaSharpen)
ComPtr<ID3D11Buffer> taaConstants;
ComPtr<ID3D11Buffer> gradeConstants;   // E078 colour boost (b2)
int gradeSent{-1};
TemporalOptions taaOptions;
struct History {
    ComPtr<ID3D11Texture2D> tex[2]; ComPtr<ID3D11ShaderResourceView> srv[2]; ComPtr<ID3D11RenderTargetView> rtv[2];
    int cur{}; UINT w{}, h{}; bool valid{}; TemporalView view{};
};
History hist[2];
struct TaaConstants { float rcp[2]; float alpha; float valid; float tanCur[4]; float tanPrev[4]; float m[3][4]; float opt[4]; };
static_assert(sizeof(TaaConstants) == 112, "cbuffer layout");
long temporalPasses{}, temporalFresh{}, temporalResets{};
float lastSharpAmount{}, lastOvershoot{}, lastKnee{};   // E071: effective values of the last pass (log)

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
cbuffer C : register(b0) { float2 rcp; float2 thr; };   // thr: FXAA relative / absolute edge threshold (E063)
Texture2D tex : register(t0);
SamplerState smp : register(s0);
// E078 colour boost (method of the Singularity VR OLED presets, without its game-specific hue boosts): display-referred,
// on sRGB-encoded values; shadow toe + midtone S-curve with a highlight shoulder on the luminance, then vibrance that
// lifts muted colours more than saturated ones. grade = contrast, shadow toe, vibrance, on; grade2.x = shoulder.
cbuffer G : register(b2) { float4 grade; float4 grade2; };
float3 Grade(float3 c) {
    if (grade.w < 0.5) return c;
    float3 s = saturate(c);
    float3 lin = (s <= 0.04045) ? s / 12.92 : pow(max((s + 0.055) / 1.055, 0), 2.4);
    float Y = dot(lin, float3(0.2126, 0.7152, 0.0722));
    float v = pow(max(Y, 0), 1.0 / 2.2);
    float sw = saturate(1 - v / 0.5); sw *= sw;
    float vs = pow(max(v, 0), 1 + (grade.y - 1) * sw);
    float sc = vs * vs * (3 - 2 * vs) - vs;
    float roll = 1;
    if (vs > grade2.x) { float t = saturate((vs - grade2.x) / max(1 - grade2.x, 1e-4)); roll = 1 - t * t; }
    float vg = saturate(vs + grade.x * sc * roll);
    float Yg = pow(vg, 2.2);
    float3 g = Y > 1e-6 ? lin * (Yg / Y) : float3(0, 0, 0);
    float cmax = max(g.r, max(g.g, g.b)), cmin = min(g.r, min(g.g, g.b));
    float sat = cmax > 1e-5 ? (cmax - cmin) / cmax : 0;
    // E083 (tester L4 2026-11-26, Vivid: sunlit grass = colour mush, fine in shade): the vibrance pushed bright greens
    // past 1 in one channel and saturate() flattened the leaf-to-leaf variation. Vibrance now fades out over the bright
    // range and never pushes the largest channel past 1 (gamut-limited instead of clipped).
    float k = 1 + grade.z * (1 - sat) * (1 - smoothstep(0.45, 0.85, vg));
    float cm = max(g.r, max(g.g, g.b));
    if (cm > Yg + 1e-5) k = min(k, max((1 - Yg) / (cm - Yg), 0));   // < 1 only when the contrast lift already left the gamut
    g = saturate(lerp(float3(Yg, Yg, Yg), g, k));
    return (g <= 0.0031308) ? g * 12.92 : 1.055 * pow(max(g, 0), 1.0 / 2.4) - 0.055;
}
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
    if (lmax - lmin < max(thr.y, lmax * thr.x)) return float4(Grade(m), 1);
    float2 dir = float2(-((lnw + lne) - (lsw + lse)), (lnw + lsw) - (lne + lse));
    float reduce = max((lnw + lne + lsw + lse) * (0.25 / 8.0), 1.0 / 128.0);
    float rmin = 1.0 / (min(abs(dir.x), abs(dir.y)) + reduce);
    dir = clamp(dir * rmin, -8.0, 8.0) * rcp;
    float3 a = 0.5 * (S(i.uv + dir * (1.0 / 3.0 - 0.5)) + S(i.uv + dir * (2.0 / 3.0 - 0.5)));
    float3 b = a * 0.5 + 0.25 * (S(i.uv - dir * 0.5) + S(i.uv + dir * 0.5));
    float lb = L(b);
    return float4(Grade((lb < lmin || lb > lmax) ? a : b), 1);
}
cbuffer T : register(b1) {
    float2 rcpT; float alpha; float valid;
    float4 tanCur;   // tan left, right, up, down of the current eye (OpenXR signs: left/down negative)
    float4 tanPrev;  // same for the previous frame of this eye
    float4 m0; float4 m1; float4 m2;   // rows of R_rel = R_prev^T * R_cur (OpenXR eye axes)
    float4 opt;      // x clamp gamma, y FXAA on, z size.x, w size.y
};
Texture2D hist : register(t1);

struct O { float4 c : SV_Target0; float4 h : SV_Target1; };
float3 YC(float3 c) { return float3(dot(c, float3(0.25, 0.5, 0.25)), dot(c, float3(0.5, 0, -0.5)), dot(c, float3(-0.25, 0.5, -0.25))); }
float3 RG(float3 y) { return float3(y.x + y.y - y.z, y.x + y.z, y.x - y.y - y.z); }
float3 H(float2 uv) {   // 5-tap Catmull-Rom (bilinear-optimised); m0.w = 0: plain bilinear (EyeTaaCatmull=0)
    if (m0.w < 0.5) return hist.SampleLevel(smp, uv, 0).rgb;
    float2 size = opt.zw, pos = uv * size, c = floor(pos - 0.5) + 0.5, f = pos - c;
    float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f)), w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f)), w3 = f * f * (-0.5 + 0.5 * f);
    float2 w12 = w1 + w2, t0 = (c - 1) / size, t3 = (c + 2) / size, t12 = (c + w2 / w12) / size;
    float3 r = hist.SampleLevel(smp, float2(t12.x, t0.y), 0).rgb * (w12.x * w0.y)
             + hist.SampleLevel(smp, float2(t0.x, t12.y), 0).rgb * (w0.x * w12.y)
             + hist.SampleLevel(smp, t12, 0).rgb * (w12.x * w12.y)
             + hist.SampleLevel(smp, float2(t3.x, t12.y), 0).rgb * (w3.x * w12.y)
             + hist.SampleLevel(smp, float2(t12.x, t3.y), 0).rgb * (w12.x * w3.y);
    float w = w12.x * w0.y + w0.x * w12.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y;
    return max(r / w, 0);
}
O pstaa(V i) {
    int2 p = int2(i.pos.xy);
    float3 n[9];
    int2 lim = int2(opt.zw) - 1;
    // E063: without FXAA only the cross (centre + 4) is loaded and clipped against (5 fetches instead of 9).
    const bool full = opt.y > 0.5;
    n[4] = tex.Load(int3(p, 0)).rgb;
    n[1] = tex.Load(int3(clamp(p + int2(0, -1), 0, lim), 0)).rgb; n[7] = tex.Load(int3(clamp(p + int2(0, 1), 0, lim), 0)).rgb;
    n[3] = tex.Load(int3(clamp(p + int2(-1, 0), 0, lim), 0)).rgb; n[5] = tex.Load(int3(clamp(p + int2(1, 0), 0, lim), 0)).rgb;
    if (full) {
        n[0] = tex.Load(int3(clamp(p + int2(-1, -1), 0, lim), 0)).rgb; n[2] = tex.Load(int3(clamp(p + int2(1, -1), 0, lim), 0)).rgb;
        n[6] = tex.Load(int3(clamp(p + int2(-1, 1), 0, lim), 0)).rgb; n[8] = tex.Load(int3(clamp(p + int2(1, 1), 0, lim), 0)).rgb;
    } else n[0] = n[2] = n[6] = n[8] = n[4];
    float3 m = n[4], cur = m;
    if (full) {   // FXAA 2 (same as psmain) on the 4 diagonal neighbours
        float3 nw = n[0], ne = n[2], sw = n[6], se = n[8];
        float lm = L(m), lnw = L(nw), lne = L(ne), lsw = L(sw), lse = L(se);
        float lmin = min(lm, min(min(lnw, lne), min(lsw, lse))), lmax = max(lm, max(max(lnw, lne), max(lsw, lse)));
        if (lmax - lmin >= max(thr.y, lmax * thr.x)) {
            float2 dir = float2(-((lnw + lne) - (lsw + lse)), (lnw + lsw) - (lne + lse));
            float reduce = max((lnw + lne + lsw + lse) * (0.25 / 8.0), 1.0 / 128.0);
            dir = clamp(dir / (min(abs(dir.x), abs(dir.y)) + reduce), -8.0, 8.0) * rcp;
            float3 a = 0.5 * (S(i.uv + dir * (1.0 / 3.0 - 0.5)) + S(i.uv + dir * (2.0 / 3.0 - 0.5)));
            float3 b = a * 0.5 + 0.25 * (S(i.uv - dir * 0.5) + S(i.uv + dir * 0.5));
            float lb = L(b);
            cur = (lb < lmin || lb > lmax) ? a : b;
        }
    }
    O o; o.h = float4(cur, 1); o.c = float4(Grade(cur), 1);   // E078: the history stays ungraded
    if (valid < 0.5) return o;
    // rotation-only reprojection: current pixel ray -> previous eye
    float3 d = float3(lerp(tanCur.x, tanCur.y, i.uv.x), lerp(tanCur.z, tanCur.w, i.uv.y), -1);
    float3 q = float3(dot(m0.xyz, d), dot(m1.xyz, d), dot(m2.xyz, d));
    if (q.z > -1e-3) return o;
    float2 t = q.xy / -q.z;
    float2 uv = float2((t.x - tanPrev.x) / (tanPrev.y - tanPrev.x), (tanPrev.z - t.y) / (tanPrev.z - tanPrev.w));
    if (any(uv < 0) || any(uv > 1)) return o;
    float3 h = YC(H(uv));
    float3 mu = 0, m2s = 0, lo = 1e9, hi = -1e9;
    [unroll] for (int j = 0; j < 9; ++j) {
        if (!full && (j == 0 || j == 2 || j == 6 || j == 8)) continue;
        float3 c = YC(n[j]); mu += c; m2s += c * c; lo = min(lo, c); hi = max(hi, c);
    }
    const float cnt = full ? 9.0 : 5.0;
    mu /= cnt; float3 sg = sqrt(max(m2s / cnt - mu * mu, 0));
    float3 cy = YC(cur);   // the box always contains this pixel's own value (else thin bright lines lose contrast)
    float3 bl = min(max(lo, mu - opt.x * sg), cy), bh = max(min(hi, mu + opt.x * sg), cy);
    // clip towards the box centre (Playdead/INSIDE style)
    float3 ce = 0.5 * (bh + bl), ex = 0.5 * (bh - bl) + 1e-4, v = h - ce, a3 = abs(v / ex);
    float ma = max(a3.x, max(a3.y, a3.z));
    if (ma > 1) h = ce + v / ma;
    float3 r = lerp(RG(h), cur, alpha);
    o.h = float4(r, 1); o.c = float4(Grade(r), 1);
    return o;
}
float4 pssharp(V i) : SV_Target {
    int2 p = int2(i.pos.xy), lim = int2(opt.zw) - 1;
    float3 c = hist.Load(int3(p, 0)).rgb;
    float3 n = hist.Load(int3(clamp(p + int2(0, -1), 0, lim), 0)).rgb, s = hist.Load(int3(clamp(p + int2(0, 1), 0, lim), 0)).rgb;
    float3 w = hist.Load(int3(clamp(p + int2(-1, 0), 0, lim), 0)).rgb, e = hist.Load(int3(clamp(p + int2(1, 0), 0, lim), 0)).rgb;
    float3 mn = min(c, min(min(n, s), min(w, e))), mx = max(c, max(max(n, s), max(w, e)));
    float3 rg = mx - mn;
    // E071: contrast-adaptive amount (m1.w = knee, 0 = off): full on low-contrast texture detail, fading to none where
    // the cross range reaches the knee (aliased high-contrast edges, power lines, foliage: what flickers under motion).
    float amt = m1.w > 0 ? opt.y * saturate(1 - max(rg.x, max(rg.y, rg.z)) / m1.w) : opt.y;
    float3 r = c + amt * (4 * c - n - s - w - e) * 0.25;
    float3 g = rg * opt.x;   // E071: allowed overshoot past the local range (0 = E063 clamp)
    return float4(Grade(clamp(r, mn - g, mx + g)), 1);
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
    ComPtr<ID3DBlob> vsb, psb, pcb, ptb, psh, err;
    if (FAILED(compile(kShader, strlen(kShader), "eye_aa", nullptr, nullptr, "vsmain", "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vsb, &err)) ||
        FAILED(compile(kShader, strlen(kShader), "eye_aa", nullptr, nullptr, "psmain", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &psb, &err)) ||
        FAILED(compile(kShader, strlen(kShader), "eye_aa", nullptr, nullptr, "pscopy", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &pcb, &err)) ||
        FAILED(compile(kShader, strlen(kShader), "eye_aa", nullptr, nullptr, "pstaa", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &ptb, &err)) ||
        FAILED(compile(kShader, strlen(kShader), "eye_aa", nullptr, nullptr, "pssharp", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &psh, &err))) {
        Log("eye-aa: shader compile failed: %s\n", err ? static_cast<const char*>(err->GetBufferPointer()) : "?"); return false;
    }
    if (FAILED(device->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs)) ||
        FAILED(device->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps)) ||
        FAILED(device->CreatePixelShader(pcb->GetBufferPointer(), pcb->GetBufferSize(), nullptr, &psCopy)) ||
        FAILED(device->CreatePixelShader(ptb->GetBufferPointer(), ptb->GetBufferSize(), nullptr, &psTaa)) ||
        FAILED(device->CreatePixelShader(psh->GetBufferPointer(), psh->GetBufferSize(), nullptr, &psSharp))) { Log("eye-aa: shader create failed; off\n"); return false; }
    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = 16; bd.Usage = D3D11_USAGE_DEFAULT; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
    D3D11_BUFFER_DESC tb = bd; tb.ByteWidth = sizeof(TaaConstants);
    D3D11_BUFFER_DESC gb = bd; gb.ByteWidth = 32;
    if (FAILED(device->CreateSamplerState(&sd, &sampler)) || FAILED(device->CreateBuffer(&bd, nullptr, &constants)) ||
        FAILED(device->CreateBuffer(&tb, nullptr, &taaConstants)) || FAILED(device->CreateBuffer(&gb, nullptr, &gradeConstants)) ||
        FAILED(device->CreateRasterizerState(&rd, &raster))) { Log("eye-aa: state objects failed; off\n"); return false; }
    Log("eye-aa: ready (FXAA, isolated context state, feature level 0x%x)\n", level);
    return true;
}
}

void Configure(const std::filesystem::path& log) { logPath = log; }
void ConfigureFxaa(float relative, float absolute)
{
    if (relative > 0 && relative < 1) fxaaRel = relative;
    if (absolute > 0 && absolute < 1) fxaaAbs = absolute;
}
// E078: binds the colour-boost constants (b2) for the pass being set up; values follow the panel choice live.
void BindGrade(ID3D11DeviceContext* context)
{
    const int mode = vrsettings::ColourBoost();
    if (mode != gradeSent) {
        // contrast, shadow toe, vibrance, on; shoulder. 1 = the Singularity "Balanced" values, 2 = stronger.
        static const float presets[3][8] = {{0, 1, 0, 0, 0.88f, 0, 0, 0}, {0.08f, 1.06f, 0.10f, 1, 0.88f, 0, 0, 0}, {0.16f, 1.12f, 0.24f, 1, 0.88f, 0, 0, 0}};
        context->UpdateSubresource(gradeConstants.Get(), 0, nullptr, presets[mode < 0 ? 0 : mode > 2 ? 2 : mode], 0, 0);
        gradeSent = mode;
    }
    context->PSSetConstantBuffers(2, 1, gradeConstants.GetAddressOf());
}

void ConfigureTemporal(const TemporalOptions& options) { taaOptions = options; }
void ResetTemporal()
{
    for (auto& h : hist) if (h.valid) { h.valid = false; ++temporalResets; }
}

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
    TrimViews(dst);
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
    const float rcp[4] = {1.f / sdsc.Width, 1.f / sdsc.Height, fxaaRel, fxaaAbs};
    context->UpdateSubresource(constants.Get(), 0, nullptr, rcp, 0, 0);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->IASetInputLayout(nullptr);
    context->VSSetShader(vs.Get(), nullptr, 0);
    context->PSSetShader(ps.Get(), nullptr, 0);
    context->PSSetConstantBuffers(0, 1, constants.GetAddressOf());
    BindGrade(context);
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

namespace {
bool EnsureHistory(History& h, UINT w, UINT hh)
{
    if (h.w == w && h.h == hh && h.tex[0]) return true;
    h = History{};
    D3D11_TEXTURE2D_DESC d{};
    d.Width = w; d.Height = hh; d.MipLevels = d.ArraySize = 1; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_DEFAULT;
    d.Format = DXGI_FORMAT_R10G10B10A2_UNORM; d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    for (int i = 0; i < 2; ++i)
        if (FAILED(device->CreateTexture2D(&d, nullptr, &h.tex[i])) || FAILED(device->CreateShaderResourceView(h.tex[i].Get(), nullptr, &h.srv[i])) ||
            FAILED(device->CreateRenderTargetView(h.tex[i].Get(), nullptr, &h.rtv[i]))) { h = History{}; return false; }
    h.w = w; h.h = hh;
    return true;
}
}

bool ApplyTemporal(ID3D11DeviceContext* context, ID3D11Texture2D* src, ID3D11Texture2D* dst, int eye, const TemporalView& view)
{
    if (failed || !context || !src || !dst || eye < 0 || eye > 1) return false;
    if (!ready) { if (!Init(context)) { failed = true; return false; } ready = true; }
    D3D11_TEXTURE2D_DESC sdsc{}, ddsc{};
    src->GetDesc(&sdsc); dst->GetDesc(&ddsc);
    if (sdsc.Width != ddsc.Width || sdsc.Height != ddsc.Height || sdsc.SampleDesc.Count != 1) return false;
    static UINT lastW{}, lastH{};
    if (sdsc.Width != lastW || sdsc.Height != lastH) { srvs.clear(); rtvs.clear(); refused.clear(); lastW = sdsc.Width; lastH = sdsc.Height; }
    if (refused.count(dst)) return false;
    History& h = hist[eye];
    if (!EnsureHistory(h, sdsc.Width, sdsc.Height)) { Log("eye-aa: history textures failed; temporal off\n"); failed = true; return false; }
    TrimViews(dst);
    auto& rtv = rtvs[dst];
    if (!rtv) {
        if (!(ddsc.BindFlags & D3D11_BIND_RENDER_TARGET) || (!Typeless(ddsc.Format) && Unorm(ddsc.Format) != ddsc.Format)) {
            refused[dst] = true; rtvs.erase(dst); return false;
        }
        D3D11_RENDER_TARGET_VIEW_DESC rv{};
        rv.Format = Unorm(ddsc.Format); rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        if (FAILED(device->CreateRenderTargetView(dst, &rv, &rtv))) { refused[dst] = true; rtvs.erase(dst); return false; }
    }
    auto& srv = srvs[src];
    if (!srv) {
        if (!(sdsc.BindFlags & D3D11_BIND_SHADER_RESOURCE)) { srvs.erase(src); return false; }
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.Format = Unorm(sdsc.Format); sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; sv.Texture2D.MipLevels = 1;
        if (FAILED(device->CreateShaderResourceView(src, &sv, &srv))) { srvs.erase(src); return false; }
    }
    // Rotation from this eye's current axes into its previous axes: R_rel = R_prev^T * R_cur (columns = eye axes in world).
    TaaConstants c{};
    c.rcp[0] = 1.f / sdsc.Width; c.rcp[1] = 1.f / sdsc.Height;
    float move = 0;
    if (h.valid && view.havePos && h.view.havePos && taaOptions.moveMetres > 0) {
        const float dx = view.pos[0] - h.view.pos[0], dy = view.pos[1] - h.view.pos[1], dz = view.pos[2] - h.view.pos[2];
        move = std::sqrt(dx * dx + dy * dy + dz * dz) / taaOptions.moveMetres;
        move = move > 1 ? 1 : move;
    }
    c.alpha = taaOptions.alpha + ((taaOptions.moveAlpha > taaOptions.alpha ? taaOptions.moveAlpha : taaOptions.alpha) - taaOptions.alpha) * move;
    c.valid = h.valid ? 1.f : 0.f;
    for (int i = 0; i < 4; ++i) { c.tanCur[i] = view.tan[i]; c.tanPrev[i] = h.view.tan[i]; }
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) {
        float d = 0;
        for (int k = 0; k < 3; ++k) d += h.view.rot[3 * i + k] * view.rot[3 * j + k];
        c.m[i][j] = d;
    }
    // B002: head turn per frame from the relative rotation (trace = 1 + 2 cos angle).
    if (h.valid && taaOptions.turnDegrees > 0 && taaOptions.turnAlpha > c.alpha) {
        float cosA = (c.m[0][0] + c.m[1][1] + c.m[2][2] - 1.f) * 0.5f;
        cosA = cosA > 1 ? 1 : cosA < -1 ? -1 : cosA;
        float turn = std::acos(cosA) * 57.29578f / taaOptions.turnDegrees;
        turn = turn > 1 ? 1 : turn;
        const float a = taaOptions.alpha + (taaOptions.turnAlpha - taaOptions.alpha) * turn;
        if (a > c.alpha) c.alpha = a;
        static float turnMax{}; static DWORD turnLast{};
        if (turn > turnMax) turnMax = turn;
        if (const DWORD now = GetTickCount(); now - turnLast >= 10000) { turnLast = now; Log("eye-aa: head turn factor max %.2f in the last 10 s (alpha up to %.2f, B002)\n", turnMax, taaOptions.alpha + (taaOptions.turnAlpha - taaOptions.alpha) * turnMax); turnMax = 0; }
    }
    c.m[0][3] = taaOptions.catmull ? 1.f : 0.f;
    c.opt[0] = taaOptions.gamma + ((taaOptions.moveGamma < taaOptions.gamma ? taaOptions.moveGamma : taaOptions.gamma) - taaOptions.gamma) * move; c.opt[1] = taaOptions.fxaa ? 1.f : 0.f;
    c.opt[2] = static_cast<float>(sdsc.Width); c.opt[3] = static_cast<float>(sdsc.Height);
    if (!h.valid) ++temporalFresh;
    const int prev = h.cur, next = 1 - h.cur;
    ComPtr<ID3D11DeviceContext1> context1;
    if (FAILED(context->QueryInterface(IID_PPV_ARGS(&context1)))) return false;
    ComPtr<ID3DDeviceContextState> previous;
    context1->SwapDeviceContextState(ownState.Get(), &previous);
    const float rcp[4] = {1.f / sdsc.Width, 1.f / sdsc.Height, fxaaRel, fxaaAbs};
    context->UpdateSubresource(constants.Get(), 0, nullptr, rcp, 0, 0);
    context->UpdateSubresource(taaConstants.Get(), 0, nullptr, &c, 0, 0);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->IASetInputLayout(nullptr);
    context->VSSetShader(vs.Get(), nullptr, 0);
    context->PSSetShader(psTaa.Get(), nullptr, 0);
    ID3D11Buffer* cbs[2] = {constants.Get(), taaConstants.Get()};
    context->PSSetConstantBuffers(0, 2, cbs);
    BindGrade(context);
    ID3D11ShaderResourceView* in[2] = {srv.Get(), h.srv[prev].Get()};
    context->PSSetShaderResources(0, 2, in);
    context->PSSetSamplers(0, 1, sampler.GetAddressOf());
    context->RSSetState(raster.Get());
    D3D11_VIEWPORT vp{0, 0, static_cast<float>(sdsc.Width), static_cast<float>(sdsc.Height), 0, 1};
    context->RSSetViewports(1, &vp);
    context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    context->OMSetDepthStencilState(nullptr, 0);
    // E069: with the engine's sharpening off (VrSharpenEngine=0) the panel's value (0..100 %) sharpens here: 100 % = 0.6
    // (e63-taa6: 0.3 = visibly sharper). The INI EyeTaaSharpen stays the minimum.
    // E071: in Quality max(panel, VrSharpeningQuality) and the Quality overshoot (vr_settings.h).
    const bool qualityMode = vrsettings::RenderScalePercent() == vrsettings::RenderScaleQuality || vrsettings::SynthPacing();   // E082
    const float sharpAmount = (std::max)(taaOptions.sharpen, vrsettings::SharpenAmount(qualityMode));
    const float overshoot = sharpAmount > 0 ? vrsettings::SharpenOvershoot(qualityMode) : 0.f;
    const float knee = sharpAmount > 0 ? vrsettings::SharpenKnee(qualityMode) : 0.f;
    lastSharpAmount = sharpAmount; lastOvershoot = overshoot; lastKnee = knee;
    const bool sharpen = sharpAmount > 0;
    // Without sharpening one MRT pass writes the swapchain image and the next history. With it, target 0 is a dummy
    // (the history again is not allowed: same resource twice), so pass 1 writes the history only (null RTV in slot 0).
    ID3D11RenderTargetView* outs[2] = {sharpen ? nullptr : rtv.Get(), h.rtv[next].Get()};
    context->OMSetRenderTargets(2, outs, nullptr);
    context->Draw(3, 0);
    ID3D11ShaderResourceView* none[2]{};
    context->PSSetShaderResources(0, 2, none);
    if (sharpen) {
        TaaConstants k = c; k.opt[0] = overshoot; k.opt[1] = sharpAmount; k.m[1][3] = knee;
        context->UpdateSubresource(taaConstants.Get(), 0, nullptr, &k, 0, 0);
        ID3D11RenderTargetView* one[2] = {rtv.Get(), nullptr};
        context->OMSetRenderTargets(2, one, nullptr);
        ID3D11ShaderResourceView* hin[2] = {nullptr, h.srv[next].Get()};
        context->PSSetShaderResources(0, 2, hin);
        context->PSSetShader(psSharp.Get(), nullptr, 0);
        context->Draw(3, 0);
        context->PSSetShaderResources(0, 2, none);
    }
    ID3D11RenderTargetView* noRt[2]{};
    context->OMSetRenderTargets(2, noRt, nullptr);
    context1->SwapDeviceContextState(previous.Get(), nullptr);
    h.cur = next; h.valid = true; h.view = view;
    ++temporalPasses;
    const DWORD now = GetTickCount();
    if (!lastReport) lastReport = now;
    if (now - lastReport >= 10000) {
        Log("eye-aa: passes=%ld temporal=%ld fresh=%ld resets=%ld (last 10 s; alpha %.2f gamma %.2f fxaa %d sharpen %.2f overshoot %.2f knee %.2f (effective, E071) thr %.3f/%.4f)\n",
            applied, temporalPasses, temporalFresh, temporalResets, taaOptions.alpha, taaOptions.gamma, taaOptions.fxaa ? 1 : 0,
            lastSharpAmount, lastOvershoot, lastKnee, fxaaRel, fxaaAbs);
        applied = temporalPasses = temporalFresh = temporalResets = 0; lastReport = now;
    }
    return true;
}

bool ApplyPostGrade(ID3D11DeviceContext* context, ID3D11Texture2D* src, ID3D11Texture2D* dst)
{
    const int colour = vrsettings::ColourBoost();
    const float sharp = !vrsettings::EngineSharpen() && vrsettings::SharpenPercent() > 0
                            ? static_cast<float>(vrsettings::SharpenPercent()) * 0.004f   // gentle sharpening for DLAA (100 % = 0.4)
                            : 0.0f;
    if (colour <= 0 && sharp <= 0.0f) return false;
    if (failed || !context || !src || !dst) return false;
    if (!ready) { if (!Init(context)) { failed = true; return false; } ready = true; }
    D3D11_TEXTURE2D_DESC sdsc{}, ddsc{};
    src->GetDesc(&sdsc); dst->GetDesc(&ddsc);
    if (sdsc.Width != ddsc.Width || sdsc.Height != ddsc.Height || sdsc.SampleDesc.Count != 1) return false;
    if (refused.count(dst)) return false;
    TrimViews(dst);
    auto& rtv = rtvs[dst];
    if (!rtv) {
        if (!(ddsc.BindFlags & D3D11_BIND_RENDER_TARGET) || (!Typeless(ddsc.Format) && Unorm(ddsc.Format) != ddsc.Format)) {
            refused[dst] = true; rtvs.erase(dst); return false;
        }
        D3D11_RENDER_TARGET_VIEW_DESC rv{};
        rv.Format = Unorm(ddsc.Format); rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        if (FAILED(device->CreateRenderTargetView(dst, &rv, &rtv))) { refused[dst] = true; rtvs.erase(dst); return false; }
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
    TaaConstants k{};
    k.opt[0] = 0.0f;   // no overshoot halos over DLAA
    k.opt[1] = sharp;
    k.opt[2] = static_cast<float>(sdsc.Width);
    k.opt[3] = static_cast<float>(sdsc.Height);
    k.m[1][3] = 0.30f; // contrast knee: protect high-contrast edges
    context->UpdateSubresource(taaConstants.Get(), 0, nullptr, &k, 0, 0);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->IASetInputLayout(nullptr);
    context->VSSetShader(vs.Get(), nullptr, 0);
    context->PSSetShader(psSharp.Get(), nullptr, 0);
    ID3D11Buffer* cbs[2] = {constants.Get(), taaConstants.Get()};
    context->PSSetConstantBuffers(0, 2, cbs);
    BindGrade(context);
    ID3D11ShaderResourceView* hin[2] = {nullptr, srv.Get()};
    context->PSSetShaderResources(0, 2, hin);
    context->PSSetSamplers(0, 1, sampler.GetAddressOf());
    context->RSSetState(raster.Get());
    D3D11_VIEWPORT vp{0, 0, static_cast<float>(sdsc.Width), static_cast<float>(sdsc.Height), 0, 1};
    context->RSSetViewports(1, &vp);
    context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    context->OMSetDepthStencilState(nullptr, 0);
    context->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
    context->Draw(3, 0);
    ID3D11ShaderResourceView* none[2]{};
    context->PSSetShaderResources(0, 2, none);
    ID3D11RenderTargetView* noRt{};
    context->OMSetRenderTargets(1, &noRt, nullptr);
    context1->SwapDeviceContextState(previous.Get(), nullptr);
    return true;
}
}
