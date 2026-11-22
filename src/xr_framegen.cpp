// See xr_framegen.h (E066).
#include "xr_framegen.h"
#include "vr_settings.h"

#ifdef RAPTURE_TXFG
#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <txfg/txfg.h>
#include "foveation.h"
#include "gfx_probe.h"
#include "prompt_draw.h"
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#endif

namespace xrfg {
#ifndef RAPTURE_TXFG
void Configure(const std::filesystem::path&) {}
bool Compiled() { return false; }
bool Wanted() { return false; }
bool Synthesize(ID3D11DeviceContext*, const Input&, Output& out) { out = Output{}; return false; }
bool CopyNative(ID3D11DeviceContext*, ID3D11Texture2D* const*) { return false; }
void NoteRepeat() {}
void Report() {}
void Totals(unsigned long long& a, unsigned long long& b, unsigned long long& c) { a = b = c = 0; }
#else
using Microsoft::WRL::ComPtr;
namespace {
struct Window {   // per 10 s report
    unsigned native{}, synthesized{}, fallback{}, repeatOnly{}, resets{}, errors{}, copyFails{};
    unsigned reason[6]{};          // txfg_fallback_reason 0..4, [5] = error
    double gpuSum{}, gpuMax{}; unsigned gpuN{};
    double cpuSum{}, cpuMax{};
    unsigned uiFrames{}, rectSum{}, unbounded{};
    unsigned long long tilesFull{}, tilesReduced{};
    double ratioSum{}; unsigned ratioN{};
    unsigned gazeUv{};
};
struct State {
    std::filesystem::path log;
    bool configured{};
    int uiMode{1};                 // XrFrameGenUi
    bool foveation{true};
    double maxMs{6.0};
    unsigned captureMax{}, captureSeconds{10}, captures{};
    ULONGLONG lastCapture{};
    txfg_context ctx{};
    UINT width{}, height{}; std::int64_t format{};
    ComPtr<ID3D11Texture2D> keep[2][2];   // [slot][eye]: N (cur slot) and N-1 (other slot)
    unsigned cur{};
    bool prevKept{};               // the other slot holds the frame pushed just before this one (for captures)
    std::uint64_t frameId{};
    bool chain{};                  // last push is the frame directly before this one (no repeat-only frame between)
    bool disabled{}; const char* disabledWhy{""};
    unsigned slowStreak{}, errorsTotal{};
    XrPosef prevPose{}; bool havePrev{};
    Window w;
    unsigned long long totNative{}, totSynth{}, totFallback{};
    bool loggedCreate{}, loggedFirst{};
};
State& s = *new State;   // process lifetime

void Log(const char* format, ...)
{
    FILE* file{};
    if (s.log.empty() || _wfopen_s(&file, s.log.c_str(), L"a") || !file) return;
    va_list args; va_start(args, format); vfprintf(file, format, args); va_end(args); fclose(file);
}

// --- small quaternion helpers (x, y, z, w) ---
struct Q { float x, y, z, w; };
Q Of(const XrQuaternionf& q) { return {q.x, q.y, q.z, q.w}; }
Q Conj(Q q) { return {-q.x, -q.y, -q.z, q.w}; }
Q Mul(Q a, Q b)
{
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
void Rotate(Q q, const float v[3], float out[3])
{
    const Q p = Mul(Mul(q, Q{v[0], v[1], v[2], 0.f}), Conj(q));
    out[0] = p.x; out[1] = p.y; out[2] = p.z;
}
float AngleDeg(Q a, Q b)
{
    const float d = std::fabs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w);
    return 2.f * std::acos(d > 1.f ? 1.f : d) * 57.29578f;
}

// Gaze (head VIEW space) -> image uv of each eye. The head orientation is the normalised mean of the two eye
// orientations (canted eyes are turned symmetrically from it, E055); positions do not matter for a direction.
bool GazeUv(const Input& in, int eye, float& u, float& v)
{
    Q a = Of(in.pose[0].orientation), b = Of(in.pose[1].orientation);
    if (a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0) b = {-b.x, -b.y, -b.z, -b.w};
    Q h{a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w};
    const float n = std::sqrt(h.x * h.x + h.y * h.y + h.z * h.z + h.w * h.w);
    if (n < 1e-6f) return false;
    h = {h.x / n, h.y / n, h.z / n, h.w / n};
    float world[3], local[3];
    Rotate(h, in.gaze, world);
    Rotate(Conj(Of(in.pose[eye].orientation)), world, local);
    if (local[2] > -1e-3f) return false;
    const float tx = local[0] / -local[2], ty = local[1] / -local[2];
    const XrFovf& f = in.fov[eye];
    const float l = std::tan(f.angleLeft), r = std::tan(f.angleRight), up = std::tan(f.angleUp), dn = std::tan(f.angleDown);
    if (r - l < 1e-4f || up - dn < 1e-4f) return false;
    u = (tx - l) / (r - l); v = (up - ty) / (up - dn);
    return u >= 0.f && u <= 1.f && v >= 0.f && v <= 1.f;
}

void Disable(const char* why)
{
    if (s.disabled) return;
    s.disabled = true; s.disabledWhy = why;
    Log("xr-fg: frame generation OFF for this session (%s); Quality mode repeats each engine frame (E060)\n", why);
}

bool Create(ID3D11DeviceContext* context, const Input& in)
{
    D3D11_TEXTURE2D_DESC d{};
    in.eye[0]->GetDesc(&d);
    if (s.ctx && s.width == d.Width && s.height == d.Height && s.format == in.format) return true;
    if (s.ctx) { txfg_destroy(s.ctx); s.ctx = nullptr; Log("xr-fg: eye images %ux%u -> %ux%u: context recreated\n", s.width, s.height, d.Width, d.Height); }
    for (auto& slot : s.keep) for (auto& t : slot) t.Reset();
    s.chain = false; s.prevKept = false; s.havePrev = false;
    ComPtr<ID3D11Device> device;
    context->GetDevice(&device);
    if (!device) return false;
    txfg_create_info ci{};
    ci.struct_size = sizeof ci;
    ci.api = TXFG_API_D3D11;
    ci.device = device.Get();
    ci.width = d.Width; ci.height = d.Height;
    ci.color_format = static_cast<uint32_t>(in.format);
    ci.engine = TXFG_ENGINE_NATIVE;
    ci.max_multiplier = 2;
    const txfg_result r = txfg_create(&ci, &s.ctx);
    if (r != TXFG_OK || !s.ctx) {
        Log("xr-fg: txfg_create %ux%u format %lld failed: %s\n", d.Width, d.Height, static_cast<long long>(in.format), txfg_result_string(r));
        s.ctx = nullptr;
        return false;
    }
    D3D11_TEXTURE2D_DESC k = d;
    k.Usage = D3D11_USAGE_DEFAULT; k.BindFlags = D3D11_BIND_SHADER_RESOURCE; k.CPUAccessFlags = 0; k.MiscFlags = 0;
    k.MipLevels = 1; k.ArraySize = 1;
    for (auto& slot : s.keep)
        for (auto& t : slot)
            if (FAILED(device->CreateTexture2D(&k, nullptr, &t))) {
                Log("xr-fg: private eye copy %ux%u fmt %d not created\n", k.Width, k.Height, static_cast<int>(k.Format));
                txfg_destroy(s.ctx); s.ctx = nullptr;
                return false;
            }
    s.width = d.Width; s.height = d.Height; s.format = in.format;
    Log("xr-fg: txfg %s ready %ux%u (images fmt %d, XR fmt %lld), API v%u, ui=%d foveation=%d maxMs=%.1f\n", txfg_engine_name(s.ctx), d.Width, d.Height,
        static_cast<int>(d.Format), static_cast<long long>(in.format), txfg_api_version(), s.uiMode, s.foveation ? 1 : 0, s.maxMs);
    return true;
}

txfg_pose Pose(const XrPosef& p) { return {{p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w}, {p.position.x, p.position.y, p.position.z}}; }
XrPosef Pose(const txfg_pose& p)
{
    XrPosef o{};
    o.orientation = {p.orientation[0], p.orientation[1], p.orientation[2], p.orientation[3]};
    o.position = {p.position[0], p.position[1], p.position[2]};
    return o;
}
txfg_fov Fov(const XrFovf& f) { return {f.angleLeft, f.angleRight, f.angleUp, f.angleDown}; }
XrFovf Fov(const txfg_fov& f) { return {f.angle_left, f.angle_right, f.angle_up, f.angle_down}; }

void Capture(ID3D11DeviceContext* context, const Input& in, const txfg_synth_result& r, const txfg_frame_desc& f)
{
    const ULONGLONG now = GetTickCount64();
    if (s.captures >= s.captureMax || (s.lastCapture && now - s.lastCapture < 1000ull * s.captureSeconds)) return;
    s.lastCapture = now; ++s.captures;
    const DWORD pid = GetCurrentProcessId();
    const wchar_t* eyes[2]{L"left", L"right"};
    bool ok = true;
    for (int e = 0; e < 2; ++e) {
        wchar_t name[128];
        swprintf_s(name, L"fg-%lu-%llu-S-%ls.bmp", pid, now, eyes[e]);
        ok = gfx::SaveTextureBmp(context, in.eye[e], name) && ok;
        swprintf_s(name, L"fg-%lu-%llu-N-%ls.bmp", pid, now, eyes[e]);
        ok = gfx::SaveTextureBmp(context, s.keep[s.cur][e].Get(), name) && ok;
        if (s.prevKept) {
            swprintf_s(name, L"fg-%lu-%llu-P-%ls.bmp", pid, now, eyes[e]);
            ok = gfx::SaveTextureBmp(context, s.keep[s.cur ^ 1][e].Get(), name) && ok;
        }
    }
    char rects[256]{}; size_t at = 0;
    for (unsigned i = 0; i < f.ui_rect_count[0] && at + 32 < sizeof rects; ++i)
        at += static_cast<size_t>(sprintf_s(rects + at, sizeof rects - at, " %u,%u-%u,%u", f.ui_rects[0][i].x0, f.ui_rects[0][i].y0, f.ui_rects[0][i].x1, f.ui_rects[0][i].y1));
    Log("xr-fg: capture %u/%u fg-%lu-%llu-{P,S,N}-{left,right}.bmp saved=%d frames %llu..%llu t=%.2f class=%u ui_used=0x%x rects:%s (synchronous readback, stalls)\n",
        s.captures, s.captureMax, pid, now, ok ? 1 : 0, static_cast<unsigned long long>(r.prev_frame_id), static_cast<unsigned long long>(r.cur_frame_id), r.t,
        r.quality_class, r.ui_used, at ? rects : " none");
    (void)in;
}
}

void Configure(const std::filesystem::path& log)
{
    s.log = log;
    const auto ini = log.parent_path() / L"RaptureVR.ini";
    s.uiMode = static_cast<int>(GetPrivateProfileIntW(L"RaptureVR", L"XrFrameGenUi", 1, ini.c_str()));
    if (s.uiMode < 0 || s.uiMode > 3) s.uiMode = 1;
    s.foveation = GetPrivateProfileIntW(L"RaptureVR", L"XrFrameGenFoveation", 1, ini.c_str()) != 0;
    const UINT ms = GetPrivateProfileIntW(L"RaptureVR", L"XrFrameGenMaxMs", 6, ini.c_str());
    s.maxMs = ms < 1 ? 1.0 : ms > 20 ? 20.0 : static_cast<double>(ms);
    s.captureMax = GetPrivateProfileIntW(L"RaptureVR", L"XrFrameGenCapture", 0, ini.c_str());
    if (s.captureMax > 50) s.captureMax = 50;
    const UINT cs = GetPrivateProfileIntW(L"RaptureVR", L"XrFrameGenCaptureSeconds", 10, ini.c_str());
    s.captureSeconds = cs < 2 ? 2 : cs > 120 ? 120 : cs;
    s.configured = true;
    Log("xr-fg: configured (setting XrFrameGen=%d, ui=%d foveation=%d maxMs=%.0f capture=%u every %u s; txfg API v%u, MIT)\n", vrsettings::FrameGen(), s.uiMode,
        s.foveation ? 1 : 0, s.maxMs, s.captureMax, s.captureSeconds, txfg_api_version());
}

bool Compiled() { return true; }
bool Wanted() { return s.configured && !s.disabled && vrsettings::FrameGen() == 1; }

void NoteRepeat()
{
    if (s.chain) { ++s.w.repeatOnly; s.chain = false; }
}

bool Synthesize(ID3D11DeviceContext* context, const Input& in, Output& out)
{
    out = Output{};
    out.pose[0] = in.pose[0]; out.pose[1] = in.pose[1]; out.fov[0] = in.fov[0]; out.fov[1] = in.fov[1];
    if (!context || !in.eye[0] || !in.eye[1]) return false;
    if (!Create(context, in)) { Disable("txfg context not created"); return false; }
    const XrPosef prior = s.prevPose; const bool havePrior = s.havePrev;
    LARGE_INTEGER t0{}, t1{}, freq{};
    QueryPerformanceFrequency(&freq); QueryPerformanceCounter(&t0);
    s.cur ^= 1u;
    for (int e = 0; e < 2; ++e) context->CopyResource(s.keep[s.cur][e].Get(), in.eye[e]);

    txfg_frame_desc f{};
    f.struct_size = sizeof f;
    f.frame_id = ++s.frameId;
    f.display_time_ns = in.displayTime;
    bool reset = in.reset || !s.chain;
    // Pose jump (teleport, level change, camera cut inside gameplay): more than 0.5 m or 30 deg between engine frames.
    if (!reset && s.havePrev) {
        const float dx = in.pose[0].position.x - s.prevPose.position.x, dy = in.pose[0].position.y - s.prevPose.position.y,
                    dz = in.pose[0].position.z - s.prevPose.position.z;
        if (dx * dx + dy * dy + dz * dz > 0.25f || AngleDeg(Of(in.pose[0].orientation), Of(s.prevPose.orientation)) > 30.f) { reset = true; }
    }
    for (int e = 0; e < 2; ++e) {
        f.color[e] = {in.eye[e], 0, 0};
        f.pose[e] = Pose(in.pose[e]);
        f.fov[e] = Fov(in.fov[e]);
    }
    if (reset) { f.flags |= TXFG_FRAME_RESET; ++s.w.resets; }
    bool unbounded = false;
    if (s.uiMode == 1 || s.uiMode == 2) {
        unsigned short r[TXFG_MAX_UI_RECTS][4]{};
        const unsigned n = promptdraw::TakeUiRects(r, TXFG_MAX_UI_RECTS, unbounded);
        for (int e = 0; e < 2; ++e) {
            f.ui_rect_count[e] = n;
            for (unsigned i = 0; i < n; ++i) f.ui_rects[e][i] = {r[i][0], r[i][1], r[i][2], r[i][3]};
        }
        if (n) { ++s.w.uiFrames; s.w.rectSum += n; }
        if (unbounded) ++s.w.unbounded;
    }
    if (s.uiMode == 2 || s.uiMode == 3) f.ui_flags |= TXFG_UI_DETECT;

    txfg_result r = txfg_push_frame(s.ctx, context, &f);
    if (r < 0) {
        ++s.w.errors; ++s.w.reason[5]; ++s.w.fallback; ++s.totFallback;
        Log("xr-fg: push failed: %s\n", txfg_result_string(r));
        s.chain = false;
        if (++s.errorsTotal >= 3) Disable("txfg errors");
        return false;   // eye[] still holds N
    }
    const bool hadPrev = s.chain && !reset;
    s.chain = true;
    s.prevKept = hadPrev;

    txfg_synth_desc sd{};
    sd.struct_size = sizeof sd;
    sd.t = 0.5f;
    for (int e = 0; e < 2; ++e) sd.out_color[e] = {in.eye[e], 0, 0};
    if (s.foveation && in.foveaMode > 0) {
        sd.foveation.enabled = 1;
        const int ringMode = in.foveaMode == 2 && in.gazeValid ? 2 : 1;
        fovea::RingDegrees(ringMode, sd.foveation.inner_deg, sd.foveation.outer_deg);
        if (ringMode == 2)
            for (int e = 0; e < 2; ++e) {
                float u{}, v{};
                if (GazeUv(in, e, u, v)) { sd.gaze[e] = {1u, TXFG_GAZE_UV, {u, v, 0.f}}; ++s.w.gazeUv; }
            }
    }
    txfg_synth_result res{};
    res.struct_size = sizeof res;
    r = txfg_synthesize(s.ctx, context, &sd, &res);
    QueryPerformanceCounter(&t1);
    const double cpu = (t1.QuadPart - t0.QuadPart) * 1000.0 / freq.QuadPart;
    s.w.cpuSum += cpu; if (cpu > s.w.cpuMax) s.w.cpuMax = cpu;
    if (r < 0) {
        for (int e = 0; e < 2; ++e) context->CopyResource(in.eye[e], s.keep[s.cur][e].Get());   // N back
        ++s.w.errors; ++s.w.reason[5]; ++s.w.fallback; ++s.totFallback;
        Log("xr-fg: synthesize failed: %s\n", txfg_result_string(r));
        s.chain = false;
        if (++s.errorsTotal >= 3) Disable("txfg errors");
        return false;
    }
    if (res.gpu_ms_last >= 0.f) {
        s.w.gpuSum += res.gpu_ms_last; ++s.w.gpuN; if (res.gpu_ms_last > s.w.gpuMax) s.w.gpuMax = res.gpu_ms_last;
        s.slowStreak = res.gpu_ms_last > s.maxMs ? s.slowStreak + 1 : 0;
        if (s.slowStreak >= 30) Disable("GPU cost above XrFrameGenMaxMs for 30 frames");
    }
    s.w.tilesFull += res.tiles_full; s.w.tilesReduced += res.tiles_reduced;
    s.prevPose = in.pose[0]; s.havePrev = true;
    if (r == TXFG_FALLBACK || res.quality_class != TXFG_QUALITY_SYNTHESIZED) {
        // eye[] holds a copy of N (library contract): show N now and once more (the E060 repeat).
        ++s.w.fallback; ++s.totFallback; ++s.w.reason[res.fallback < 5 ? res.fallback : 0];
        return false;
    }
    for (int e = 0; e < 2; ++e) { out.pose[e] = Pose(res.pose[e]); out.fov[e] = Fov(res.fov[e]); }
    out.synthesized = true;
    ++s.w.synthesized; ++s.totSynth;
    // Pose check: S's rotation from N relative to N-1's rotation from N (0.5 expected at t = 0.5).
    if (hadPrev && havePrior) {
        const float toN = AngleDeg(Of(out.pose[0].orientation), Of(in.pose[0].orientation));
        const float step = AngleDeg(Of(prior.orientation), Of(in.pose[0].orientation));
        if (step > 0.05f) { s.w.ratioSum += toN / step; ++s.w.ratioN; }
    }
    if (!s.loggedFirst) {
        s.loggedFirst = true;
        Log("xr-fg: first synthesized frame (frames %llu..%llu, t=%.2f, ui_used=0x%x, tiles full/reduced %u/%u)\n", static_cast<unsigned long long>(res.prev_frame_id),
            static_cast<unsigned long long>(res.cur_frame_id), res.t, res.ui_used, res.tiles_full, res.tiles_reduced);
    }
    if (s.captureMax) Capture(context, in, res, f);
    return true;
}

bool CopyNative(ID3D11DeviceContext* context, ID3D11Texture2D* const eye[2])
{
    if (!context || !eye[0] || !eye[1] || !s.keep[s.cur][0] || !s.keep[s.cur][1]) { ++s.w.copyFails; return false; }
    for (int e = 0; e < 2; ++e) context->CopyResource(eye[e], s.keep[s.cur][e].Get());
    ++s.w.native; ++s.totNative;
    return true;
}

void Report()
{
    if (!s.configured) return;
    Window& w = s.w;
    if (!w.native && !w.synthesized && !w.fallback && !w.repeatOnly && !w.errors) { w = Window{}; return; }
    const unsigned pairs = w.synthesized + w.fallback;
    Log("xr-fg: native=%u synthesized=%u fallback=%u (noPair=%u reset=%u eyeMismatch=%u disabled=%u error=%u) repeatOnly=%u resets=%u copyFails=%u "
        "gpuMs mean/max %.2f/%.2f (n=%u) cpuMs mean/max %.2f/%.2f ui rects frames=%u mean=%.1f unscissored=%u fovea tiles full/reduced %llu/%llu gazeUv=%u poseRatio=%.2f%s%s\n",
        w.native, w.synthesized, w.fallback, w.reason[1], w.reason[2], w.reason[3], w.reason[4], w.reason[5], w.repeatOnly, w.resets, w.copyFails,
        w.gpuN ? w.gpuSum / w.gpuN : 0.0, w.gpuMax, w.gpuN, pairs ? w.cpuSum / pairs : 0.0, w.cpuMax, w.uiFrames, w.uiFrames ? static_cast<double>(w.rectSum) / w.uiFrames : 0.0,
        w.unbounded, w.tilesFull, w.tilesReduced, w.gazeUv, w.ratioN ? w.ratioSum / w.ratioN : 0.0, s.disabled ? " DISABLED: " : "", s.disabled ? s.disabledWhy : "");
    w = Window{};
}

void Totals(unsigned long long& native, unsigned long long& synthesized, unsigned long long& fallback)
{
    native = s.totNative; synthesized = s.totSynth; fallback = s.totFallback;
}
#endif
}
