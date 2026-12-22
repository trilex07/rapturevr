// See eye_depth.h (E074).
#include "eye_depth.h"
#include <Windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#ifndef EYEDEPTH_NO_DUMP
#include "gfx_probe.h"
#endif

using Microsoft::WRL::ComPtr;

namespace eyedepth {
namespace {
constexpr float kNearRef = 0.05f;   // nearness = kNearRef / view depth (m): 1 at 5 cm, 0.025 at 2 m, 0 = sky

const char* kShader = R"(
cbuffer P : register(b0) {
    float4 gTanCur;    // l r u d
    float4 gTanPrev;
    float4 gRel0;      // rows of prev_from_cur (rotation | translation in w)
    float4 gRel1;
    float4 gRel2;
    float2 gSize; float gFar; float gNearRef;
    uint gViz; uint3 gPad;
};
Texture2D<float> gDepth : register(t0);
RWTexture2D<float2> gMv : register(u0);
RWTexture2D<float> gNear : register(u1);
RWTexture2D<unorm float4> gVizOut : register(u2);
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= (uint)gSize.x || id.y >= (uint)gSize.y) return;
    const float lin = abs(gDepth.Load(int3(id.xy, 0)));
    const float2 uv = (float2(id.xy) + 0.5) / gSize;
    const float3 d = float3(lerp(gTanCur.x, gTanCur.y, uv.x), lerp(gTanCur.z, gTanCur.w, uv.y), -1.0);
    const bool sky = !(lin < 0.9999);           // cleared far plane / NaN: infinitely zFar, rotation only
    const float z = max(lin * gFar, 1e-3);
    const float3 p = sky ? d : d * z;
    float3 q = float3(dot(gRel0.xyz, p), dot(gRel1.xyz, p), dot(gRel2.xyz, p));
    if (!sky) q += float3(gRel0.w, gRel1.w, gRel2.w);
    float2 mv = 0;
    if (q.z < -1e-4) {
        const float2 tq = q.xy / -q.z;
        const float2 uvp = float2((tq.x - gTanPrev.x) / (gTanPrev.y - gTanPrev.x), (gTanPrev.z - tq.y) / (gTanPrev.z - gTanPrev.w));
        mv = (uvp - uv) * gSize;
    }
    const float n = sky ? 0.0 : saturate(gNearRef / z);
    gMv[id.xy] = mv;
    gNear[id.xy] = n;
    if (gViz) gVizOut[id.xy] = float4(sqrt(n), saturate(0.5 + mv.x / 64.0), saturate(0.5 + mv.y / 64.0), 1.0);
}
)";

struct Cand { ComPtr<ID3D11Texture2D> tex; bool found{}; unsigned seen{}; };
struct Out { ComPtr<ID3D11Texture2D> mv, nearTex, viz; ComPtr<ID3D11UnorderedAccessView> mvU, nearU, vizU; };

struct State {
    std::filesystem::path log;
    bool configured{}, enabled{}, dlssConsumer{}, disabled{};
    unsigned targetIndex{};
    float depthScale{1.f};
    unsigned dumpMax{}, dumpSeconds{4}, dumps{}; ULONGLONG lastDump{};
    ID3D11DeviceContext* context{};   // immediate context of the target hook (not owned)
    int eye{-1};
    Cand cand[2];
    ComPtr<ID3D11Texture2D> copy[2];
    bool copied[2]{};
    bool held{}, directRight{};
    unsigned borrowedCount{};
    ComPtr<ID3D11Texture2D> borrowed;
    // shader
    bool shaderTried{};
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11ComputeShader> cs;
    ComPtr<ID3D11Buffer> cb;
    Out out[2]; UINT outW{}, outH{};
    ComPtr<ID3D11ShaderResourceView> srv[2]; ID3D11Texture2D* srvOf[2]{};
    bool built{};
    // census of the first stereo frames: R32 targets bound in an eye
    unsigned censusFrames{}, censusLines{};
    // per report
    unsigned frames{}, takenOk{}, noLeft{}, noRight{}, sizeMismatch{}, builds{};
    UINT lastW{}, lastH{}; DXGI_FORMAT lastFmt{};
    // GPU time of right-eye depth copy + both motion passes (TakeFrame .. Build), read back a few frames later
    struct Timer { ComPtr<ID3D11Query> dis, t0, t1; bool pending{}; };
    Timer timers[4]; unsigned timerNext{}; int open{-1};
    double gpuSum{}, gpuMax{}; unsigned gpuN{};
    bool foreignLogged{};
} s;

void Log(const char* format, ...)
{
    FILE* file{};
    if (s.log.empty() || _wfopen_s(&file, s.log.c_str(), L"a") || !file) return;
    va_list args; va_start(args, format); vfprintf(file, format, args); va_end(args); fclose(file);
}

bool SameDevice(ID3D11DeviceContext* a, ID3D11DeviceContext* b)
{
    if (!a || !b) return false;
    if (a == b) return true;
    ComPtr<ID3D11Device> da, db;
    a->GetDevice(&da);
    b->GetDevice(&db);
    return da && db && da.Get() == db.Get();
}

bool CheckOwnerDevice(ID3D11DeviceContext* context)
{
    if (!context) return false;
    if (s.context && !SameDevice(s.context, context)) {
        if (!s.foreignLogged) {
            s.foreignLogged = true;
            Log("eye-depth: ignored foreign-device context call\n");
        }
        return false;
    }
    if (s.device) {
        ComPtr<ID3D11Device> d;
        context->GetDevice(&d);
        if (!d || d.Get() != s.device.Get()) {
            if (!s.foreignLogged) {
                s.foreignLogged = true;
                Log("eye-depth: ignored foreign-device context call\n");
            }
            return false;
        }
    }
    if (!s.context) s.context = context;
    return true;
}

void TimePoll(ID3D11DeviceContext* context)
{
    for (auto& t : s.timers) {
        if (!t.pending) continue;
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{}; UINT64 a{}, b{};
        HRESULT hr = context->GetData(t.dis.Get(), &dj, sizeof dj, D3D11_ASYNC_GETDATA_DONOTFLUSH);
        if (hr == S_FALSE) continue;
        if (FAILED(hr)) { t.pending = false; continue; }
        hr = context->GetData(t.t0.Get(), &a, sizeof a, D3D11_ASYNC_GETDATA_DONOTFLUSH);
        if (hr == S_FALSE) continue;
        if (FAILED(hr)) { t.pending = false; continue; }
        hr = context->GetData(t.t1.Get(), &b, sizeof b, D3D11_ASYNC_GETDATA_DONOTFLUSH);
        if (hr == S_FALSE) continue;
        if (FAILED(hr)) { t.pending = false; continue; }
        t.pending = false;
        if (dj.Disjoint || !dj.Frequency || b < a) continue;
        const double ms = static_cast<double>(b - a) * 1000.0 / static_cast<double>(dj.Frequency);
        s.gpuSum += ms; ++s.gpuN; if (ms > s.gpuMax) s.gpuMax = ms;
    }
}

void TimeEnd(ID3D11DeviceContext* context)
{
    if (s.open < 0) return;
    auto& t = s.timers[s.open];
    context->End(t.t1.Get()); context->End(t.dis.Get());
    t.pending = true; s.open = -1;
}

void TimeBegin(ID3D11DeviceContext* context)
{
    TimeEnd(context);
    TimePoll(context);
    auto& t = s.timers[s.timerNext];
    if (t.pending) return;   // still in flight: skip this frame's measurement
    if (!t.dis) {
        ComPtr<ID3D11Device> device; context->GetDevice(&device);
        D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT, 0}, ts{D3D11_QUERY_TIMESTAMP, 0};
        if (!device || FAILED(device->CreateQuery(&q, &t.dis)) || FAILED(device->CreateQuery(&ts, &t.t0)) || FAILED(device->CreateQuery(&ts, &t.t1))) { t = {}; return; }
    }
    context->Begin(t.dis.Get()); context->End(t.t0.Get());
    s.open = static_cast<int>(s.timerNext); s.timerNext = (s.timerNext + 1) % 4;
}

bool R32(DXGI_FORMAT f) { return f == DXGI_FORMAT_R32_FLOAT || f == DXGI_FORMAT_R32_TYPELESS; }

bool EnsureCopy(int eye, ID3D11Texture2D* src)
{
    D3D11_TEXTURE2D_DESC d{}; src->GetDesc(&d);
    if (s.copy[eye]) {
        D3D11_TEXTURE2D_DESC c{}; s.copy[eye]->GetDesc(&c);
        if (c.Width == d.Width && c.Height == d.Height && c.Format == d.Format) return true;
        s.copy[eye].Reset();
    }
    ComPtr<ID3D11Device> device; src->GetDevice(&device);
    D3D11_TEXTURE2D_DESC k{};
    k.Width = d.Width; k.Height = d.Height; k.MipLevels = 1; k.ArraySize = 1; k.Format = d.Format; k.SampleDesc.Count = 1;
    k.Usage = D3D11_USAGE_DEFAULT; k.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (d.MipLevels != 1 || d.ArraySize != 1 || d.SampleDesc.Count != 1 || !device || FAILED(device->CreateTexture2D(&k, nullptr, &s.copy[eye]))) {
        Log("eye-depth: copy of eye %d target %ux%u fmt %d mips %u array %u samples %u not created; motion off\n", eye, d.Width, d.Height,
            static_cast<int>(d.Format), d.MipLevels, d.ArraySize, d.SampleDesc.Count);
        s.disabled = true; return false;
    }
    return true;
}

void CopyEye(int eye)
{
    if (s.copied[eye] || !s.cand[eye].found || !s.context) return;
    if (!EnsureCopy(eye, s.cand[eye].tex.Get())) return;
    s.context->CopyResource(s.copy[eye].Get(), s.cand[eye].tex.Get());
    s.copied[eye] = true;
}

bool EnsureShader(ID3D11Device* device)
{
    if (s.cs && s.device.Get() == device) return true;
    if (s.shaderTried && s.device.Get() == device) return false;
    s.shaderTried = true; s.device = device;
    HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    using CompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);
    auto compile = compiler ? reinterpret_cast<CompileFn>(GetProcAddress(compiler, "D3DCompile")) : nullptr;
    if (!compile) { Log("eye-depth: d3dcompiler_47.dll not available; motion off\n"); s.disabled = true; return false; }
    ComPtr<ID3DBlob> blob, err;
    if (FAILED(compile(kShader, std::strlen(kShader), "eye_mv", nullptr, nullptr, "main", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err)) ||
        FAILED(device->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &s.cs))) {
        Log("eye-depth: shader failed: %s; motion off\n", err ? static_cast<const char*>(err->GetBufferPointer()) : "create");
        s.disabled = true; return false;
    }
    D3D11_BUFFER_DESC b{}; b.ByteWidth = 112; b.Usage = D3D11_USAGE_DEFAULT; b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(device->CreateBuffer(&b, nullptr, &s.cb))) { Log("eye-depth: constant buffer failed; motion off\n"); s.cs.Reset(); s.disabled = true; return false; }
    return true;
}

bool EnsureOut(ID3D11Device* device, UINT w, UINT h)
{
    if (s.out[0].mv && s.outW == w && s.outH == h) return true;
    for (auto& o : s.out) o = Out{};
    for (auto& o : s.out) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        d.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
        d.Format = DXGI_FORMAT_R16G16_FLOAT;
        if (FAILED(device->CreateTexture2D(&d, nullptr, &o.mv))) {
            d.MiscFlags = 0;
            if (FAILED(device->CreateTexture2D(&d, nullptr, &o.mv))) return false;
        }
        if (FAILED(device->CreateUnorderedAccessView(o.mv.Get(), nullptr, &o.mvU))) return false;
        d.Format = DXGI_FORMAT_R32_FLOAT;
        d.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
        if (FAILED(device->CreateTexture2D(&d, nullptr, &o.nearTex))) {
            d.MiscFlags = 0;
            if (FAILED(device->CreateTexture2D(&d, nullptr, &o.nearTex))) return false;
        }
        if (FAILED(device->CreateUnorderedAccessView(o.nearTex.Get(), nullptr, &o.nearU))) return false;
        d.MiscFlags = 0;
        if (s.dumpMax) {
            d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            if (FAILED(device->CreateTexture2D(&d, nullptr, &o.viz)) || FAILED(device->CreateUnorderedAccessView(o.viz.Get(), nullptr, &o.vizU))) return false;
        }
    }
    s.outW = w; s.outH = h;
    Log("eye-depth: motion outputs %ux%u (R16G16F motion + R32F nearness per eye%s)\n", w, h, s.dumpMax ? ", diagnostic RGBA8" : "");
    return true;
}

// prev_from_cur = Rp^T [Rc | pc - pp] in double; rot[3*c + r] = column c, row r.
void Relative(const Camera& cur, const Camera& prev, float rel[12])
{
    double rc[3][3], rp[3][3];
    for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) { rc[r][c] = cur.rot[3 * c + r]; rp[r][c] = prev.rot[3 * c + r]; }
    const double dp[3] = {static_cast<double>(cur.pos[0]) - prev.pos[0], static_cast<double>(cur.pos[1]) - prev.pos[1], static_cast<double>(cur.pos[2]) - prev.pos[2]};
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            double v = 0;
            for (int k = 0; k < 3; ++k) v += rp[k][r] * rc[k][c];
            rel[4 * r + c] = static_cast<float>(v);
        }
        double t = 0;
        for (int k = 0; k < 3; ++k) t += rp[k][r] * dp[k];
        rel[4 * r + 3] = static_cast<float>(t);
    }
}
}

void Configure(const std::filesystem::path& log)
{
    s.log = log;
    const auto ini = log.parent_path() / L"RaptureVR.ini";
    s.enabled = GetPrivateProfileIntW(L"RaptureVR", L"XrFrameGenMotion", 0, ini.c_str()) != 0;
    s.directRight = GetPrivateProfileIntW(L"RaptureVR", L"XrDirectRightDepth", 0, ini.c_str()) == 1;
    s.targetIndex = GetPrivateProfileIntW(L"RaptureVR", L"XrFrameGenMotionTarget", 0, ini.c_str());
    if (s.targetIndex > 8) s.targetIndex = 0;
    wchar_t v[16]{};
    GetPrivateProfileStringW(L"RaptureVR", L"XrFrameGenMotionDepthScale", L"1.0", v, 16, ini.c_str());
    const double ds = _wtof(v);
    s.depthScale = static_cast<float>(ds > 0.05 && ds < 20 ? ds : 1.0);
    s.dumpMax = GetPrivateProfileIntW(L"RaptureVR", L"XrFrameGenMotionDump", 0, ini.c_str());
    if (s.dumpMax > 40) s.dumpMax = 40;
    const UINT sec = GetPrivateProfileIntW(L"RaptureVR", L"XrFrameGenMotionDumpSeconds", 4, ini.c_str());
    s.dumpSeconds = sec < 1 ? 1 : sec > 120 ? 120 : sec;
    s.configured = true;
    Log("eye-depth: configured XrFrameGenMotion=%d (per-eye $ZTarget -> camera motion vectors for txfg), target index %u, depth scale %.2f, dump %u every %u s\n",
        s.enabled ? 1 : 0, s.targetIndex, s.depthScale, s.dumpMax, s.dumpSeconds);
}

bool Enabled() { return s.configured && (s.enabled || s.dlssConsumer) && !s.disabled; }
bool MotionForFrameGen() { return s.configured && s.enabled && !s.disabled; }
void SetDlssConsumer(bool on) { s.dlssConsumer = on; }

void OnEye(int eye)
{
    if (!Enabled() || eye < 0 || eye > 1) return;
    if (eye == 1 && s.eye == 0) CopyEye(0);   // the left eye's scene is complete; the right eye reuses its targets
    if (eye == 0 && s.eye == 1) {             // a new frame without TakeFrame (menu, no submit): start over
        s.copied[0] = s.copied[1] = false;
        for (auto& c : s.cand) { c.found = false; c.seen = 0; }
    }
    if (eye != s.eye) { s.cand[eye].found = false; s.cand[eye].seen = 0; }
    s.eye = eye;
}

void OnTargets(ID3D11DeviceContext* context, unsigned count, ID3D11RenderTargetView* const* views, ID3D11DepthStencilView* depth)
{
    // E074 L2 census (e61-census1, e74-truth1): the eye's $ZTarget (R32F, eye size) is cleared, then written by ONE
    // fullscreen draw after the G-buffer pass with no depth-stencil bound - so any slot, with or without a DSV.
    if (!Enabled() || s.eye < 0 || !count || !views || count > D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT) return;
    Cand& c = s.cand[s.eye];
    if (c.found) return;
    for (unsigned slot = 0; slot < count; ++slot) {
        if (!views[slot]) continue;
        ComPtr<ID3D11Resource> res; views[slot]->GetResource(&res);
        ComPtr<ID3D11Texture2D> tex;
        if (!res || FAILED(res.As(&tex))) continue;
        D3D11_TEXTURE2D_DESC d{}; tex->GetDesc(&d);
        if (!R32(d.Format) || d.Width < 512 || d.Height < 512 || d.MipLevels != 1 || d.ArraySize != 1) continue;
        if (s.censusFrames < 3 && s.censusLines++ < 12)
            Log("eye-depth: census eye %d R32 target #%u %p %ux%u fmt %d slot %u of %u, DSV %s\n", s.eye, c.seen, static_cast<void*>(tex.Get()), d.Width, d.Height,
                static_cast<int>(d.Format), slot, count, depth ? "bound" : "none");
        if (c.seen++ < s.targetIndex) continue;
        c.tex = tex; c.found = true;
        s.context = context;
        s.lastW = d.Width; s.lastH = d.Height; s.lastFmt = d.Format;
        return;
    }
}

// The left Z target is reused by the game. Only the completed right eye can be read in place.
// Never unbind a game output to make this work. Retain the snapshot path for every uncertain case.
static bool BorrowRight(ID3D11DeviceContext* context, const D3D11_TEXTURE2D_DESC& d)
{
    if (context != s.context || context->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE ||
        d.SampleDesc.Count != 1 || d.MipLevels != 1 || d.ArraySize != 1 || !R32(d.Format) ||
        !(d.BindFlags & D3D11_BIND_SHADER_RESOURCE) ||
        (d.BindFlags & (D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_DEPTH_STENCIL))) return false;
    auto* tex = s.cand[1].tex.Get();
    ID3D11RenderTargetView* outputs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
    context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, outputs, nullptr);
    bool writing = false;
    for (auto* view : outputs) {
        if (!view) continue;
        ComPtr<ID3D11Resource> target;
        view->GetResource(&target);
        writing |= target.Get() == tex;
        view->Release();
    }
    if (writing) return false;
    ComPtr<ID3D11Device> device;
    context->GetDevice(&device);
    D3D11_SHADER_RESOURCE_VIEW_DESC view{};
    view.Format = DXGI_FORMAT_R32_FLOAT;
    view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    view.Texture2D.MipLevels = 1;
    ComPtr<ID3D11ShaderResourceView> srv;
    if (!device || FAILED(device->CreateShaderResourceView(tex, &view, &srv))) return false;
    s.srv[1] = srv;
    s.srvOf[1] = tex;
    s.borrowed = tex;
    ++s.borrowedCount;
    return true;
}

static void EndBorrow()
{
    if (!s.borrowed) return;
    s.srv[1].Reset();
    s.srvOf[1] = nullptr;
    s.borrowed.Reset();
    s.held = false;
}

bool TakeFrame(ID3D11DeviceContext* context, unsigned width, unsigned height, bool immediateBuild)
{
    EndBorrow();
    if (!CheckOwnerDevice(context)) return false;
    s.held = false;
    if (!Enabled()) return false;
    ++s.frames;
    TimeBegin(context);
    bool ok = false;
    if (!s.copied[0]) ++s.noLeft;
    else if (!s.cand[1].found) ++s.noRight;
    else {
        D3D11_TEXTURE2D_DESC d{}; s.cand[1].tex->GetDesc(&d);
        if (d.Width != width || d.Height != height) ++s.sizeMismatch;
        else if (immediateBuild && s.directRight && BorrowRight(context, d)) ok = true;
        else { CopyEye(1); ok = s.copied[1]; }
    }
    if (s.censusFrames < 3 && (s.cand[0].seen || s.cand[1].seen)) {
        Log("eye-depth: census frame %u: eye targets seen L %u R %u, left copied %d, right found %d, image %ux%u -> %s\n", s.censusFrames,
            s.cand[0].seen, s.cand[1].seen, s.copied[0] ? 1 : 0, s.cand[1].found ? 1 : 0, width, height, ok ? "depth held" : "no depth");
        ++s.censusFrames;
    }
    s.copied[0] = s.copied[1] = false;
    for (auto& c : s.cand) { c.found = false; c.seen = 0; c.tex.Reset(); }
    s.eye = -1;
    if (ok) ++s.takenOk;
    else if (s.open >= 0) {   // nothing to measure this frame
        auto& t = s.timers[s.open];
        context->End(t.t1.Get()); context->End(t.dis.Get()); s.open = -1;
    }
    s.held = ok;
    return ok;
}

void DiscardTiming(ID3D11DeviceContext* context)
{
    EndBorrow();
    if (s.open < 0 || !CheckOwnerDevice(context)) return;
    auto& t = s.timers[s.open];
    context->End(t.t1.Get()); context->End(t.dis.Get()); s.open = -1;
}

ID3D11Texture2D* Depth(int eye)
{
    if (!s.held || eye < 0 || eye >= 2) return nullptr;
    return eye == 1 && s.borrowed ? s.borrowed.Get() : s.copy[eye].Get();
}

bool Build(ID3D11DeviceContext* context, ID3D11Texture2D* const depth[2], float zFar, const Camera cur[2], const Camera prev[2],
           ID3D11Texture2D* motion[2], ID3D11Texture2D* nearness[2])
{
    struct BorrowScope {
        ID3D11DeviceContext* context;
        ~BorrowScope() {
            if (s.borrowed && s.open >= 0) DiscardTiming(context);
            EndBorrow();
        }
    } borrowScope{context};
    if (!CheckOwnerDevice(context) || !depth || !depth[0] || !depth[1] || !(zFar > 0)) return false;
    ComPtr<ID3D11Device> device; context->GetDevice(&device);
    if (!device || !EnsureShader(device.Get())) return false;
    D3D11_TEXTURE2D_DESC d{}; depth[0]->GetDesc(&d);
    if (!EnsureOut(device.Get(), d.Width, d.Height)) { Log("eye-depth: motion outputs not created; motion off\n"); s.disabled = true; return false; }
    for (int e = 0; e < 2; ++e) {
        if (s.srv[e] && s.srvOf[e] == depth[e]) continue;
        s.srv[e].Reset(); s.srvOf[e] = nullptr;
        D3D11_TEXTURE2D_DESC k{}; depth[e]->GetDesc(&k);
        if (k.Width != d.Width || k.Height != d.Height) return false;
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};
        v.Format = DXGI_FORMAT_R32_FLOAT; v.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; v.Texture2D.MipLevels = 1;
        if (FAILED(device->CreateShaderResourceView(depth[e], &v, &s.srv[e]))) { Log("eye-depth: depth view failed; motion off\n"); s.disabled = true; return false; }
        s.srvOf[e] = depth[e];
    }
    // caller's compute state
    ComPtr<ID3D11ComputeShader> oldCs; context->CSGetShader(&oldCs, nullptr, nullptr);
    ComPtr<ID3D11ShaderResourceView> oldSrv; context->CSGetShaderResources(0, 1, &oldSrv);
    ID3D11UnorderedAccessView* oldUav[3]{}; context->CSGetUnorderedAccessViews(0, 3, oldUav);
    ComPtr<ID3D11Buffer> oldCb; context->CSGetConstantBuffers(0, 1, &oldCb);

    const bool viz = s.dumpMax && s.dumps < s.dumpMax;
    context->CSSetShader(s.cs.Get(), nullptr, 0);
    for (int e = 0; e < 2; ++e) {
        float c[28]{};
        for (int i = 0; i < 4; ++i) { c[i] = cur[e].tan[i]; c[4 + i] = prev[e].tan[i]; }
        Relative(cur[e], prev[e], c + 8);
        c[20] = static_cast<float>(d.Width); c[21] = static_cast<float>(d.Height); c[22] = zFar * s.depthScale; c[23] = kNearRef;
        UINT flag = viz && e == 0 ? 1u : 0u; std::memcpy(&c[24], &flag, 4);
        context->UpdateSubresource(s.cb.Get(), 0, nullptr, c, 0, 0);
        ID3D11Buffer* cb = s.cb.Get(); context->CSSetConstantBuffers(0, 1, &cb);
        ID3D11ShaderResourceView* sv = s.srv[e].Get(); context->CSSetShaderResources(0, 1, &sv);
        ID3D11UnorderedAccessView* u[3]{s.out[e].mvU.Get(), s.out[e].nearU.Get(), s.out[e].vizU.Get()};
        context->CSSetUnorderedAccessViews(0, 3, u, nullptr);
        context->Dispatch((d.Width + 7) / 8, (d.Height + 7) / 8, 1);
        motion[e] = s.out[e].mv.Get(); nearness[e] = s.out[e].nearTex.Get();
    }
    ID3D11ShaderResourceView* nullSrv{}; context->CSSetShaderResources(0, 1, &nullSrv);
    ID3D11UnorderedAccessView* nullU[3]{}; context->CSSetUnorderedAccessViews(0, 3, nullU, nullptr);
    context->CSSetShader(oldCs.Get(), nullptr, 0);
    ID3D11ShaderResourceView* os = oldSrv.Get(); context->CSSetShaderResources(0, 1, &os);
    context->CSSetUnorderedAccessViews(0, 3, oldUav, nullptr);
    for (auto* u : oldUav) if (u) u->Release();
    ID3D11Buffer* ocb = oldCb.Get(); context->CSSetConstantBuffers(0, 1, &ocb);
    TimeEnd(context);
    s.built = true; ++s.builds;
    return true;
}

void MaybeDump(ID3D11DeviceContext* context, const char* tag)
{
    if (!s.built || !s.dumpMax || s.dumps >= s.dumpMax || !s.out[0].viz) return;
    const ULONGLONG now = GetTickCount64();
    if (s.lastDump && now - s.lastDump < 1000ull * s.dumpSeconds) return;
    s.lastDump = now; ++s.dumps;
    wchar_t name[128];
    swprintf_s(name, L"eyemv-%lu-%llu-%hs-left.bmp", GetCurrentProcessId(), now, tag ? tag : "");
#ifndef EYEDEPTH_NO_DUMP
    const bool ok = gfx::SaveTextureBmp(context, s.out[0].viz.Get(), name);
#else
    const bool ok = false; (void)context;
#endif
    Log("eye-depth: dump %u/%u %ls%s (R = sqrt nearness, G/B = 0.5 + motion x/y / 64 px)\n", s.dumps, s.dumpMax, name, ok ? "" : " SAVE FAILED");
}

void Report()
{
    if (!s.configured || (!s.enabled && !s.dlssConsumer && !s.frames)) return;
    if (!s.frames && !s.disabled) return;
    Log("eye-depth: frames=%u depth held=%u (no left copy %u, no right target %u, size mismatch %u) builds=%u target %ux%u fmt %d; "
        "GPU right-eye depth + 2 motion passes mean/max %.3f/%.3f ms (n=%u; direct right=%u)%s\n", s.frames, s.takenOk,
        s.noLeft, s.noRight, s.sizeMismatch, s.builds, s.lastW, s.lastH, static_cast<int>(s.lastFmt), s.gpuN ? s.gpuSum / s.gpuN : 0.0, s.gpuMax, s.gpuN, s.borrowedCount,
        s.disabled ? " DISABLED" : "");
    s.frames = s.takenOk = s.noLeft = s.noRight = s.sizeMismatch = s.builds = 0;
    s.gpuSum = s.gpuMax = 0; s.gpuN = s.borrowedCount = 0;
}

void ReferenceMotion(float lin, float zFar, const Camera& cur, const Camera& prev, unsigned width, unsigned height, float x, float y,
                     float& mvx, float& mvy, float& nearness)
{
    float rel[12]; Relative(cur, prev, rel);
    const float u = (x + 0.5f) / width, v = (y + 0.5f) / height;
    const float dx = cur.tan[0] + (cur.tan[1] - cur.tan[0]) * u, dy = cur.tan[2] + (cur.tan[3] - cur.tan[2]) * v;
    const bool sky = !(std::fabs(lin) < 0.9999f);
    const float z = std::fmax(std::fabs(lin) * zFar, 1e-3f);
    const float p[3] = {sky ? dx : dx * z, sky ? dy : dy * z, sky ? -1.f : -z};
    float q[3];
    for (int r = 0; r < 3; ++r) q[r] = rel[4 * r] * p[0] + rel[4 * r + 1] * p[1] + rel[4 * r + 2] * p[2] + (sky ? 0.f : rel[4 * r + 3]);
    mvx = mvy = 0;
    if (q[2] < -1e-4f) {
        const float tx = q[0] / -q[2], ty = q[1] / -q[2];
        mvx = ((tx - prev.tan[0]) / (prev.tan[1] - prev.tan[0]) - u) * width;
        mvy = ((prev.tan[2] - ty) / (prev.tan[2] - prev.tan[3]) - v) * height;
    }
    nearness = sky ? 0.f : std::fmin(1.f, kNearRef / z);
}
}
