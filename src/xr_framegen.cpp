// See xr_framegen.h (E066, E068).
#include "xr_framegen.h"
#include "xr_auto_cadence.h"
#include "vr_settings.h"

#ifdef RAPTURE_TXFG
#include <Windows.h>
#include <d3d11.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <txfg/txfg.h>
#if __has_include(<txfg/stereo_delivery.hpp>)
#include <txfg/stereo_delivery.hpp>
#endif
#include "foveation.h"
#include "game_cfg.h"
#include "gfx_probe.h"
#include "prompt_draw.h"
#include "eye_depth.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#endif

namespace xrfg {
#ifndef RAPTURE_TXFG
void Configure(const std::filesystem::path&) {}
bool Compiled() { return false; }
bool Wanted() { return false; }
Next Synthesize(ID3D11DeviceContext*, const Input&, Output& out, int) { out = Output{}; return Next::None; }
bool CopyNative(ID3D11DeviceContext*, ID3D11Texture2D* const*) { return false; }
bool SynthesizeNext(ID3D11DeviceContext*, ID3D11Texture2D* const*, Output& out, XrTime) { out = Output{}; return false; }
bool AutoGapReady(XrTime, XrDuration) { return false; }
bool TakeGpu(double& sumMs, unsigned& frames) { sumMs = 0; frames = 0; return false; }
void NoteRepeat() {}
void TruthStep(ID3D11DeviceContext*, const Input&) {}
bool UpscaleActive() { return false; }
bool Upscale(ID3D11DeviceContext*, ID3D11Texture2D* const*, ID3D11Texture2D* const*, std::int64_t, const XrPosef*, const XrFovf*, XrTime) { return false; }
void Report() {}
void Totals(unsigned long long& a, unsigned long long& b, unsigned long long& c) { a = b = c = 0; }
#else
using Microsoft::WRL::ComPtr;
namespace {
#ifdef RAPTURE_TXFG_REV
constexpr const char* kTxfgRev = RAPTURE_TXFG_REV;   // E068: pinned library checkout (CMake)
#else
constexpr const char* kTxfgRev = "unknown";
#endif
struct Window {   // per 10 s report
    unsigned native{}, synthesized{}, extrap{}, fallback{}, repeatOnly{}, resets{}, errors{}, copyFails{}, turnResets{};
    unsigned reason[6]{};          // txfg_fallback_reason 0..4, [5] = error
    double gpuSum{}, gpuMax{}; unsigned gpuN{};
    double cpuSum{}, cpuMax{}; unsigned cpuN{};
    unsigned uiFrames{}, rectSum{}, unbounded{};
    unsigned long long tilesFull{}, tilesReduced{};
    double ratioSum{}; unsigned ratioN{};
    double posRatioSum{}; unsigned posRatioN{};   // E073: head translation of S from N / N-1 -> N translation
    unsigned gazeUv{};
    unsigned irregular{};          // E070: extrapolation skipped (uneven engine cadence), N shown again
    double tSum{}; unsigned tN{};  // E070: extrapolation t actually used
    unsigned motion{}, motionMissing{}, motionSwitch{}, gameMv{};   // E074: pushes with game motion, without, resets on a switch
};
// Diagnostic capture (XrFrameGenCapture): one set per XrFrameGenCaptureSeconds, saved over three periods.
enum class Cap { Idle, AfterPush, AfterSecond };
struct State {
    std::filesystem::path log;
    bool configured{};
    int uiMode{1};                 // XrFrameGenUi
    bool foveation{true};
    double maxMs{6.0};
    unsigned captureMax{}, captureSeconds{10}, captures{};
    unsigned captureDelay{};       // XrFrameGenCaptureDelay: seconds after the first pushed frame before the first capture
    ULONGLONG firstPush{};
    bool captureUiOnly{};          // XrFrameGenCaptureUi: capture only frames that carry HUD rectangles (subtitles)
    bool verifyCopy{};             // XrFrameGenVerifyCopy: keep the E066 private copy of N only to compare it with copy_newest
    ULONGLONG lastCapture{};
    txfg_context ctx{};
    UINT width{}, height{}; std::int64_t format{};
    UINT renderW{}, renderH{};     // E073 upscaler: pushed image size (= width/height without upscaling)
    float upscaleSharpness{0.f};   // E073 XrUpscaleSharpness (txfg_create_info.upscale_sharpness: 0 default 0.5, < 0 off)
    unsigned upscaled{}, upscaleFails{};   // E073 per report: upscale-only pushes
    ComPtr<ID3D11Texture2D> verify[2][2];   // [slot][eye], only with verifyCopy
    unsigned cur{};
    std::uint64_t frameId{};
    bool chain{};                  // last push is the frame directly before this one (no repeat-only frame between)
    bool pushed{};                 // the newest frame in txfg's history is the one just pushed (copy_newest valid)
    bool disabled{}; const char* disabledWhy{""};
    unsigned slowStreak{}, errorsTotal{};
    XrPosef prevPose{}; bool havePrev{};
    float prevWorldRot[9]{}; bool havePrevWorld{};   // E071 snap-turn reset
    float turnResetDeg{20.f};      // E071 XrFrameGenTurnResetDeg (0 = off)
    bool imageRotation{true};      // E071 XrFrameGenImageRotation (0 -> TXFG_CREATE_NO_IMAGE_ROTATION)
    XrTime prevDisplay{};          // E070: display time of the previous pushed N
    bool extrapGuard{true};        // E070 XrFrameGenExtrapGuard
    float extrapT{1.5f};           // E071c XrFrameGenExtrapT (1.1..1.5): t for an even 2-period cadence (1.25 = damped)
    bool extrapWorldOnly{true};    // E071c XrFrameGenExtrapWorldOnly: TXFG_SYNTH_EXTRAPOLATE_WORLD_ONLY (S keeps N's pose)
    std::atomic<double> gpuTake{0}; std::atomic<unsigned> gpuTakeN{0};   // E070: for TakeGpu
    eyedepth::Camera prevCam[2]{}; bool havePrevCam{};   // E074: eye cameras of the previously pushed frame
    bool prevMotion{};             // E074: the previous push carried game motion (a pair never mixes, see Synthesize)
    // E068 extrapolation: what period k leaves for period k+1
    struct Pending {
        bool armed{};
        txfg_synth_desc sd{};      // foveation/gaze from period k; out_color set in k+1
        XrPosef nPose{}, prior{};  // left-eye pose of N and of N-1 (pose check)
        bool hadPrev{}, havePrior{};
        XrTime nDisplay{}, prevEngineTime{};
        XrDuration step{}, stepAvg{}, flowSpan{}, period{};   // E070: N's display time, smoothed N-1 -> N interval, display period
    } ext;
    // capture in progress
    Cap cap{Cap::Idle}; ULONGLONG capStamp{}; bool capExtrap{}; bool capPrev{};
    txfg_synth_result capRes{}; txfg_frame_desc capFrame{};
    Window w;
    SRWLOCK wLock = SRWLOCK_INIT;
    unsigned long long totNative{}, totSynth{}, totFallback{};
    bool loggedFirst{}, loggedFirstExtrap{};
};
State& s = *new State;   // process lifetime
struct WLock {
    SRWLOCK* l;
    WLock() noexcept : l(&s.wLock) { AcquireSRWLockExclusive(l); }
    ~WLock() { ReleaseSRWLockExclusive(l); }
};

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
    s.ext.armed = false;
    Log("xr-fg: frame generation OFF for this session (%s); Quality mode repeats each engine frame (E060)\n", why);
}

void CountError(const char* what, txfg_result r)
{
    { WLock lk; ++s.w.errors; ++s.w.reason[5]; ++s.w.fallback; ++s.totFallback; }
    Log("xr-fg: %s failed: %s\n", what, txfg_result_string(r));
    s.chain = false;
    if (++s.errorsTotal >= 3) Disable("txfg errors");
}

// Local video memory in use by this process (MB), -1 when DXGI 1.4 is not available. E068: shows the private copies' cost.
double VideoMemoryMb(ID3D11Device* device)
{
    ComPtr<IDXGIDevice> dxgi; ComPtr<IDXGIAdapter> adapter; ComPtr<IDXGIAdapter3> a3;
    if (!device || FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter.As(&a3))) return -1.0;
    DXGI_QUERY_VIDEO_MEMORY_INFO info{};
    if (FAILED(a3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) return -1.0;
    return info.CurrentUsage / (1024.0 * 1024.0);
}

bool Create(ID3D11DeviceContext* context, const Input& in)
{
    D3D11_TEXTURE2D_DESC d{}, rd{};
    in.eye[0]->GetDesc(&d);
    if (in.src[0]) in.src[0]->GetDesc(&rd); else rd = d;
    if (s.ctx && s.width == d.Width && s.height == d.Height && s.renderW == rd.Width && s.renderH == rd.Height && s.format == in.format) return true;
    if (s.ctx) { txfg_destroy(s.ctx); s.ctx = nullptr; Log("xr-fg: eye images %ux%u -> %ux%u (render %ux%u): context recreated\n", s.width, s.height, d.Width, d.Height, rd.Width, rd.Height); }
    for (auto& slot : s.verify) for (auto& t : slot) t.Reset();
    s.chain = false; s.pushed = false; s.havePrev = false; s.havePrevWorld = false; s.ext.armed = false; s.cap = Cap::Idle;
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
    if (!s.imageRotation) ci.flags |= TXFG_CREATE_NO_IMAGE_ROTATION;   // E071: A/B of the library's stick-turn rotation search (07a4151)
    if (rd.Width != d.Width || rd.Height != d.Height) {   // E073 upscaler (API v7): render-size pushes, eye-size history/output
        ci.render_width = rd.Width; ci.render_height = rd.Height; ci.upscale_sharpness = s.upscaleSharpness;
    }
    const txfg_result r = txfg_create(&ci, &s.ctx);
    if (r != TXFG_OK || !s.ctx) {
        Log("xr-fg: txfg_create %ux%u format %lld failed: %s\n", d.Width, d.Height, static_cast<long long>(in.format), txfg_result_string(r));
        s.ctx = nullptr;
        return false;
    }
    // E068: no private copy of N any more (txfg_copy_newest gives it from the library history). Only the diagnostic
    // XrFrameGenVerifyCopy keeps the E066 copies to compare both.
    const double memBefore = VideoMemoryMb(device.Get());
    double memCopies = 0.0;
    if (s.verifyCopy) {
        D3D11_TEXTURE2D_DESC k = d;
        k.Usage = D3D11_USAGE_DEFAULT; k.BindFlags = D3D11_BIND_SHADER_RESOURCE; k.CPUAccessFlags = 0; k.MiscFlags = 0;
        k.MipLevels = 1; k.ArraySize = 1;
        for (auto& slot : s.verify)
            for (auto& t : slot)
                if (FAILED(device->CreateTexture2D(&k, nullptr, &t))) { Log("xr-fg: verify copy not created; XrFrameGenVerifyCopy off\n"); s.verifyCopy = false; }
        if (!s.verifyCopy) for (auto& slot : s.verify) for (auto& t : slot) t.Reset();
        if (s.verifyCopy) {   // make the driver commit them before measuring
            for (auto& slot : s.verify) for (int e = 0; e < 2; ++e) context->CopyResource(slot[e].Get(), in.eye[e]);
            context->Flush();
            memCopies = VideoMemoryMb(device.Get()) - memBefore;
        }
    }
    s.width = d.Width; s.height = d.Height; s.format = in.format; s.renderW = rd.Width; s.renderH = rd.Height;
    if (rd.Width != d.Width) Log("xr-fg: E073 upscaler: render %ux%u -> eye %ux%u (EASU + RCAS, sharpness %.2f%s)\n", rd.Width, rd.Height, d.Width, d.Height,
                                 s.upscaleSharpness, s.upscaleSharpness == 0.f ? " = library default 0.5" : s.upscaleSharpness < 0 ? " = off" : "");
    Log("xr-fg: txfg %s ready %ux%u (images fmt %d, XR fmt %lld), API v%u commit %s, ui=%d foveation=%d maxMs=%.1f, N for the next period from "
        "txfg_copy_newest (no private copy%s); local video memory in use %.0f MB, E066 private copies (4 x eye image) %s %.0f MB\n", txfg_engine_name(s.ctx), d.Width, d.Height, static_cast<int>(d.Format), static_cast<long long>(in.format),
        txfg_api_version(), kTxfgRev, s.uiMode, s.foveation ? 1 : 0, s.maxMs, s.verifyCopy ? "; XrFrameGenVerifyCopy keeps one for comparison" : "", memBefore,
        s.verifyCopy ? "measured" : "computed", s.verifyCopy ? memCopies : 4.0 * d.Width * d.Height * 4 / (1024.0 * 1024.0));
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

// --- captures: N (eye images right after the push), S (synthesized), C (period k+1 image from txfg_copy_newest,
// interpolation only), K (the private copy of N, XrFrameGenVerifyCopy), P (N-1, private copy), N1 (next engine frame).
bool SaveEyes(ID3D11DeviceContext* context, ID3D11Texture2D* const eye[2], const wchar_t* tag)
{
    const wchar_t* eyes[2]{L"left", L"right"};
    bool ok = true;
    for (int e = 0; e < 2; ++e) {
        if (!eye[e]) { ok = false; continue; }
        wchar_t name[128];
        swprintf_s(name, L"fg-%lu-%llu-%ls-%ls.bmp", GetCurrentProcessId(), s.capStamp, tag, eyes[e]);
        ok = gfx::SaveTextureBmp(context, eye[e], name) && ok;
    }
    return ok;
}
void SaveVerify(ID3D11DeviceContext* context, unsigned slot, const wchar_t* tag)
{
    if (!s.verifyCopy || !s.verify[slot][0] || !s.verify[slot][1]) return;
    ID3D11Texture2D* k[2]{s.verify[slot][0].Get(), s.verify[slot][1].Get()};
    SaveEyes(context, k, tag);
}
bool CaptureDue(bool hasUi)
{
    const ULONGLONG now = GetTickCount64();
    if (s.captureUiOnly && !hasUi) return false;
    if (s.firstPush && now - s.firstPush < 1000ull * s.captureDelay) return false;
    return s.captureMax && s.cap == Cap::Idle && s.captures < s.captureMax && (!s.lastCapture || now - s.lastCapture >= 1000ull * s.captureSeconds);
}
void CaptureFinish(ID3D11DeviceContext* context, ID3D11Texture2D* const next[2])
{
    // called at the next push with the eye images of N+1 (before any synthesis writes them)
    SaveEyes(context, next, L"N1");
    const txfg_synth_result& r = s.capRes; const txfg_frame_desc& f = s.capFrame;
    char rects[256]{}; size_t at = 0;
    for (unsigned i = 0; i < f.ui_rect_count[0] && at + 32 < sizeof rects; ++i)
        at += static_cast<size_t>(sprintf_s(rects + at, sizeof rects - at, " %u,%u-%u,%u", f.ui_rects[0][i].x0, f.ui_rects[0][i].y0, f.ui_rects[0][i].x1, f.ui_rects[0][i].y1));
    Log("xr-fg: capture %u/%u fg-%lu-%llu-{%sN,S,%sN1}-{left,right}.bmp %s frames %llu..%llu t=%.2f class=%u ui_used=0x%x rects:%s (synchronous readback, stalls)\n",
        s.captures, s.captureMax, GetCurrentProcessId(), s.capStamp, s.capPrev ? "P," : "", s.capExtrap ? "" : (s.verifyCopy ? "C,K," : "C,"),
        s.capExtrap ? "extrap" : "interp", static_cast<unsigned long long>(r.prev_frame_id), static_cast<unsigned long long>(r.cur_frame_id), r.t, r.quality_class,
        r.ui_used, at ? rects : " none");
    s.cap = Cap::Idle;
}

// E073: rotation angle between two orientations in double, 2 atan2(|v|, |w|) of the relative quaternion. The E066
// float 2 acos(|dot|) loses the small angles of a real head (L4 play10: steps of 0.05-0.3 deg per engine frame -> a dot
// within a few float ulps of 1, rounded or clamped to 0 deg) and read 0.39-0.49 for an exact slerp at t = 0.5.
double AngleDegD(const XrQuaternionf& a, const XrQuaternionf& b)
{
    const double ax = -a.x, ay = -a.y, az = -a.z, aw = a.w;   // conj(a) * b
    const double rx = aw * b.x + ax * b.w + ay * b.z - az * b.y, ry = aw * b.y - ax * b.z + ay * b.w + az * b.x,
                 rz = aw * b.z + ax * b.y - ay * b.x + az * b.w, rw = aw * b.w - ax * b.x - ay * b.y - az * b.z;
    return 2.0 * std::atan2(std::sqrt(rx * rx + ry * ry + rz * rz), std::fabs(rw)) * 57.29577951308232;
}
double DistM(const XrVector3f& a, const XrVector3f& b)
{
    const double dx = static_cast<double>(a.x) - b.x, dy = static_cast<double>(a.y) - b.y, dz = static_cast<double>(a.z) - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}
// Pose check: rotation (and head translation) of S measured from a reference frame, relative to the N-1 -> N step.
void PoseRatio(const XrPosef& sPose, const XrPosef& ref, const XrPosef& n, const XrPosef& prior)
{
    const double step = AngleDegD(prior.orientation, n.orientation);
    const double move = DistM(prior.position, n.position);
    WLock lk;
    if (step > 0.2) { s.w.ratioSum += AngleDegD(sPose.orientation, ref.orientation) / step; ++s.w.ratioN; }
    if (move > 0.002) { s.w.posRatioSum += DistM(sPose.position, ref.position) / move; ++s.w.posRatioN; }
}

void AccountGpu(const txfg_synth_result& res)
{
    if (res.gpu_ms_last >= 0.f) {
        {
            WLock lk;
            s.w.gpuSum += res.gpu_ms_last; ++s.w.gpuN; if (res.gpu_ms_last > s.w.gpuMax) s.w.gpuMax = res.gpu_ms_last;
            s.w.tilesFull += res.tiles_full; s.w.tilesReduced += res.tiles_reduced;
        }
        s.gpuTake.store(s.gpuTake.load() + res.gpu_ms_last); s.gpuTakeN.fetch_add(1);
        s.slowStreak = res.gpu_ms_last > s.maxMs ? s.slowStreak + 1 : 0;
        if (s.slowStreak >= 30) Disable("GPU cost above XrFrameGenMaxMs for 30 frames");
    } else {
        WLock lk;
        s.w.tilesFull += res.tiles_full; s.w.tilesReduced += res.tiles_reduced;
    }
}

// N back into images that may hold anything (failed synthesis): the newest pushed frame from txfg's history.
bool NewestInto(ID3D11DeviceContext* context, ID3D11Texture2D* const eye[2])
{
    if (!s.ctx || !s.pushed) return false;
    const txfg_image out[2]{{eye[0], 0, 0}, {eye[1], 0, 0}};
    const txfg_result r = txfg_copy_newest(s.ctx, context, out, nullptr);
    if (r != TXFG_OK) { CountError("copy_newest", r); return false; }
    return true;
}
}

// E074: both eye cameras of N for the motion-vector pass.
bool MakeCams(const Input& in, eyedepth::Camera cam[2])
{
    if (!in.haveCams || !(in.camFar > 0)) return false;
    for (int e = 0; e < 2; ++e) {
        std::memcpy(cam[e].rot, in.camRot[e], sizeof cam[e].rot);
        std::memcpy(cam[e].pos, in.camPos[e], sizeof cam[e].pos);
        cam[e].tan[0] = std::tan(in.fov[e].angleLeft); cam[e].tan[1] = std::tan(in.fov[e].angleRight);
        cam[e].tan[2] = std::tan(in.fov[e].angleUp); cam[e].tan[3] = std::tan(in.fov[e].angleDown);
    }
    return true;
}

// E074: game motion vectors + nearness of N against the previous pushed frame's cameras (prev = null: N's own cameras,
// zero camera motion). False without depth of this frame or without cameras.
bool MotionOf(ID3D11DeviceContext* context, const Input& in, const eyedepth::Camera* prev, eyedepth::Camera cam[2], ID3D11Texture2D* mv[2], ID3D11Texture2D* nr[2])
{
    D3D11_TEXTURE2D_DESC d{};
    (in.src[0] ? in.src[0] : in.eye[0])->GetDesc(&d);
    const bool depth = eyedepth::TakeFrame(context, d.Width, d.Height);
    if (!depth || !MakeCams(in, cam)) return false;
    ID3D11Texture2D* dep[2]{eyedepth::Depth(0), eyedepth::Depth(1)};
    return eyedepth::Build(context, dep, in.camFar, cam, prev ? prev : cam, mv, nr);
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
    s.verifyCopy = GetPrivateProfileIntW(L"RaptureVR", L"XrFrameGenVerifyCopy", 0, ini.c_str()) != 0;
    s.extrapGuard = GetPrivateProfileIntW(L"RaptureVR", L"XrFrameGenExtrapGuard", 1, ini.c_str()) != 0;
    {   // E071c: XrFrameGenExtrapT as a decimal string (default 1.5), XrFrameGenExtrapWorldOnly (default 1)
        wchar_t tv[16]{};
        GetPrivateProfileStringW(L"RaptureVR", L"XrFrameGenExtrapT", L"1.5", tv, 16, ini.c_str());
        const double t = _wtof(tv);
        s.extrapT = static_cast<float>(t < 1.1 ? 1.1 : t > 1.5 ? 1.5 : t);
        s.extrapWorldOnly = GetPrivateProfileIntW(L"RaptureVR", L"XrFrameGenExtrapWorldOnly", 1, ini.c_str()) != 0;
    }
    s.captureDelay = GetPrivateProfileIntW(L"RaptureVR", L"XrFrameGenCaptureDelay", 0, ini.c_str());
    if (s.captureDelay > 600) s.captureDelay = 600;
    s.captureUiOnly = GetPrivateProfileIntW(L"RaptureVR", L"XrFrameGenCaptureUi", 0, ini.c_str()) != 0;
    const UINT td = GetPrivateProfileIntW(L"RaptureVR", L"XrFrameGenTurnResetDeg", 20, ini.c_str());
    s.turnResetDeg = td > 90 ? 90.f : static_cast<float>(td);
    s.imageRotation = GetPrivateProfileIntW(L"RaptureVR", L"XrFrameGenImageRotation", 1, ini.c_str()) != 0;
    {   // E073 XrUpscaleSharpness (-1 off .. 1; empty = library default 0.5)
        wchar_t sv[16]{};
        GetPrivateProfileStringW(L"RaptureVR", L"XrUpscaleSharpness", L"", sv, 16, ini.c_str());
        if (sv[0]) { const double v = _wtof(sv); s.upscaleSharpness = static_cast<float>(v < -1 ? -1 : v > 1 ? 1 : v); if (s.upscaleSharpness == 0.f) s.upscaleSharpness = -1.f; }
    }
    s.configured = true;
    Log("xr-fg: configured (setting XrFrameGen=%d = %s, ui=%d foveation=%d maxMs=%.0f capture=%u every %u s verifyCopy=%d turnReset=%.0f deg imageRotation=%d extrapT=%.2f extrapWorldOnly=%d; txfg API v%u commit %s, MIT)\n",
        vrsettings::FrameGen(), vrsettings::FrameGen() == 3 ? "Auto" : vrsettings::FrameGen() == 2 ? "extrapolate" : vrsettings::FrameGen() == 1 ? "interpolate t=0.5" : "repeat", s.uiMode,
        s.foveation ? 1 : 0, s.maxMs, s.captureMax, s.captureSeconds, s.verifyCopy ? 1 : 0, s.turnResetDeg, s.imageRotation ? 1 : 0, s.extrapT, s.extrapWorldOnly ? 1 : 0, txfg_api_version(), kTxfgRev);
}

bool Compiled() { return true; }
bool Wanted() { return s.configured && !s.disabled && vrsettings::FrameGen() >= 1; }

void NoteRepeat()
{
    if (s.chain) { { WLock lk; ++s.w.repeatOnly; } s.chain = false; }
    s.ext.armed = false;
}

Next Synthesize(ID3D11DeviceContext* context, const Input& in, Output& out, int cadence)
{
    out = Output{};
    out.eyeWritten = !in.src[0];   // without the upscaler eye[] already holds N
    out.pose[0] = in.pose[0]; out.pose[1] = in.pose[1]; out.fov[0] = in.fov[0]; out.fov[1] = in.fov[1];
    s.ext.armed = false;
    if (!context || !in.eye[0] || !in.eye[1]) return Next::None;
    if (!Create(context, in)) { Disable("txfg context not created"); return Next::None; }
    const bool autoMode = vrsettings::FrameGen() == 3;
    const bool extrap = (vrsettings::FrameGen() == 2 || autoMode) && cadence == 0;   // E081: two-thirds cadence interpolates
    const XrPosef prior = s.prevPose; const bool havePrior = s.havePrev;
    LARGE_INTEGER t0{}, t1{}, freq{};
    QueryPerformanceFrequency(&freq); QueryPerformanceCounter(&t0);
    if (s.cap != Cap::Idle) {
        if (s.cap == Cap::AfterSecond) CaptureFinish(context, in.eye); else s.cap = Cap::Idle;   // incomplete set dropped
    }
    s.cur ^= 1u;
    if (s.verifyCopy && !in.src[0]) for (int e = 0; e < 2; ++e) context->CopyResource(s.verify[s.cur][e].Get(), in.eye[e]);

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
    // E071: snap turn (D028) turns the game world, not the headset pose: the library's image rotation search covers +-15 deg
    // per frame (07a4151), a 30-60 deg step is a discontinuity. Angle between the eye's game-world rotations of N-1 and N.
    if (in.haveWorldRot) {
        if (!reset && s.havePrevWorld && s.turnResetDeg > 0) {
            float tr = 0;
            for (int i = 0; i < 9; ++i) tr += s.prevWorldRot[i] * in.worldRot[i];   // trace(R_prev^T R)
            const float c = (tr - 1.f) * 0.5f;
            const float deg = std::acos(c > 1.f ? 1.f : c < -1.f ? -1.f : c) * 57.29578f;
            if (deg > s.turnResetDeg) { reset = true; WLock lk; ++s.w.turnResets; }
        }
        std::memcpy(s.prevWorldRot, in.worldRot, sizeof s.prevWorldRot); s.havePrevWorld = true;
    } else s.havePrevWorld = false;
    for (int e = 0; e < 2; ++e) {
        f.color[e] = {in.src[e] ? in.src[e] : in.eye[e], 0, 0};   // E073: render-size image with the upscaler
        f.pose[e] = Pose(in.pose[e]);
        f.fov[e] = Fov(in.fov[e]);
    }
    // E074 (XrFrameGenMotion): per-eye depth -> exact camera motion (stick walk translation, turns, head) for the static
    // world. Synth only (Extrap keeps the optical flow). txfg cddf8ea builds the image pyramid only for pushes WITHOUT
    // motion and reads the previous push's stored motion for pairs WITH it, so a pair must never mix: when the
    // availability changes the frame is a history reset (one repeat).
    bool motion = false;
    eyedepth::Camera cam[2]{};
    ID3D11Texture2D* mv[2]{}; ID3D11Texture2D* nr[2]{};
    if (eyedepth::MotionForFrameGen()) {
        if (in.preBuiltTried) {
            MakeCams(in, cam);
            if (in.preBuiltMotion[0] && in.preBuiltMotion[1] && in.preBuiltDepth[0] && in.preBuiltDepth[1]) {
                motion = true;
                for (int e = 0; e < 2; ++e) { mv[e] = in.preBuiltMotion[e]; nr[e] = in.preBuiltDepth[e]; }
            }
        } else {
            motion = MotionOf(context, in, s.havePrevCam && !reset ? s.prevCam : nullptr, cam, mv, nr);
        }
        {
            WLock lk;
            if (motion) ++s.w.motion;
            else ++s.w.motionMissing;
            if (!reset && s.chain && motion != s.prevMotion) { reset = true; ++s.w.motionSwitch; }
        }
        if (motion) for (int e = 0; e < 2; ++e) { f.motion[e] = {mv[e], 0, 0}; f.depth[e] = {nr[e], 0, 0}; }
    }
    if (reset) { f.flags |= TXFG_FRAME_RESET; WLock lk; ++s.w.resets; }
    bool unbounded = false;
    if (s.uiMode == 1 || s.uiMode == 2) {
        unsigned short r[TXFG_MAX_UI_RECTS][4]{};
        const unsigned n = promptdraw::TakeUiRects(r, TXFG_MAX_UI_RECTS, unbounded);
        for (int e = 0; e < 2; ++e) {
            f.ui_rect_count[e] = n;
            for (unsigned i = 0; i < n; ++i) f.ui_rects[e][i] = {r[i][0], r[i][1], r[i][2], r[i][3]};
        }
        WLock lk;
        if (n) { ++s.w.uiFrames; s.w.rectSum += n; }
        if (unbounded) ++s.w.unbounded;
    }
    if (s.uiMode == 2 || s.uiMode == 3) f.ui_flags |= TXFG_UI_DETECT;

    txfg_result r = txfg_push_frame(s.ctx, context, &f);
    if (r < 0) {
        s.pushed = false;
        s.havePrevCam = false; s.chain = false;   // E074: the next push restarts the history
        CountError("push", r);
        return Next::None;   // eye[] still holds N: the E060 repeat
    }
    s.prevMotion = motion;
    s.havePrevCam = motion; if (motion) std::memcpy(s.prevCam, cam, sizeof s.prevCam);
    if (motion && !in.preBuiltTried) eyedepth::MaybeDump(context, "q");
    s.pushed = true;
    if (!s.firstPush) s.firstPush = GetTickCount64();
    const bool hadPrev = s.chain && !reset;
    const XrTime prevDisplay = s.prevDisplay;
    s.chain = true;
    s.prevPose = in.pose[0]; s.havePrev = true; s.prevDisplay = in.displayTime;

    if (cadence == 2) {   // E081: pushed only; this pair (one period apart) is never synthesized
        QueryPerformanceCounter(&t1);
        const double cpuPush = (t1.QuadPart - t0.QuadPart) * 1000.0 / freq.QuadPart;
        { WLock lk; s.w.cpuSum += cpuPush; ++s.w.cpuN; if (cpuPush > s.w.cpuMax) s.w.cpuMax = cpuPush; }
        return Next::None;
    }
    txfg_synth_desc sd{};
    sd.struct_size = sizeof sd;
    sd.t = extrap ? s.extrapT : 0.5f;
    sd.flags = 0;   // API v6: unknown bits are an error; interpolation (Synth) never sets a flag
    // E071c (library API v6, docs/RAPTUREVR_UPDATE.md 3a): extrapolate only the world's motion; S stays in N's camera
    // orientation and result.pose[] = N's poses, so SteamVR alone turns it to the head (E070: the default mode moved
    // B's pixels by the head-rotation flow too and returned an extrapolated pose -> the head turn was applied twice).
    if (extrap && (s.extrapWorldOnly || autoMode)) sd.flags = TXFG_SYNTH_EXTRAPOLATE_WORLD_ONLY;
#ifdef TXFG_SYNTH_RETAIN_NEAR_DEPTH
    if (autoMode) sd.flags |= TXFG_SYNTH_RETAIN_NEAR_DEPTH;
#endif
    if (s.foveation && in.foveaMode > 0) {
        sd.foveation.enabled = 1;
        const int ringMode = in.foveaMode == 2 && in.gazeValid ? 2 : 1;
        fovea::RingDegrees(ringMode, sd.foveation.inner_deg, sd.foveation.outer_deg);
        if (ringMode == 2) {
            unsigned uvCount = 0;
            for (int e = 0; e < 2; ++e) {
                float u{}, v{};
                if (GazeUv(in, e, u, v)) { sd.gaze[e] = {1u, TXFG_GAZE_UV, {u, v, 0.f}}; ++uvCount; }
            }
            if (uvCount) { WLock lk; s.w.gazeUv += uvCount; }
        }
    }
    const bool capture = CaptureDue(f.ui_rect_count[0] > 0);
    if (capture) {
        s.capStamp = GetTickCount64(); s.lastCapture = s.capStamp; ++s.captures; s.capExtrap = extrap; s.capFrame = f; s.capPrev = false;
        SaveEyes(context, in.eye, L"N");
        if (s.verifyCopy && hadPrev) { SaveVerify(context, s.cur ^ 1u, L"P"); s.capPrev = true; }
    }

    if (extrap) {
        // E068: period k shows N itself now (as E060); period k+1 gets S extrapolated from (N-1, N).
        // Use unquantized engine timestamps when available and smooth step across 11/22 ms jitter so GapBlend
        // never spikes to t = 2.00 on uneven native cadence.
        const XrDuration rawDisplayStep = hadPrev && prevDisplay && in.displayTime > prevDisplay ? in.displayTime - prevDisplay : 0;
        const XrDuration rawEngineStep = hadPrev && s.ext.prevEngineTime > 0 && in.engineTime > s.ext.prevEngineTime
            ? in.engineTime - s.ext.prevEngineTime
            : rawDisplayStep;
        s.ext.prevEngineTime = in.engineTime;
        if (!hadPrev || reset || rawEngineStep <= 0) {
            s.ext.stepAvg = 0;
        } else if (in.period > 0 && rawEngineStep >= in.period / 2 && rawEngineStep <= 4 * in.period) {
            s.ext.stepAvg = s.ext.stepAvg > 0 ? (s.ext.stepAvg * 3 + rawEngineStep) / 4 : rawEngineStep;
        }
        s.ext.armed = true; s.ext.sd = sd; s.ext.nPose = in.pose[0]; s.ext.prior = prior; s.ext.hadPrev = hadPrev; s.ext.havePrior = havePrior;
        s.ext.nDisplay = in.displayTime; s.ext.period = in.period;
        s.ext.step = s.ext.stepAvg > 0 ? s.ext.stepAvg : rawEngineStep;
        s.ext.flowSpan = s.ext.step;
#ifdef TXFG_HAS_FLOW_SPAN
        // Smooth admission but never magnify a long pair's displacement.
        if (in.period > 0 && rawEngineStep >= in.period / 2 && rawEngineStep <= 4 * in.period)
            s.ext.flowSpan = txfg::delivery::FlowSpan(rawEngineStep, s.ext.step);
#endif
        if (in.src[0]) out.eyeWritten = NewestInto(context, in.eye);   // E073: period k shows the upscaled N
        QueryPerformanceCounter(&t1);
        const double cpu = (t1.QuadPart - t0.QuadPart) * 1000.0 / freq.QuadPart;
        { WLock lk; s.w.cpuSum += cpu; ++s.w.cpuN; if (cpu > s.w.cpuMax) s.w.cpuMax = cpu; }
        if (capture) s.cap = Cap::AfterPush;
        return Next::Extrapolate;
    }

    for (int e = 0; e < 2; ++e) sd.out_color[e] = {in.eye[e], 0, 0};
    txfg_synth_result res{};
    res.struct_size = sizeof res;
    r = txfg_synthesize(s.ctx, context, &sd, &res);
    QueryPerformanceCounter(&t1);
    const double cpu = (t1.QuadPart - t0.QuadPart) * 1000.0 / freq.QuadPart;
    { WLock lk; s.w.cpuSum += cpu; ++s.w.cpuN; if (cpu > s.w.cpuMax) s.w.cpuMax = cpu; }
    if (r < 0) {
        CountError("synthesize", r);
        out.eyeWritten = NewestInto(context, in.eye);
        if (!out.eyeWritten) Log("xr-fg: N could not be restored after the failed synthesis (images may hold a partial frame)\n");
        return Next::None;
    }
    AccountGpu(res);
    out.eyeWritten = true;   // S, or a copy of N on a fallback (library contract)
    if (r == TXFG_FALLBACK || res.quality_class != TXFG_QUALITY_SYNTHESIZED) {
        // eye[] holds a copy of N (library contract): show N now and once more (the E060 repeat).
        WLock lk;
        if (res.motion_source == TXFG_MOTION_GAME_VECTORS) ++s.w.gameMv;
        ++s.w.fallback; ++s.totFallback; ++s.w.reason[res.fallback < 5 ? res.fallback : 0];
        return Next::None;
    }
    for (int e = 0; e < 2; ++e) { out.pose[e] = Pose(res.pose[e]); out.fov[e] = Fov(res.fov[e]); }
    out.synthesized = true;
    {
        WLock lk;
        if (res.motion_source == TXFG_MOTION_GAME_VECTORS) ++s.w.gameMv;
        ++s.w.synthesized; ++s.totSynth;
    }
    if (hadPrev && havePrior) PoseRatio(out.pose[0], in.pose[0], in.pose[0], prior);   // from N: 0.5 expected
    if (!s.loggedFirst) {
        s.loggedFirst = true;
        Log("xr-fg: first synthesized frame (frames %llu..%llu, t=%.2f, ui_used=0x%x, tiles full/reduced %u/%u)\n", static_cast<unsigned long long>(res.prev_frame_id),
            static_cast<unsigned long long>(res.cur_frame_id), res.t, res.ui_used, res.tiles_full, res.tiles_reduced);
    }
    if (capture) { SaveEyes(context, in.eye, L"S"); s.capRes = res; s.cap = Cap::AfterPush; }
    return Next::Native;
}

bool CopyNative(ID3D11DeviceContext* context, ID3D11Texture2D* const eye[2])
{
    if (!context || !eye[0] || !eye[1] || !NewestInto(context, eye)) { WLock lk; ++s.w.copyFails; return false; }
    { WLock lk; ++s.w.native; ++s.totNative; }
    if (s.cap == Cap::AfterPush && !s.capExtrap) {
        SaveEyes(context, eye, L"C");
        SaveVerify(context, s.cur, L"K");
        s.cap = Cap::AfterSecond;
    }
    return true;
}

bool SynthesizeNext(ID3D11DeviceContext* context, ID3D11Texture2D* const eye[2], Output& out, XrTime displayTime)
{
    out = Output{};
    if (!s.ext.armed || !context || !eye[0] || !eye[1] || !s.ctx) { { WLock lk; ++s.w.copyFails; } s.ext.armed = false; return false; }
    const bool autoMode = vrsettings::FrameGen() == 3;
    if (!autoMode) s.ext.armed = false;
    txfg_synth_desc sd = s.ext.sd;
    if (autoMode) {
        if (xrauto::GapBlend(displayTime, s.ext.nDisplay, s.ext.step, s.ext.period) <= 1.f)
            return NewestInto(context, eye);
        const float rawT = xrauto::GapBlend(displayTime, s.ext.nDisplay, s.ext.flowSpan, s.ext.period);
        if (rawT <= 1.f) return NewestInto(context, eye);
        const float scale = std::clamp((s.extrapT - 1.0f) / 0.5f, 0.2f, 1.0f);
        sd.t = (std::min)(1.60f, 1.0f + (rawT - 1.0f) * scale);
    } else if (s.extrapGuard && s.ext.step > 0 && s.ext.period > 0) {
        // E070 (L4 play8: in Extrap 13 % of the new images came 1 or 3 periods after the previous one when the GPU was
        // over budget): t = 1.5 assumes N-1 -> N took 2 periods and k+1 is one period after N. Use the real cadence;
        // on an uneven one show N again instead of pushing content along a wrong velocity (it snaps back next frame).
        const double gap = static_cast<double>(s.ext.step) / static_cast<double>(s.ext.period);
        const double ahead = displayTime > s.ext.nDisplay ? static_cast<double>(displayTime - s.ext.nDisplay) : static_cast<double>(s.ext.period);
        const double t = 1.0 + ahead / static_cast<double>(s.ext.step);
        if (gap < 1.75 || gap > 2.25 || t > 1.6) {
            { WLock lk; ++s.w.irregular; }
            if (NewestInto(context, eye)) return true;
            { WLock lk; ++s.w.copyFails; }
            return false;
        }
        const double tc = t < 1.2 ? 1.2 : t > 1.5 ? 1.5 : t;
        sd.t = static_cast<float>(1.0 + (tc - 1.0) * (s.extrapT - 1.0) / 0.5);   // E071c: XrFrameGenExtrapT scales the step ahead
    }
    { WLock lk; s.w.tSum += sd.t; ++s.w.tN; }
    LARGE_INTEGER t0{}, t1{}, freq{};
    QueryPerformanceFrequency(&freq); QueryPerformanceCounter(&t0);
    for (int e = 0; e < 2; ++e) sd.out_color[e] = {eye[e], 0, 0};
    txfg_synth_result res{};
    res.struct_size = sizeof res;
    const txfg_result r = txfg_synthesize(s.ctx, context, &sd, &res);
    QueryPerformanceCounter(&t1);
    const double cpu = (t1.QuadPart - t0.QuadPart) * 1000.0 / freq.QuadPart;
    { WLock lk; s.w.cpuSum += cpu; if (cpu > s.w.cpuMax) s.w.cpuMax = cpu; }
    const bool capThis = s.cap == Cap::AfterPush && s.capExtrap;
    if (capThis) s.cap = Cap::Idle;   // the set is kept only for a synthesized S (below)
    if (r < 0) {
        CountError("synthesize (extrapolation)", r);
        if (!NewestInto(context, eye)) { WLock lk; ++s.w.copyFails; return false; }
        return true;   // N again (the E060 repeat)
    }
    AccountGpu(res);
    if (r == TXFG_FALLBACK || res.quality_class != TXFG_QUALITY_SYNTHESIZED) {
        WLock lk; ++s.w.fallback; ++s.totFallback; ++s.w.reason[res.fallback < 5 ? res.fallback : 0];
        return true;   // eye[] holds a copy of N (library contract)
    }
    for (int e = 0; e < 2; ++e) { out.pose[e] = Pose(res.pose[e]); out.fov[e] = Fov(res.fov[e]); }
    out.synthesized = true;
    { WLock lk; if (res.motion_source == TXFG_MOTION_GAME_VECTORS) ++s.w.gameMv; ++s.w.synthesized; ++s.w.extrap; ++s.totSynth; }
    if (s.ext.hadPrev && s.ext.havePrior) PoseRatio(out.pose[0], s.ext.prior, s.ext.nPose, s.ext.prior);   // from N-1: 1.5 expected
    if (!s.loggedFirstExtrap) {
        s.loggedFirstExtrap = true;
        Log("xr-fg: first extrapolated frame (frames %llu..%llu, t=%.2f, ui_used=0x%x, tiles full/reduced %u/%u)\n", static_cast<unsigned long long>(res.prev_frame_id),
            static_cast<unsigned long long>(res.cur_frame_id), res.t, res.ui_used, res.tiles_full, res.tiles_reduced);
    }
    if (capThis) { SaveEyes(context, eye, L"S"); s.capRes = res; s.cap = Cap::AfterSecond; }
    return true;
}

bool AutoGapReady(XrTime displayTime, XrDuration period)
{
    return s.ext.armed && s.ctx && !s.disabled &&
        xrauto::GapBlend(displayTime, s.ext.nDisplay, s.ext.step, period) > 1.f;
}

std::string ExtrapNote(const Window& w)
{
    if (!w.tN && !w.irregular) return {};
    char b[128];
    std::snprintf(b, sizeof b, "; extrap t mean %.2f (n=%u), uneven cadence -> N again %u (XrFrameGenExtrapGuard=%d)", w.tN ? w.tSum / w.tN : 0.0, w.tN,
                  w.irregular, s.extrapGuard ? 1 : 0);
    return b;
}

void Report()
{
    if (!s.configured) return;
    eyedepth::Report();   // E074
    Window w{};
    unsigned upscaled{}, upscaleFails{};
    {
        WLock lk;
        w = s.w; s.w = Window{};
        upscaled = s.upscaled; upscaleFails = s.upscaleFails;
        s.upscaled = s.upscaleFails = 0;
    }
    if (upscaled || upscaleFails) {
        Log("xr-fg: upscaler render %ux%u -> eye %ux%u: upscale-only frames %u, failures %u (10 s)\n", s.renderW, s.renderH, s.width, s.height, upscaled, upscaleFails);
    }
    if (!w.native && !w.synthesized && !w.fallback && !w.repeatOnly && !w.errors) return;
    const unsigned pairs = w.synthesized + w.fallback;
    const bool extrap = vrsettings::FrameGen() == 2;
    Log("xr-fg: native=%u synthesized=%u (extrapolated=%u) fallback=%u (noPair=%u reset=%u eyeMismatch=%u disabled=%u error=%u) repeatOnly=%u resets=%u (snap turn %u) copyFails=%u "
        "gpuMs mean/max %.2f/%.2f (n=%u) cpuMs mean/max %.2f/%.2f ui rects frames=%u mean=%.1f unscissored=%u fovea tiles full/reduced %llu/%llu gazeUv=%u "
        "poseRatio=%.2f (%s; rot n=%u, head translation %.2f n=%u) motion pushes=%u missing=%u switchResets=%u synthGameMv=%u%s%s\n",
        w.native, w.synthesized, w.extrap, w.fallback, w.reason[1], w.reason[2], w.reason[3], w.reason[4], w.reason[5], w.repeatOnly, w.resets, w.turnResets, w.copyFails,
        w.gpuN ? w.gpuSum / w.gpuN : 0.0, w.gpuMax, w.gpuN, pairs ? w.cpuSum / pairs : 0.0, w.cpuMax, w.uiFrames, w.uiFrames ? static_cast<double>(w.rectSum) / w.uiFrames : 0.0,
        w.unbounded, w.tilesFull, w.tilesReduced, w.gazeUv, w.ratioN ? w.ratioSum / w.ratioN : 0.0,
        extrap ? (s.extrapWorldOnly ? "S from N-1 / step, 1.0 expected (world only: S keeps N's pose)" : "S from N-1 / step, t expected") : "S from N / step, 0.5 expected",
        w.ratioN, w.posRatioN ? w.posRatioSum / w.posRatioN : 0.0, w.posRatioN, w.motion, w.motionMissing, w.motionSwitch, w.gameMv, ExtrapNote(w).c_str(), s.disabled ? " DISABLED: " : "", s.disabled ? s.disabledWhy : "");
}

// ---- E073 lab: ground-truth capture (see xr_framegen.h TruthStep) ----
namespace {
struct Truth {
    bool configured{}; unsigned max{}, done{}, seconds{8}; ULONGLONG last{};
    int stage{};                       // 0 idle, 1 A held, 2 A + G held
    ComPtr<ID3D11Texture2D> tex[3][2]; // A, G, B per eye
    ComPtr<ID3D11Texture2D> out[2][2]; // S with image rotation, R without, per eye
    XrPosef pose[3][2]{}; XrFovf fov[3][2]{}; float pos[3][3]{}; XrTime when[3]{};
    float prevPos[3]{}; bool havePrev{};
    txfg_context ctx[2]{};
    UINT w{}, h{}; std::int64_t format{};
    // E074: with XrFrameGenMotion the second variant is M (game motion from the eye depth) instead of R (no image rotation)
    bool motion{};
    ComPtr<ID3D11Texture2D> dep[3][2]; eyedepth::Camera cam[3][2]{}; float zFar[3]{}; bool depOk[3]{};
} truth;

bool TruthTextures(ID3D11DeviceContext* context, const Input& in)
{
    D3D11_TEXTURE2D_DESC d{};
    in.eye[0]->GetDesc(&d);
    if (truth.tex[0][0] && truth.w == d.Width && truth.h == d.Height && truth.format == in.format) return true;
    for (auto& a : truth.tex) for (auto& t : a) t.Reset();
    for (auto& a : truth.out) for (auto& t : a) t.Reset();
    for (auto& c : truth.ctx) if (c) { txfg_destroy(c); c = nullptr; }
    ComPtr<ID3D11Device> device;
    context->GetDevice(&device);
    if (!device) return false;
    D3D11_TEXTURE2D_DESC k = d;
    k.Usage = D3D11_USAGE_DEFAULT; k.CPUAccessFlags = 0; k.MiscFlags = 0; k.MipLevels = 1; k.ArraySize = 1;
    for (auto& a : truth.tex) for (auto& t : a) if (FAILED(device->CreateTexture2D(&k, nullptr, &t))) return false;
    for (auto& a : truth.out) for (auto& t : a) if (FAILED(device->CreateTexture2D(&k, nullptr, &t))) return false;
    for (int c = 0; c < 2; ++c) {
        txfg_create_info ci{};
        ci.struct_size = sizeof ci; ci.api = TXFG_API_D3D11; ci.device = device.Get();
        ci.width = d.Width; ci.height = d.Height; ci.color_format = static_cast<uint32_t>(in.format);
        ci.engine = TXFG_ENGINE_NATIVE; ci.max_multiplier = 2;
        if (c == 1 && !truth.motion) ci.flags |= TXFG_CREATE_NO_IMAGE_ROTATION;
        const txfg_result r = txfg_create(&ci, &truth.ctx[c]);
        if (r != TXFG_OK) { Log("xr-fg truth: txfg_create failed: %s\n", txfg_result_string(r)); truth.ctx[c] = nullptr; return false; }
    }
    truth.w = d.Width; truth.h = d.Height; truth.format = in.format;
    return true;
}

void TruthFinish(ID3D11DeviceContext* context)
{
    const float* a = truth.pos[0]; const float* g = truth.pos[1]; const float* b = truth.pos[2];
    const double dx = b[0] - a[0], dy = b[1] - a[1], dz = b[2] - a[2], d2 = dx * dx + dy * dy + dz * dz;
    const double t = d2 > 1e-8 ? ((g[0] - a[0]) * dx + (g[1] - a[1]) * dy + (g[2] - a[2]) * dz) / d2 : -1.0;
    const double rot = AngleDegD(truth.pose[0][0].orientation, truth.pose[2][0].orientation);
    if (d2 < 0.01 * 0.01 || t < 0.25 || t > 0.75) {
        Log("xr-fg truth: set dropped (A->B %.1f cm, G at t=%.2f)\n", std::sqrt(d2) * 100.0, t);
        return;
    }
    const bool motion = truth.motion && truth.depOk[0] && truth.depOk[2];
    if (truth.motion && !motion) { Log("xr-fg truth: set dropped (no eye depth for A or B)\n"); return; }
    const char* tags[2]{"S", motion ? "M" : "R"};
    LARGE_INTEGER q0{}, q1{}, qf{};
    double mvMs = 0;
    for (int c = 0; c < 2; ++c) {
        for (int k = 0; k < 2; ++k) {
            const int src = k == 0 ? 0 : 2;
            txfg_frame_desc f{};
            f.struct_size = sizeof f;
            f.frame_id = static_cast<uint64_t>(truth.done) * 4 + k + 1;
            f.display_time_ns = truth.when[src];
            for (int e = 0; e < 2; ++e) { f.color[e] = {truth.tex[src][e].Get(), 0, 0}; f.pose[e] = Pose(truth.pose[src][e]); f.fov[e] = Fov(truth.fov[src][e]); }
            if (k == 0) f.flags |= TXFG_FRAME_RESET;
            if (c == 1 && motion) {   // E074: A against its own cameras (reset frame), B against A's cameras (G skipped)
                ID3D11Texture2D* dep[2]{truth.dep[src][0].Get(), truth.dep[src][1].Get()};
                ID3D11Texture2D* mv[2]{}; ID3D11Texture2D* nr[2]{};
                QueryPerformanceFrequency(&qf); QueryPerformanceCounter(&q0);
                if (!eyedepth::Build(context, dep, truth.zFar[src], truth.cam[src], truth.cam[0], mv, nr)) { Log("xr-fg truth: motion build failed\n"); return; }
                QueryPerformanceCounter(&q1); mvMs += (q1.QuadPart - q0.QuadPart) * 1000.0 / qf.QuadPart;
                for (int e = 0; e < 2; ++e) { f.motion[e] = {mv[e], 0, 0}; f.depth[e] = {nr[e], 0, 0}; }
                if (k == 1) eyedepth::MaybeDump(context, "truth");
            }
            const txfg_result r = txfg_push_frame(truth.ctx[c], context, &f);
            if (r < 0) { Log("xr-fg truth: push failed: %s\n", txfg_result_string(r)); return; }
        }
        txfg_synth_desc sd{};
        sd.struct_size = sizeof sd;
        sd.t = static_cast<float>(t);
        for (int e = 0; e < 2; ++e) sd.out_color[e] = {truth.out[c][e].Get(), 0, 0};
        txfg_synth_result res{};
        res.struct_size = sizeof res;
        const txfg_result r = txfg_synthesize(truth.ctx[c], context, &sd, &res);
        if (r < 0 || res.quality_class != TXFG_QUALITY_SYNTHESIZED) { Log("xr-fg truth: synthesize %s failed: %s fallback %u\n", tags[c], txfg_result_string(r), res.fallback); return; }
        if (c == 1 && motion && res.motion_source != TXFG_MOTION_GAME_VECTORS) Log("xr-fg truth: M did not use the game motion (source %u)\n", res.motion_source);
    }
    ++truth.done;
    const ULONGLONG stamp = GetTickCount64();
    const wchar_t* names[5]{L"A", L"G", L"B", L"S", motion ? L"M" : L"R"};
    ID3D11Texture2D* imgs[5]{truth.tex[0][0].Get(), truth.tex[1][0].Get(), truth.tex[2][0].Get(), truth.out[0][0].Get(), truth.out[1][0].Get()};
    bool ok = true;
    for (int i = 0; i < 5; ++i) {
        wchar_t name[128];
        swprintf_s(name, L"fgt-%lu-%llu-%ls-left.bmp", GetCurrentProcessId(), stamp, names[i]);
        ok = gfx::SaveTextureBmp(context, imgs[i], name) && ok;
    }
    Log("xr-fg truth: set %u/%u fgt-%lu-%llu-{A,G,B,S,R}-left.bmp%s: G at t=%.3f, A->B world %.1f cm (%.1f cm/frame), head rot %.2f deg, "
        "display A->G %.1f ms G->B %.1f ms; S = image rotation on, %s; t,dx,dy,dz %.3f %.4f %.4f %.4f\n",
        truth.done, truth.max, GetCurrentProcessId(), stamp, ok ? "" : " (SAVE FAILED)", t, std::sqrt(d2) * 100.0, std::sqrt(d2) * 50.0, rot,
        (truth.when[1] - truth.when[0]) / 1e6, (truth.when[2] - truth.when[1]) / 1e6,
        motion ? "M = game motion from the eye depth (E074, CPU submit of both motion passes incl.)" : "R = off", t, dx, dy, dz);
    if (motion) Log("xr-fg truth: M motion passes CPU %.3f ms (2 builds x 2 eyes; GPU in the GpuProfile)\n", mvMs);
}
}

void TruthStep(ID3D11DeviceContext* context, const Input& in)
{
    if (!truth.configured) {
        truth.configured = true;
        const auto ini = s.log.parent_path() / L"RaptureVR.ini";
        truth.max = GetPrivateProfileIntW(L"RaptureVR", L"XrFrameGenTruth", 0, ini.c_str());
        if (truth.max > 40) truth.max = 40;
        const UINT secs = GetPrivateProfileIntW(L"RaptureVR", L"XrFrameGenTruthSeconds", 6, ini.c_str());
        truth.seconds = secs < 2 ? 2 : secs > 120 ? 120 : secs;
        truth.motion = eyedepth::Enabled();
        if (truth.max) Log("xr-fg truth: armed, %u sets every %u s while the camera moves >= 0.6 cm per engine frame (Performance pacing); second variant %s\n",
                           truth.max, truth.seconds, truth.motion ? "M (game motion, XrFrameGenMotion=1)" : "R (no image rotation)");
    }
    if (!truth.max || truth.done >= truth.max || !context || !in.eye[0] || !in.eye[1] || !in.haveWorldPos) { truth.stage = 0; return; }
    if (in.reset) { truth.stage = 0; truth.havePrev = false; return; }
    float step = 0;
    if (truth.havePrev) {
        const float dx = in.worldPos[0] - truth.prevPos[0], dy = in.worldPos[1] - truth.prevPos[1], dz = in.worldPos[2] - truth.prevPos[2];
        step = std::sqrt(dx * dx + dy * dy + dz * dz);
    }
    std::memcpy(truth.prevPos, in.worldPos, sizeof truth.prevPos); const bool hadPrev = truth.havePrev; truth.havePrev = true;
    if (truth.stage == 0) {
        const ULONGLONG now = GetTickCount64();
        if (!hadPrev || step < 0.006f || step > 0.25f || (truth.last && now - truth.last < 1000ull * truth.seconds)) return;
        if (!TruthTextures(context, in)) { Log("xr-fg truth: textures/contexts not created; off\n"); truth.max = 0; return; }
        truth.last = now;
    } else if (step > 0.25f) { truth.stage = 0; return; }
    const int k = truth.stage;
    for (int e = 0; e < 2; ++e) {
        context->CopyResource(truth.tex[k][e].Get(), in.eye[e]);
        truth.pose[k][e] = in.pose[e]; truth.fov[k][e] = in.fov[e];
    }
    truth.depOk[k] = false;
    if (truth.motion) {   // E074: this frame's eye depth and cameras
        D3D11_TEXTURE2D_DESC d{}; in.eye[0]->GetDesc(&d);
        if (eyedepth::TakeFrame(context, d.Width, d.Height) && MakeCams(in, truth.cam[k])) {
            bool ok = true;
            for (int e = 0; e < 2 && ok; ++e) {
                ID3D11Texture2D* src = eyedepth::Depth(e);
                D3D11_TEXTURE2D_DESC sd{}; src->GetDesc(&sd);
                D3D11_TEXTURE2D_DESC have{};
                if (truth.dep[k][e]) truth.dep[k][e]->GetDesc(&have);
                if (!truth.dep[k][e] || have.Width != sd.Width || have.Height != sd.Height || have.Format != sd.Format) {
                    truth.dep[k][e].Reset();
                    ComPtr<ID3D11Device> device; context->GetDevice(&device);
                    ok = device && SUCCEEDED(device->CreateTexture2D(&sd, nullptr, &truth.dep[k][e]));
                }
                if (ok) context->CopyResource(truth.dep[k][e].Get(), src);
            }
            truth.depOk[k] = ok; truth.zFar[k] = in.camFar;
            eyedepth::DiscardTiming(context);
        }
    }
    std::memcpy(truth.pos[k], in.worldPos, sizeof truth.pos[k]); truth.when[k] = in.displayTime;
    if (++truth.stage < 3) return;
    truth.stage = 0;
    TruthFinish(context);
    if (truth.done >= truth.max) {
        for (auto& c : truth.ctx) if (c) { txfg_destroy(c); c = nullptr; }
        for (auto& a : truth.tex) for (auto& t : a) t.Reset();
        for (auto& a : truth.out) for (auto& t : a) t.Reset();
        for (auto& a : truth.dep) for (auto& t : a) t.Reset();
        truth.w = 0;
        Log("xr-fg truth: %u sets done; resources released\n", truth.done);
    }
}

bool UpscaleActive()
{
    int ow, oh, rw, rh, pct;
    return gamecfg::UpscaleStart(ow, oh, rw, rh, pct);
}

bool Upscale(ID3D11DeviceContext* context, ID3D11Texture2D* const src[2], ID3D11Texture2D* const eye[2], std::int64_t format,
             const XrPosef* pose, const XrFovf* fov, XrTime displayTime)
{
    if (!context || !src[0] || !src[1] || !eye[0] || !eye[1] || s.disabled) { ++s.upscaleFails; return false; }
    Input in;
    in.eye[0] = eye[0]; in.eye[1] = eye[1]; in.src[0] = src[0]; in.src[1] = src[1]; in.format = format;
    if (!Create(context, in)) { Disable("txfg context not created (upscaler)"); ++s.upscaleFails; return false; }
    txfg_frame_desc f{};
    f.struct_size = sizeof f;
    f.frame_id = ++s.frameId;
    f.display_time_ns = displayTime;
    f.flags = TXFG_FRAME_RESET;   // no pair from these frames (the next synthesis starts a new history)
    const XrFovf def{-0.9f, 0.9f, 0.9f, -0.9f};
    for (int e = 0; e < 2; ++e) {
        f.color[e] = {src[e], 0, 0};
        XrPosef p{}; p.orientation.w = 1.f;
        f.pose[e] = Pose(pose ? pose[e] : p);
        f.fov[e] = Fov(fov ? fov[e] : def);
    }
    txfg_result r = txfg_push_frame(s.ctx, context, &f);
    if (r < 0) { s.pushed = false; CountError("push (upscaler)", r); ++s.upscaleFails; return false; }
    s.pushed = true; s.chain = false; s.havePrev = false; s.ext.armed = false;
    if (!NewestInto(context, eye)) { ++s.upscaleFails; return false; }
    ++s.upscaled;
    return true;
}

bool TakeGpu(double& sumMs, unsigned& frames)
{
    frames = s.gpuTakeN.exchange(0);
    sumMs = s.gpuTake.exchange(0);
    return frames > 0;
}

void Totals(unsigned long long& native, unsigned long long& synthesized, unsigned long long& fallback)
{
    WLock lk;
    native = s.totNative; synthesized = s.totSynth; fallback = s.totFallback;
}
#endif
}
