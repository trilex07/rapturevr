// See vr_camera.h. All addresses are RVAs of the pinned Rapture_Release.exe (E023).
#include <Windows.h>
#include <intrin.h>
#include "vr_camera.h"
#include "foveation.h"
#include "eye_depth.h"
#include "vr_math.h"
#ifdef RAPTURE_OPENXR
#include "xr_screen.h"
#include "xr_input.h"
#include "xr_dlss.h"
#endif
#include "vr_aim.h"
#include "vr_settings.h"
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace vrcam {
namespace {
constexpr std::uint32_t rvaRendererGlobal = 0x1F1A0D0;   // CD3D9Renderer* (gRenDev)
constexpr std::uint32_t rvaRendererVtable = 0x1A545B0;
constexpr std::uint32_t slotSetCamera = 0x178, slotRtMatrices = 0xBD8;
constexpr std::uint32_t rvaSetCamera = 0x1137420, rvaRtMatrices = 0x1138420;
constexpr std::uint32_t rvaSetFrustum = 0x95EB0, rvaUpdateFrustum = 0x94960;
constexpr std::uint32_t rvaLeftCall = 0x1114EF0, rvaRightCall = 0x111516A;   // 17 bytes each, ending in call [rax+0x178]
constexpr std::uint32_t rvaLeftReturn = 0x1114F02, rvaRightReturn = 0x111517C;
constexpr std::uint32_t rvaConsoleGlobal = 0x1EBCDA8;      // IConsole*
// E024: the game's view update (exe+0x3665F0) hands its camera to ISystem slot +0x338 (SetViewCamera);
// the system keeps it at +0x13420 and the engine culls and streams with it.
constexpr std::uint32_t rvaSystemGlobal = 0x1EBCD50, rvaSystemVtable = 0x1C7E670, slotSetViewCamera = 0x338;
constexpr std::uint32_t rvaViewCall = 0x366C99, rvaViewReturn = 0x366CAB, rvaViewCallInsn = 0x366CA5;
const unsigned char viewCallBytes[18]{0x49, 0x8B, 0x4F, 0x18, 0x48, 0x8D, 0x54, 0x24, 0x50, 0x48, 0x8B, 0x01, 0xFF, 0x90, 0x38, 0x03, 0x00, 0x00};
constexpr std::uint32_t centreFromEye = 0x240;             // ProcessScene: eye camera at rsp+0x60, centre camera at rbp+0x1A0 = rsp+0x2A0
// CCamera layout (exe+0x95EB0 SetFrustum, exe+0x1137420 SetCamera, ProcessScene).
constexpr int camFov = 0x30, camWidth = 0x34, camHeight = 0x38, camRatio = 0x3C, camNear = 0x48, camFar = 0x60,
              camAsymL = 0x68, camAsymR = 0x6C, camAsymB = 0x70, camAsymT = 0x74;

const unsigned char callBytes[17]{0x48, 0x8B, 0x4B, 0x08, 0x48, 0x8D, 0x54, 0x24, 0x60, 0x48, 0x8B, 0x01, 0xFF, 0x90, 0x78, 0x01, 0x00};
const unsigned char setCameraHead[16]{0x48, 0x8B, 0xC4, 0x55, 0x53, 0x56, 0x57, 0x41, 0x56, 0x48, 0x8D, 0xA8, 0x18, 0xFF, 0xFF, 0xFF};
const unsigned char rtMatricesHead[12]{0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C, 0x24, 0x10, 0x48, 0x89};
const unsigned char setFrustumHead[12]{0x40, 0x53, 0x48, 0x83, 0xEC, 0x40, 0xF3, 0x0F, 0x10, 0x8C, 0x24, 0x80};
const unsigned char updateFrustumHead[12]{0x48, 0x8B, 0xC4, 0x55, 0x53, 0x48, 0x8D, 0x68, 0xA1, 0x48, 0x81, 0xEC};

using SetCameraFn = void(__fastcall*)(void* renderer, void* camera);
using RtMatricesFn = void(__fastcall*)(void* renderer, const float* view, const float* proj);
using SetFrustumFn = void(__fastcall*)(void* camera, int width, int height, float fov, float nearPlane, float farPlane, float pixelAspect);
using UpdateFrustumFn = void(__fastcall*)(void* camera);
using SetViewCameraFn = void(__fastcall*)(void* system, void* camera);

std::filesystem::path logPath;
Options options;
std::uint8_t* exe{};
SetCameraFn originalSetCamera{};
RtMatricesFn originalRtMatrices{};
SetFrustumFn setFrustum{};
UpdateFrustumFn updateFrustum{};
SetViewCameraFn originalSetViewCamera{};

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
float F(const void* base, int offset) { float v; std::memcpy(&v, static_cast<const std::uint8_t*>(base) + offset, 4); return v; }
void SetF(void* base, int offset, float v) { std::memcpy(static_cast<std::uint8_t*>(base) + offset, &v, 4); }

// ---- per-frame record of what each eye was built with -------------------------------------
struct EyeBuilt {
    float rot[9]{};      // Cry rotation columns (right, forward, up) as rows of a 3x3: rot[3*c + r]
    float pos[3]{};      // eye position in the game world
    float clip[2]{};     // E074: near / far plane the eye camera was built with (linear depth scale)
    float jitter[2]{};   // E086: Halton sub-pixel projection jitter applied to this eye (pixels, [-0.5, +0.5])
#ifdef RAPTURE_OPENXR
    XrPosef pose{};      // LOCAL-space pose submitted for this eye
    XrFovf fov{};        // the FOV the eye was rendered with
    XrFovf lensFov{};    // D027: the runtime FOV of that eye (foveation: area outside the lens)
#endif
    std::uint64_t seq{};
};
constexpr int ringSize = 16;
EyeBuilt ring[ringSize][2];
std::atomic<std::uint64_t> builtSeq{0};   // last completed seq (both eyes written)
std::mutex ringLock;

// Main-thread state (only touched on the thread calling ProcessScene).
#ifdef RAPTURE_OPENXR
XrView frameViews[2]{};
bool frameValid{};
bool viewPoseFresh{};          // the view hook located the pose for this frame
bool gameCentreValid{};        // gameCentre holds the game's own (unrotated) camera of this frame
float gameCentre[12]{};
alignas(16) std::uint8_t viewCopy[0x300];   // head-rotated copy handed to SetViewCamera
long viewRotated{};
std::atomic<DWORD> mainThreadId{0};
std::uint32_t viewCallers[4]{};
long viewCallerHits[4]{};
#endif
// E027 A/B (VrAbHotkeys): live switches, main thread only. cullLive gates the view breakpoint's swap.
bool cullLive{true};
bool cullFovLive{};            // the requested cl_fov is in place (SetCullFov succeeded)
std::atomic<bool> cullFovFailed{false};   // E041: SetCullFov refused; the cutscene rule then stays off
float cullFovOriginal{};       // the game's cl_fov before the first SetCullFov
void* cullFovVar{};            // the cl_fov ICVar
std::uint8_t* cullFovStore{};  // float written by the direct store (null when Set itself applied it)
bool abDown[6]{};
DWORD abCaptureAt{};           // tick at which to request the eye capture of the last switch
int abSwitches{};
bool haveOrigin{};
bool aimActive{};        // VrAimMode 1/2 in effect this frame (vr_aim.cpp)
float aimBodyYaw{};      // own body yaw for the eye cameras while aimActive
vrm::Q originYawInv{};   // recentre: XR yaw-only orientation inverse
vrm::V3 originPos{};

// Render-thread state.
EyeBuilt matched[2];
bool matchedThisFrame[2]{};
float matchedProj[2][16]{};   // projection the render thread received with the last match of each eye
bool haveProj[2]{};
struct Stats { long convention[2]{}; long built{}, centreMismatch{}, noPose{}, rtCalls{}, rtMatched[2]{}, submitted{}, submittedPartial{}; float bestMiss{1e9f}; } stats;
DWORD lastReport{};
std::atomic<float> lastCentreFov{0.f};   // centre (culling) camera vertical FOV, radians
float recentViews[12][16]{};
unsigned recentNext{};
int diagReports{};

// E041: scene frames and cutscene detection.
std::atomic<unsigned> sceneFrames{0};   // main thread: +1 per frame in which the stereo scene function set both eye cameras
unsigned sceneSeen{};                   // present thread: last value TakeSceneFrame saw
std::atomic<unsigned> wideFrames{0};    // B005: eye cameras widened to 16:9 (main thread counts, present thread reads)
unsigned wideSeen{};
long wideEyes{}, wideViews{};
std::atomic<bool> cutscene{false};      // a scripted camera owns the view: eye cameras are left to the engine
std::atomic<bool> setCameraHooked{false};  // until the SetCamera hook is in, TakeSceneFrame reports a scene for every frame
int cutCandidate{}, cutClear{};         // main thread: consecutive frames for / against the cutscene signal
long cutFrames{}, cutEnters{}, cutLeaves{};
float cutFovDeg{};                      // centre camera FOV of the last frame (degrees)
// View-update breakpoint diagnostics (main thread): the view object in r15 (`mov rcx,[r15+0x18]` = its system).
const void* activeView{};
long viewSwitches{};
int viewLogs{};

vrm::Q ToQ(const XrQuaternionf& q) { return vrm::Normalize({q.w, q.x, q.y, q.z}); }
vrm::V3 ToV(const XrVector3f& v) { return {v.x, v.y, v.z}; }

#ifdef RAPTURE_OPENXR
// Builds one eye camera in place. `centre` is the engine's centre camera of this frame.
void BuildEye(int eye, std::uint8_t* camera, const std::uint8_t* centre, EyeBuilt& out)
{
    const XrView& view = frameViews[eye];
    float m[12];
    std::memcpy(m, gameCentreValid ? static_cast<const void*>(gameCentre) : static_cast<const void*>(centre), sizeof m);
    const vrm::Q centreRot = vrm::FromMatrix(m);
    const vrm::Q body = vrm::YawQ(aimActive ? aimBodyYaw : vrm::YawOf(centreRot));   // VrAimMode: own body yaw
    const vrm::V3 centrePos{m[3], m[7], m[11]};
    // Head centre = mean of the two views; recentre on the first valid pose (yaw only, keeps the horizon).
    const vrm::V3 p0 = ToV(frameViews[0].pose.position), p1 = ToV(frameViews[1].pose.position);
    const vrm::V3 head{(p0.x + p1.x) / 2, (p0.y + p1.y) / 2, (p0.z + p1.z) / 2};
    // E055 canted eye: turn the eye about its own axes to the centre of its runtime FOV (yaw -c about +Y, pitch cp about
    // +X in OpenXR axes); the frustum around the turned axis is then symmetric and only as wide as the lens.
    vrm::Q cant{1, 0, 0, 0};
    float cantHw{}, cantHh{};
    if (options.cantedFov && options.runtimeFov) {
        const float c = (view.fov.angleLeft + view.fov.angleRight) * 0.5f, cp = (view.fov.angleUp + view.fov.angleDown) * 0.5f;
        cantHw = (view.fov.angleRight - view.fov.angleLeft) * 0.5f; cantHh = (view.fov.angleUp - view.fov.angleDown) * 0.5f;
        const vrm::Q yawQ{std::cos(-c * 0.5f), 0, std::sin(-c * 0.5f), 0}, pitchQ{std::cos(cp * 0.5f), std::sin(cp * 0.5f), 0, 0};
        cant = vrm::Normalize(vrm::Mul(yawQ, pitchQ));
        fovea::SetViewCant(eye, c, cp);   // E061: mask cull moves the visibility loop into this frame
    }
    const vrm::Q eyeXr = vrm::Normalize(vrm::Mul(vrm::Mul(originYawInv, ToQ(view.pose.orientation)), cant));
    const vrm::V3 eyeRaw = ToV(view.pose.position);   // E084: VrIpdScale moves the eye along its offset from the head centre
    const vrm::V3 eyePos{head.x + (eyeRaw.x - head.x) * options.ipdScale, head.y + (eyeRaw.y - head.y) * options.ipdScale,
                         head.z + (eyeRaw.z - head.z) * options.ipdScale};
    // Position of this eye relative to the anchor, in recentred XR axes.
    const vrm::V3 anchor = options.position ? originPos : head;
    const vrm::V3 rel = vrm::Rotate(originYawInv, {eyePos.x - anchor.x, eyePos.y - anchor.y, eyePos.z - anchor.z});
    const vrm::V3 relCry = vrm::XrToCry(rel);
    vrm::Q synth{};   // AimProbe L3 stand-in for a head turn (vr_aim.cpp 'aim target'): replaces the tracked orientation
    const vrm::Q rot = vrm::Normalize(vrm::Mul(body, vraim::SyntheticHead(&synth) ? synth : vrm::XrToCry(eyeXr)));
    const vrm::V3 off = vrm::Rotate(body, {relCry.x * options.worldScale, relCry.y * options.worldScale, relCry.z * options.worldScale});
    float out12[12];
    vrm::ToMatrix(rot, {centrePos.x + off.x, centrePos.y + off.y, centrePos.z + off.z}, out12);
    std::memcpy(camera, out12, sizeof out12);

    // Projection: runtime FOV (asymmetric or covering symmetric), or the game's own symmetric FOV.
    const float nearPlane = F(centre, camNear), farPlane = F(centre, camFar);
    float tl, tr, tu, td;
    if (options.runtimeFov) {
        vrm::Fov f{view.fov.angleLeft, view.fov.angleRight, view.fov.angleUp, view.fov.angleDown};
        if (options.cantedFov) {
            // E069: overscan (Quality start: tangents x1.08 by default) - the submitted FOV is the rendered one, so the
            // compositor keeps the extra border for reprojection; culling, foveation, TAA and the HUD all read this frustum.
            const float k = static_cast<float>(vrsettings::StartOverscan());
            const float hw = std::atan(std::tan(cantHw) * k), hh = std::atan(std::tan(cantHh) * k);
            f = {-hw, hw, hh, -hh};
        }
        else if (options.symmetricFov) f = vrm::SymmetricCover(f);
        tl = std::tan(f.left); tr = std::tan(f.right); tu = std::tan(f.up); td = std::tan(f.down);
    } else {
        tu = std::tan(F(centre, camFov) * 0.5f); td = -tu;
        tr = tu * F(centre, camRatio); tl = -tr;
    }
    const float halfW = (tr - tl) * 0.5f, halfH = (tu - td) * 0.5f;
    int width, height;
    std::memcpy(&width, centre + camWidth, 4);
    std::memcpy(&height, centre + camHeight, 4);
    if (width < 1 || height < 1) { width = 1; height = 1; }
    const float aspect = halfW / halfH;
    setFrustum(camera, width, height, 2.0f * std::atan(halfH), nearPlane, farPlane, (static_cast<float>(width) / height) / aspect);
    float shiftH = (tr + tl) * 0.5f * nearPlane, shiftV = (tu + td) * 0.5f * nearPlane;
    // E086: Halton(2,3) 16-phase sub-pixel jitter for DLAA (same phase for both eyes, advanced on eye 0).
    static std::uint64_t jitterFrame{};
    static float frameJx{}, frameJy{};
    if (eye == 0) {
        if (xrdlss::JitterWanted()) xrdlss::JitterForFrame(jitterFrame++, 16u, frameJx, frameJy);
        else { frameJx = 0.0f; frameJy = 0.0f; }
    }
    if (frameJx != 0.0f || frameJy != 0.0f) {
        const float frustumW = (tr - tl) * nearPlane;
        const float frustumH = (tu - td) * nearPlane;
        shiftH -= frameJx * frustumW / static_cast<float>(width);
        shiftV += frameJy * frustumH / static_cast<float>(height);
    }
    out.jitter[0] = frameJx; out.jitter[1] = frameJy;
    SetF(camera, camAsymL, shiftH); SetF(camera, camAsymR, shiftH);
    SetF(camera, camAsymB, shiftV); SetF(camera, camAsymT, shiftV);
    updateFrustum(camera);

    for (int c = 0; c < 3; ++c) for (int r = 0; r < 3; ++r) out.rot[3 * c + r] = out12[4 * r + c];
    out.pos[0] = out12[3]; out.pos[1] = out12[7]; out.pos[2] = out12[11];
    out.clip[0] = nearPlane; out.clip[1] = farPlane;   // E074
    // Submitted pose: the tracked view, except that without 6DoF the head is pinned at the anchor it was rendered from.
    out.pose = view.pose;
    if (options.cantedFov && options.runtimeFov) {   // E055: the submitted orientation carries the same cant
        const vrm::Q q = vrm::Normalize(vrm::Mul(ToQ(view.pose.orientation), cant));
        out.pose.orientation = {q.x, q.y, q.z, q.w};
    }
    if (!options.position) {
        out.pose.position = {originPos.x + (eyePos.x - head.x), originPos.y + (eyePos.y - head.y), originPos.z + (eyePos.z - head.z)};
    }
    out.fov = {std::atan(tl), std::atan(tr), std::atan(tu), std::atan(td)};
    out.lensFov = options.runtimeFov && !options.cantedFov ? view.fov : out.fov;   // E055: canted = the whole image is lens
}
#endif

#ifdef RAPTURE_OPENXR
std::atomic<bool> recentreRequest{false};   // E031: controller recentre (xr_input L3+R3), any thread
void AcquirePose()
{
    // F8 (game window focused or not): recentre on the next valid pose.
    if (GetAsyncKeyState(VK_F8) & 1) { haveOrigin = false; Log("vrcam: recentre requested (F8)\n"); }
    if (recentreRequest.exchange(false)) { haveOrigin = false; Log("vrcam: recentre requested (controller L3+R3)\n"); }
    frameValid = xrdiag::LocateAhead(options.predictFrames, frameViews);
    if (frameValid && !haveOrigin) {
        const vrm::V3 p0 = ToV(frameViews[0].pose.position), p1 = ToV(frameViews[1].pose.position);
        originPos = {(p0.x + p1.x) / 2, (p0.y + p1.y) / 2, (p0.z + p1.z) / 2};
        // Yaw of the XR head about +Y: forward is -Z.
        const vrm::V3 f = vrm::Rotate(ToQ(frameViews[0].pose.orientation), {0, 0, -1});
        const float yaw = std::atan2(-f.x, -f.z);
        originYawInv = {std::cos(-yaw / 2), 0, std::sin(-yaw / 2), 0};
        haveOrigin = true;
        const float ipd = std::sqrt((p1.x - p0.x) * (p1.x - p0.x) + (p1.y - p0.y) * (p1.y - p0.y) + (p1.z - p0.z) * (p1.z - p0.z));
        Log("vrcam: recentred at first valid pose, yaw=%.1f deg; OpenXR IPD=%.1f mm; fov L(%.3f %.3f %.3f %.3f) R(%.3f %.3f %.3f %.3f)\n",
            yaw * 57.29578f, ipd * 1000.f,
            frameViews[0].fov.angleLeft, frameViews[0].fov.angleRight, frameViews[0].fov.angleUp, frameViews[0].fov.angleDown,
            frameViews[1].fov.angleLeft, frameViews[1].fov.angleRight, frameViews[1].fov.angleUp, frameViews[1].fov.angleDown);
    }
}
#endif

void SetCullFov();

// E027 A/B: one change per key while the user stands still at the spot; each switch is logged
// with the full state and an eye capture is requested 1.5 s later (shadow maps settle).
// Ctrl+F1 FOV mode (runtime asymmetric -> runtime symmetric -> game FOV), Ctrl+F2 6DoF,
// Ctrl+F3 culling camera follows the head, Ctrl+F4 cl_fov requested <-> game's, Ctrl+F12 end.
// Main thread (left-eye SetCamera), game window in the foreground only.
void LogAbState(const char* what)
{
    Log("vrcam-ab: switch=%d %s -> fov=%s position=%d cullFollowHead=%d cullFov=%s(%g)\n", abSwitches, what,
        !options.runtimeFov ? "game" : options.symmetricFov ? "runtime-symmetric" : "runtime-asymmetric",
        options.position, cullLive && options.cullFollowHead, cullFovLive ? "requested" : "game",
        cullFovLive ? options.cullFov : cullFovOriginal);
}

void PollAbKeys()
{
    if (!options.abHotkeys) return;
    if (abCaptureAt && static_cast<LONG>(GetTickCount() - abCaptureAt) >= 0) {
        abCaptureAt = 0;
#ifdef RAPTURE_OPENXR
        xrdiag::RequestCapture();
#endif
        Log("vrcam-ab: capture requested for switch=%d\n", abSwitches);
    }
    DWORD owner{};
    GetWindowThreadProcessId(GetForegroundWindow(), &owner);
    if (owner != GetCurrentProcessId()) return;
    const bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    const int keys[6] = {VK_F1, VK_F2, VK_F3, VK_F4, VK_F12, VK_F5};
    for (int k = 0; k < 6; ++k) {
        const bool now = ctrl && (GetAsyncKeyState(keys[k]) & 0x8000) != 0;
        const bool pressed = now && !abDown[k];
        abDown[k] = now;
        if (!pressed) continue;
        const char* what = "";
        if (k == 0) {
            if (options.runtimeFov && !options.symmetricFov) options.symmetricFov = true;
            else if (options.runtimeFov) { options.runtimeFov = false; options.symmetricFov = false; }
            else options.runtimeFov = true;
            what = "Ctrl+F1 fov";
        } else if (k == 1) {
            options.position = !options.position;
            haveOrigin = false;   // recentre so both modes start from the same head origin
            what = "Ctrl+F2 position (recentred)";
        } else if (k == 2) {
            if (!options.cullFollowHead) { Log("vrcam-ab: culling follow not armed; Ctrl+F3 ignored\n"); continue; }
            cullLive = !cullLive;
            gameCentreValid = false;
            what = "Ctrl+F3 cullFollowHead";
        } else if (k == 3) {
            if (options.cullFov <= 0 || !cullFovVar) { Log("vrcam-ab: cl_fov not set by vrcam; Ctrl+F4 ignored\n"); continue; }
            if (cullFovLive) {
                using GetFValFn = float(__fastcall*)(void*);
                using SetFloatFn = void(__fastcall*)(void*, float);
                void** table = *reinterpret_cast<void***>(cullFovVar);
                if (cullFovStore) std::memcpy(cullFovStore, &cullFovOriginal, 4);
                else reinterpret_cast<SetFloatFn>(table[0x40 / 8])(cullFovVar, cullFovOriginal);
                const float check = reinterpret_cast<GetFValFn>(table[0x20 / 8])(cullFovVar);
                Log("vrcam-ab: cl_fov restored to %g (read back %g)\n", cullFovOriginal, check);
                cullFovLive = false;
            } else {
                SetCullFov();
            }
            what = "Ctrl+F4 cullFov";
        } else if (k == 5) {
            what = "Ctrl+F5 capture only (no change)";
        } else {
            ++abSwitches;
            Log("vrcam-ab: finished (Ctrl+F12) after %d switches\n", abSwitches - 1);
            continue;
        }
        ++abSwitches;
        LogAbState(what);
        abCaptureAt = GetTickCount() + 1500;
    }
}

// B005 (tester report 2026-11-25): the cutscenes are framed for 16:9, the eye images are near-square, so a third of the
// picture was missing left and right on the cinema screen. Same vertical FOV, horizontal extent of a 16:9 frame: the
// image is anamorphic in the eye texture and xr_screen shows it on a 16:9 quad. The engine's stereo shift is kept.
void WidenCamera(std::uint8_t* camera)
{
    int width, height;
    std::memcpy(&width, camera + camWidth, 4);
    std::memcpy(&height, camera + camHeight, 4);
    const float fov = F(camera, camFov), nearPlane = F(camera, camNear), farPlane = F(camera, camFar);
    if (width < 16 || height < 16 || !(fov > 0.05f && fov < 3.0f) || !(nearPlane > 0) || !(farPlane > nearPlane)) return;
    const float asym[4]{F(camera, camAsymL), F(camera, camAsymR), F(camera, camAsymB), F(camera, camAsymT)};
    setFrustum(camera, width, height, fov, nearPlane, farPlane, (static_cast<float>(width) / height) / (16.0f / 9.0f));
    SetF(camera, camAsymL, asym[0]); SetF(camera, camAsymR, asym[1]); SetF(camera, camAsymB, asym[2]); SetF(camera, camAsymT, asym[3]);
    updateFrustum(camera);
}

// E041: the game's own camera FOV leaves the forced cl_fov (VrCullFovDegrees) only while a Track View
// camera drives the view (intro: Camera1 60 deg, Camera_player_blend 52 deg; levels: 60/80 deg). Main thread,
// once per scene frame (left eye). Enter after 3 frames, leave after 15 (hysteresis against single frames).
void UpdateCutscene(float centreFovRad)
{
    cutFovDeg = centreFovRad * 57.29578f;
    if (!options.cutsceneScreen) return;
    if (options.cullFov <= 0 || cullFovFailed.load()) {   // no forced cl_fov: no signal, rule off
        if (cutscene.load()) { cutscene.store(false); ++cutLeaves; Log("vrcam-cut: rule off (cl_fov not forced)\n"); }
        return;
    }
    // Until cl_fov is forced, gameplay and a sequence cannot be told apart (the game's own 52 deg equals the intro's
    // blend camera): the frames stay on the cinema screen (level load: the loading card over the first scene frames).
    const bool candidate = !cullFovLive || std::fabs(cutFovDeg - options.cullFov) > 1.0f;
    if (candidate) {
        cutClear = 0;
        if (!cutscene.load() && (++cutCandidate >= 3 || !cullFovLive)) {   // not forced yet: from the first scene frame
            cutscene.store(true); ++cutEnters; cutCandidate = 0;
            Log("vrcam-cut: ENTER cutscene (game camera FOV %.1f, cl_fov %.0f) view=%p tick=%llu: eye cameras left to the engine, cinema screen\n",
                cutFovDeg, options.cullFov, activeView, GetTickCount64());
        }
    } else {
        cutCandidate = 0;
        if (cutscene.load() && ++cutClear >= 15) {
            cutscene.store(false); ++cutLeaves; cutClear = 0;
            Log("vrcam-cut: LEAVE cutscene (game camera FOV %.1f) view=%p tick=%llu: head-tracked eyes again\n",
                cutFovDeg, activeView, GetTickCount64());
        }
    }
    if (cutscene.load()) ++cutFrames;
}

void __fastcall HookSetCamera(void* renderer, void* camera)
{
    const auto ret = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    const int eye = ret == reinterpret_cast<std::uintptr_t>(exe + rvaLeftReturn) ? 0
                  : ret == reinterpret_cast<std::uintptr_t>(exe + rvaRightReturn) ? 1 : -1;
#ifdef RAPTURE_OPENXR
    if (eye >= 0 && camera) {
        auto* cam = static_cast<std::uint8_t*>(camera);
        const auto* centre = cam + centreFromEye;
        // The engine's eye camera is the centre camera plus a sideways shift: same rotation and FOV.
        bool same = std::fabs(F(cam, camFov) - F(centre, camFov)) < 1e-6f && std::fabs(F(cam, camNear) - F(centre, camNear)) < 1e-6f;
        for (int i : {0, 1, 2, 4, 5, 6, 8, 9, 10}) same = same && std::fabs(F(cam, 4 * i) - F(centre, 4 * i)) < 1e-4f;
        if (!same) { ++stats.centreMismatch; originalSetCamera(renderer, camera); return; }
        lastCentreFov.store(F(centre, camFov));
        if (!mainThreadId.load()) mainThreadId.store(GetCurrentThreadId());
        if (eye == 0) {
            PollAbKeys();
            if (viewPoseFresh) viewPoseFresh = false; else AcquirePose();
            UpdateCutscene(F(centre, camFov));
        } else {
            sceneFrames.fetch_add(1);
        }
        if (cutscene.load()) {
            // E041: the engine's own stereo eyes of the scripted camera; xr_screen shows them on the cinema screen.
            if (eye == 1) gameCentreValid = false;
            aimActive = false;
            if (options.cutsceneWide) { WidenCamera(cam); ++wideEyes; if (eye == 1) wideFrames.fetch_add(1); }
            originalSetCamera(renderer, camera);
            return;
        }
        if (eye == 0) {
            // VrAimMode (vr_aim.cpp): sees the game's own camera every frame; in aim modes it writes the
            // game's view rotation and hands back the body yaw the eye cameras must use.
            const float* own = gameCentreValid ? gameCentre : reinterpret_cast<const float*>(centre);
            vrm::Q head{}, aim{};
            const bool haveHead = frameValid && haveOrigin;
            if (haveHead) head = vrm::XrToCry(vrm::Normalize(vrm::Mul(originYawInv, ToQ(frameViews[0].pose.orientation))));
            XrPosef aimPose{};
            XrSpace local{};
            XrTime aimTime{};
            const bool haveAim = haveOrigin && xrdiag::AheadTime(options.predictFrames, &local, &aimTime) &&
                                 xrinput::LocateRightAim(local, aimTime, aimPose);
            if (haveAim) aim = vrm::XrToCry(vrm::Normalize(vrm::Mul(originYawInv, ToQ(aimPose.orientation))));
            float body{};
            aimActive = vraim::OnFrame(own, haveHead ? &head : nullptr, haveAim ? &aim : nullptr, &body);
            aimBodyYaw = body;
        }
        if (!frameValid) { ++stats.noPose; originalSetCamera(renderer, camera); return; }
        const std::uint64_t seq = builtSeq.load() + 1;
        EyeBuilt built;
        BuildEye(eye, cam, centre, built);
        built.seq = seq;
        {
            std::scoped_lock lock(ringLock);
            ring[seq % ringSize][eye] = built;
        }
        if (eye == 1) { builtSeq.store(seq); ++stats.built; gameCentreValid = false; }
    }
#else
    (void)eye;
#endif
    originalSetCamera(renderer, camera);
}

#ifdef RAPTURE_OPENXR
// Main thread, game view update: the camera the engine culls and streams with. Rotate it with the
// head (yaw of the game x recentred head orientation; plus the head offset with 6DoF) so the scene
// around where the user looks is drawn and loaded. The eye cameras keep using the game's own camera.
// Fills viewCopy with the game's view camera rotated with the head; false when no pose yet.
bool RotateViewCamera(const void* camera)
{
    AcquirePose();
    viewPoseFresh = true;
    if (!frameValid || !haveOrigin) return false;
    std::memcpy(gameCentre, camera, sizeof gameCentre);
    gameCentreValid = true;
    const vrm::Q centreRot = vrm::FromMatrix(gameCentre);
    float ownBody{};
    const vrm::Q body = vrm::YawQ(vraim::BodyYaw(&ownBody) ? ownBody : vrm::YawOf(centreRot));   // VrAimMode: own body yaw
    const vrm::Q headXr = vrm::Normalize(vrm::Mul(originYawInv, ToQ(frameViews[0].pose.orientation)));
    vrm::Q synth{};
    const vrm::Q rot = vrm::Normalize(vrm::Mul(body, vraim::SyntheticHead(&synth) ? synth : vrm::XrToCry(headXr)));
    vrm::V3 off{};
    if (options.position) {
        const vrm::V3 p0 = ToV(frameViews[0].pose.position), p1 = ToV(frameViews[1].pose.position);
        const vrm::V3 rel = vrm::Rotate(originYawInv, {(p0.x + p1.x) / 2 - originPos.x, (p0.y + p1.y) / 2 - originPos.y, (p0.z + p1.z) / 2 - originPos.z});
        const vrm::V3 relCry = vrm::XrToCry(rel);
        off = vrm::Rotate(body, {relCry.x * options.worldScale, relCry.y * options.worldScale, relCry.z * options.worldScale});
    }
    std::memcpy(viewCopy, camera, sizeof viewCopy);
    float out12[12];
    vrm::ToMatrix(rot, {gameCentre[3] + off.x, gameCentre[7] + off.y, gameCentre[11] + off.z}, out12);
    std::memcpy(viewCopy, out12, sizeof out12);
    updateFrustum(viewCopy);
    ++viewRotated;
    return true;
}

// E025: hardware execute breakpoint on the main thread at the view update's `call [rax+0x338]`
// (exe+0x366CA5, after `lea rdx,[rsp+0x50]`): the camera argument is replaced by the rotated copy.
// Independent of which object the call goes through. Other single-step exceptions pass on.
LONG CALLBACK ViewBreakpoint(EXCEPTION_POINTERS* info)
{
    if (info->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP ||
        info->ContextRecord->Rip != reinterpret_cast<DWORD64>(exe + rvaViewCallInsn)) return EXCEPTION_CONTINUE_SEARCH;
    CONTEXT* c = info->ContextRecord;
    viewCallers[0] = rvaViewCallInsn; ++viewCallerHits[0];
    const void* view = reinterpret_cast<const void*>(c->R15);
    if (view != activeView) {
        // E041 diagnostic: which view object the game updates (gameplay vs Track View camera).
        ++viewSwitches;
        if (viewLogs < 40) {
            ++viewLogs;
            std::uint32_t d[24]{};
            float cam[13]{};
            bool okView = true, okCam = true;
            __try { std::memcpy(d, view, sizeof d); } __except (EXCEPTION_EXECUTE_HANDLER) { okView = false; }
            __try { if (c->Rdx) std::memcpy(cam, reinterpret_cast<const void*>(c->Rdx), sizeof cam); else okCam = false; } __except (EXCEPTION_EXECUTE_HANDLER) { okCam = false; }
            Log("vrcam-view: view object %p -> %p (switch %ld) tick=%llu camera fov=%.1f pos=(%.2f %.2f %.2f)%s dwords:",
                activeView, view, viewSwitches, GetTickCount64(), okCam ? cam[12] * 57.29578f : 0.f, cam[3], cam[7], cam[11], okCam ? "" : " (camera unreadable)");
            if (okView) for (int i = 0; i < 24; ++i) Log(" %08X", d[i]); else Log(" unreadable");
            Log("\n");
        }
        activeView = view;
    }
    if (cutscene.load()) {   // E041: culling/streaming with the scripted camera itself
        if (!viewPoseFresh) { AcquirePose(); viewPoseFresh = true; }
        gameCentreValid = false;
        if (options.cutsceneWide && c->Rdx) {   // B005: cull and stream for the 16:9 frame the eyes draw
            std::memcpy(viewCopy, reinterpret_cast<const void*>(c->Rdx), sizeof viewCopy);
            WidenCamera(viewCopy);
            c->Rdx = reinterpret_cast<DWORD64>(viewCopy); ++wideViews;
        }
    } else if (c->Rdx && cullLive && RotateViewCamera(reinterpret_cast<const void*>(c->Rdx))) c->Rdx = reinterpret_cast<DWORD64>(viewCopy);
    c->Dr6 = 0;
    c->EFlags |= 0x10000;   // RF: execute the instruction without trapping again
    return EXCEPTION_CONTINUE_EXECUTION;
}
#endif

// Render thread: observe each camera's view matrix (row-major, rows 0..2 x cols 0..2 hold the
// camera axes: column 0 right, 1 up, 2 forward) and match it to an eye we built.
// Render thread: slot +0xBD8 receives (projection, view) of every rendered camera (E023 diag:
// the first argument carries our asymmetric projection). Match the view against the eye cameras
// built in the last frames: rotation (both axis conventions are tried and counted) and position
// (the eyes share a rotation, only their positions differ).
float MatchDistance(const float* v, const EyeBuilt& e, int convention)
{
    const float* right = e.rot; const float* forward = e.rot + 3; const float* up = e.rot + 6;
    float d = 0;
    for (int i = 0; i < 3; ++i) {
        const float vr = convention ? v[0 * 4 + i] : v[i * 4 + 0];
        const float vu = convention ? v[1 * 4 + i] : v[i * 4 + 1];
        const float vf = convention ? v[2 * 4 + i] : v[i * 4 + 2];
        d += std::fabs(vr - right[i]) + std::fabs(vu - up[i]) + std::fabs(vf + forward[i]);   // view looks down -Z: third column is -forward (E023 diag)
    }
    const float tr = -(right[0] * e.pos[0] + right[1] * e.pos[1] + right[2] * e.pos[2]);
    const float tu = -(up[0] * e.pos[0] + up[1] * e.pos[1] + up[2] * e.pos[2]);
    const float tf = (forward[0] * e.pos[0] + forward[1] * e.pos[1] + forward[2] * e.pos[2]);
    const float t0 = convention ? v[3] : v[12], t1 = convention ? v[7] : v[13], t2 = convention ? v[11] : v[14];
    return d + (std::fabs(t0 - tr) + std::fabs(t1 - tu) + std::fabs(t2 - tf)) * 0.1f;   // 1 cm counts like 1e-3 of rotation
}

void __fastcall HookRtMatrices(void* renderer, const float* projection, const float* view)
{
    ++stats.rtCalls;
    if (view) {   // diagnostic: keep the last 12 view matrices for the report
        std::memcpy(recentViews[recentNext % 12], view, sizeof(float) * 16);
        ++recentNext;
    }
    if (view) {
        const std::uint64_t last = builtSeq.load();
        std::scoped_lock lock(ringLock);
        float best = 1e9f; int bestEye = -1, bestConvention = 0; const EyeBuilt* bestEntry{};
        for (int k = 0; k < ringSize; ++k) {
            const std::uint64_t seq = last >= static_cast<std::uint64_t>(k) ? last - k : 0;
            if (!seq) break;
            for (int eye = 0; eye < 2; ++eye) {
                const EyeBuilt& e = ring[seq % ringSize][eye];
                if (e.seq != seq) continue;
                for (int convention = 0; convention < 2; ++convention) {
                    const float d = MatchDistance(view, e, convention);
                    // Equal eyes (zero IPD, e.g. headset not worn): the first match of a frame is the left eye.
                    const bool tie = bestEntry && bestEntry->seq == e.seq && std::fabs(d - best) < 1e-5f;
                    if (d < best - 1e-5f || (tie && matchedThisFrame[bestEye] && !matchedThisFrame[eye])) {
                        best = d; bestEye = eye; bestEntry = &e; bestConvention = convention;
                    }
                }
            }
        }
        if (bestEntry && best < 3e-3f) {
            matched[bestEye] = *bestEntry;
            matchedThisFrame[bestEye] = true;
            {   // D027: the renderer now draws this eye; foveation binds that eye's rate map
                const XrFovf& r = bestEntry->fov; const XrFovf& l = bestEntry->lensFov;
                fovea::SetEye(bestEye, std::tan(r.angleLeft), std::tan(r.angleRight), std::tan(r.angleUp), std::tan(r.angleDown),
                              std::tan(l.angleLeft), std::tan(l.angleRight), std::tan(l.angleUp), std::tan(l.angleDown));
                xrdiag::OnEyeStart(bestEye);   // E087: save the finished left eye at the right eye's start
                eyedepth::OnEye(bestEye);   // E074: the left eye's depth target is copied when the right eye starts
            }
            if (projection) { std::memcpy(matchedProj[bestEye], projection, sizeof(float) * 16); haveProj[bestEye] = true; }
            ++stats.rtMatched[bestEye];
            ++stats.convention[bestConvention];
        } else if (best < stats.bestMiss) stats.bestMiss = best;
    }
    originalRtMatrices(renderer, projection, view);
}

bool Verify(const void* address, const unsigned char* bytes, size_t count, const char* what)
{
    if (!std::memcmp(address, bytes, count)) return true;
    Log("vrcam: %s bytes differ; refused (no change made)\n", what);
    return false;
}

bool PatchSlot(void** slot, void* expected, void* replacement)
{
    DWORD old{};
    if (*slot != expected || !VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return false;
    *slot = replacement;
    VirtualProtect(slot, sizeof(void*), old, &old);
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    return true;
}

void SetCullFov()
{
    // IConsole::GetCVar at vtable +0xB8, ICVar::GetFVal at +0x20 (both seen in live code, E023).
    // ICVar::Set(float) at +0x40 is an inference (MSVC groups the Set overloads in reverse
    // order; Set(int) at +0x38 is seen in live code). Refuse unless GetFVal reads back the value.
    void* console{};
    std::memcpy(&console, exe + rvaConsoleGlobal, 8);
    if (!console) { Log("vrcam: console missing; cl_fov unchanged\n"); cullFovFailed = true; return; }
    using GetCVarFn = void*(__fastcall*)(void*, const char*);
    using GetFValFn = float(__fastcall*)(void*);
    using SetFloatFn = void(__fastcall*)(void*, float);
    void* var = (*reinterpret_cast<GetCVarFn**>(console))[0xB8 / 8](console, "cl_fov");
    if (!var) { Log("vrcam: cl_fov not found\n"); cullFovFailed = true; return; }
    void** table = *reinterpret_cast<void***>(var);
    const float before = reinterpret_cast<GetFValFn>(table[0x20 / 8])(var);
    if (!(before > 10 && before < 170)) { Log("vrcam: cl_fov=%g unexpected; unchanged\n", before); cullFovFailed = true; return; }
    if (cullFovOriginal == 0) cullFovOriginal = before;
    cullFovVar = var;
    reinterpret_cast<SetFloatFn>(table[0x40 / 8])(var, options.cullFov);
    float after = reinterpret_cast<GetFValFn>(table[0x20 / 8])(var);
    Log("vrcam: cl_fov %g -> %g (requested %g)%s\n", before, after, options.cullFov,
        std::fabs(after - options.cullFov) < 0.01f ? "" : " NOT applied");
    if (std::fabs(after - options.cullFov) < 0.01f) { cullFovStore = nullptr; cullFovLive = true; return; }
    // E024: Set clamps (80). The view code reads GetFVal every frame (exe+0x3DDB38), so store the
    // value in the variable object itself — only if exactly one float in it equals the clamped
    // value, and keep it only if GetFVal then returns the request; otherwise restore.
    auto* bytes = static_cast<std::uint8_t*>(var);
    int found = -1, count = 0;
    for (int offset = 8; offset < 0x100; offset += 4) {
        float v;
        __try { std::memcpy(&v, bytes + offset, 4); } __except (EXCEPTION_EXECUTE_HANDLER) { break; }
        if (v == after) { found = offset; ++count; }
    }
    // Not inside the object: a registered external float (pointer member) — check what each
    // pointer-sized member points at.
    std::uint8_t* target = count == 1 ? bytes + found : nullptr;
    int pointerHits = 0;
    if (count == 0) {
        for (int offset = 8; offset < 0x100; offset += 8) {
            std::uint8_t* p{};
            float v{};
            __try {
                std::memcpy(&p, bytes + offset, 8);
                if (reinterpret_cast<std::uintptr_t>(p) < 0x10000 || (reinterpret_cast<std::uintptr_t>(p) & 3)) continue;
                std::memcpy(&v, p, 4);
            } __except (EXCEPTION_EXECUTE_HANDLER) { continue; }
            if (v == after) { target = p; found = offset; ++pointerHits; }
        }
    }
    if (!target || (count == 0 && pointerHits != 1)) {
        Log("vrcam: cl_fov direct store refused (%d fields, %d pointed-to floats)\n", count, pointerHits);
        cullFovFailed = true;
        return;
    }
    const float requested = options.cullFov;
    std::memcpy(target, &requested, 4);
    const float check = reinterpret_cast<GetFValFn>(table[0x20 / 8])(var);
    if (std::fabs(check - requested) < 0.01f) {
        Log("vrcam: cl_fov direct store (%s var+0x%X): %g -> %g (read back)\n", count ? "field" : "via pointer", found, after, check);
        cullFovStore = target;
        cullFovLive = true;
    } else {
        std::memcpy(target, &after, 4);
        Log("vrcam: cl_fov direct store (%s var+0x%X) not read back (%g); restored %g\n", count ? "field" : "via pointer", found, check, after);
        cullFovFailed = true;
    }
}

DWORD WINAPI Install(LPVOID)
{
    exe = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
    // The renderer exists only after device creation; wait for it (up to 5 minutes).
    void* renderer{};
    for (int i = 0; i < 600 && !renderer; ++i) { Sleep(500); std::memcpy(&renderer, exe + rvaRendererGlobal, 8); }
    if (!renderer) { Log("vrcam: renderer never appeared; not installed\n"); return 0; }
    void** table = *reinterpret_cast<void***>(renderer);
    if (reinterpret_cast<std::uint8_t*>(table) != exe + rvaRendererVtable) { Log("vrcam: renderer vtable at unexpected place; refused\n"); return 0; }
    if (!Verify(exe + rvaLeftCall, callBytes, sizeof callBytes, "left eye call site") ||
        !Verify(exe + rvaRightCall, callBytes, sizeof callBytes, "right eye call site") ||
        !Verify(exe + rvaSetCamera, setCameraHead, sizeof setCameraHead, "SetCamera") ||
        !Verify(exe + rvaRtMatrices, rtMatricesHead, sizeof rtMatricesHead, "render-thread camera matrices") ||
        !Verify(exe + rvaSetFrustum, setFrustumHead, sizeof setFrustumHead, "CCamera::SetFrustum") ||
        !Verify(exe + rvaUpdateFrustum, updateFrustumHead, sizeof updateFrustumHead, "CCamera frustum update")) return 0;
    originalSetCamera = reinterpret_cast<SetCameraFn>(exe + rvaSetCamera);
    originalRtMatrices = reinterpret_cast<RtMatricesFn>(exe + rvaRtMatrices);
    setFrustum = reinterpret_cast<SetFrustumFn>(exe + rvaSetFrustum);
    updateFrustum = reinterpret_cast<UpdateFrustumFn>(exe + rvaUpdateFrustum);
    // Render-thread observer first, so the first built frame can already be matched.
    if (!PatchSlot(table + slotRtMatrices / 8, exe + rvaRtMatrices, reinterpret_cast<void*>(&HookRtMatrices))) {
        Log("vrcam: slot +0xBD8 not as expected; refused\n"); return 0;
    }
    if (!PatchSlot(table + slotSetCamera / 8, exe + rvaSetCamera, reinterpret_cast<void*>(&HookSetCamera))) {
        Log("vrcam: slot +0x178 not as expected; observer only\n"); return 0;
    }
    setCameraHooked.store(true);
    Log("vrcam: armed rotation=%d runtimeFov=%d symmetricFov=%d position=%d worldScale=%.3f ipdScale=%.3f predictFrames=%d\n",
        options.rotation, options.runtimeFov, options.symmetricFov, options.position, options.worldScale, options.ipdScale, options.predictFrames);
    if (options.abHotkeys) Log("vrcam-ab: live A/B on (Ctrl+F1 fov mode, Ctrl+F2 6DoF, Ctrl+F3 culling follow, Ctrl+F4 cl_fov, Ctrl+F5 capture, Ctrl+F12 end)\n");
#ifdef RAPTURE_OPENXR
    if (options.cullFollowHead) {
        if (!Verify(exe + rvaViewCall, viewCallBytes, sizeof viewCallBytes, "view update SetViewCamera call")) {
            Log("vrcam: culling stays with the game camera\n");
        } else if (!AddVectoredExceptionHandler(1, ViewBreakpoint)) {
            Log("vrcam: no exception handler; culling stays with the game camera\n");
        } else {
            // The main thread is the one that builds the eye cameras; wait for it, then arm Dr0.
            for (int i = 0; i < 1200 && !mainThreadId.load(); ++i) Sleep(250);
            const DWORD id = mainThreadId.load();
            HANDLE thread = id ? OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT, FALSE, id) : nullptr;
            bool armed = false;
            if (thread && SuspendThread(thread) != static_cast<DWORD>(-1)) {
                CONTEXT c{};
                c.ContextFlags = CONTEXT_DEBUG_REGISTERS;
                if (GetThreadContext(thread, &c) && !(c.Dr7 & 0x3)) {   // only Dr0 must be free (E028 skyfix uses Dr1)
                    c.Dr0 = reinterpret_cast<DWORD64>(exe + rvaViewCallInsn);
                    c.Dr7 = (c.Dr7 & ~0xF0003ull) | 1ull;   // L0, RW0=00 execute, LEN0=00
                    c.Dr6 = 0;
                    armed = SetThreadContext(thread, &c) != FALSE;
                }
                ResumeThread(thread);
            }
            if (thread) CloseHandle(thread);
            Log("vrcam: culling camera follows the head: execute breakpoint at exe+0x%X on main thread %lu %s\n",
                rvaViewCallInsn, id, armed ? "armed" : "NOT armed");
        }
    }
#endif
    // E041: with the cutscene rule the frames stay on the cinema screen until cl_fov is forced, so force it sooner.
    if (options.cullFov > 0) { Sleep(options.cutsceneScreen ? 5000 : 20000); SetCullFov(); }
    return 0;
}
}

void Arm(const std::filesystem::path& log, const Options& o)
{
    logPath = log;
    options = o;
    if (!options.rotation) return;
    if (HANDLE thread = CreateThread(nullptr, 0, Install, nullptr, 0, nullptr)) CloseHandle(thread);
}

#ifdef RAPTURE_OPENXR
void RequestRecentre() { recentreRequest.store(true); }
bool CutsceneActive() { return cutscene.load(); }
void LogWide() { if (wideEyes || wideViews) { Log("vrcam-cut: 16:9 frustum eyes=%ld cullViews=%ld\n", wideEyes, wideViews); wideEyes = wideViews = 0; } }
bool CutsceneWide() { return options.cutsceneWide && cutscene.load(); }
bool CutsceneWideFrame() { const unsigned n = wideFrames.load(); const bool fresh = n != wideSeen; wideSeen = n; return fresh; }
// E065: the latest matched pose/FOV per eye (this frame's when matched, else the previous one), without clearing.
// Render thread (HUD draws, before the submit takes the frame).
bool PeekRenderedViews(XrPosef pose[2], XrFovf fov[2])
{
    if (cutscene.load()) return false;
    for (int eye = 0; eye < 2; ++eye) {
        if (matched[eye].fov.angleRight - matched[eye].fov.angleLeft <= 0) return false;
        pose[eye] = matched[eye].pose; fov[eye] = matched[eye].fov;
    }
    return true;
}
bool TakeSceneFrame()
{
    if (!setCameraHooked.load()) return true;
    const unsigned n = sceneFrames.load();
    const bool scene = n != sceneSeen;
    sceneSeen = n;
    return scene;
}

float takenRot[2][9]{};
float takenPos[2][3]{};
float takenClip[2]{};
float takenJitter[2][2]{};
bool takenRotOk[2]{};

bool RenderedClip(float& nearPlane, float& farPlane)
{
    nearPlane = takenClip[0]; farPlane = takenClip[1];
    return takenRotOk[0] && farPlane > nearPlane && nearPlane > 0;
}

bool RenderedJitter(float jitterX[2], float jitterY[2])
{
    for (int e = 0; e < 2; ++e) { jitterX[e] = takenJitter[e][0]; jitterY[e] = takenJitter[e][1]; }
    return takenRotOk[0] && takenRotOk[1];
}

bool RenderedWorldRotation(float rot[2][9], bool ok[2], float pos[2][3])
{
    for (int eye = 0; eye < 2; ++eye) {
        ok[eye] = takenRotOk[eye]; std::memcpy(rot[eye], takenRot[eye], sizeof takenRot[eye]);
        if (pos) std::memcpy(pos[eye], takenPos[eye], sizeof takenPos[eye]);
    }
    return ok[0] && ok[1];
}

bool TakeRenderedViews(XrPosef pose[2], XrFovf fov[2], bool ok[2])
{
    const bool cut = cutscene.load();   // E041: a stale ring entry must not bring the projection layer back
    for (int eye = 0; eye < 2; ++eye) {
        ok[eye] = matchedThisFrame[eye] && !cut;
        takenRotOk[eye] = ok[eye];
        if (ok[eye]) {
            pose[eye] = matched[eye].pose; fov[eye] = matched[eye].fov;
            // E063: Cry columns (right, forward, up) -> OpenXR eye axes (x = right, y = up, z = -forward).
            const float* r = matched[eye].rot;
            for (int i = 0; i < 3; ++i) { takenRot[eye][i] = r[i]; takenRot[eye][3 + i] = r[6 + i]; takenRot[eye][6 + i] = -r[3 + i]; }
            std::memcpy(takenPos[eye], matched[eye].pos, sizeof takenPos[eye]);
            takenJitter[eye][0] = matched[eye].jitter[0]; takenJitter[eye][1] = matched[eye].jitter[1];
            if (eye == 0) std::memcpy(takenClip, matched[eye].clip, sizeof takenClip);
        }
        matchedThisFrame[eye] = false;
    }
    if (ok[0] && ok[1]) ++stats.submitted; else if (ok[0] || ok[1]) ++stats.submittedPartial;
    const DWORD now = GetTickCount();
    if (!lastReport) lastReport = now;
    if (now - lastReport >= 10000) {
        if (diagReports < 3 && stats.built > 0) {
            ++diagReports;
            const std::uint64_t seq = builtSeq.load();
            for (int eye = 0; eye < 2; ++eye) {
                const EyeBuilt& e = ring[seq % ringSize][eye];
                Log("vrcam-diag: built seq=%llu eye=%d rot(cols r,f,u)=", e.seq, eye);
                for (float v : e.rot) Log(" %.4f", v);
                Log("\n");
            }
            for (int k = 0; k < 12; ++k) {
                const float* v = recentViews[(recentNext + k) % 12];
                Log("vrcam-diag: view %d =", k);
                for (int i = 0; i < 16; ++i) Log(" %.4f", v[i]);
                Log("\n");
            }
        }
#ifdef RAPTURE_OPENXR
        // Projection check: what the render thread received vs the FOV submitted for the same eye.
        // Expected for an off-centre D3D projection: xs=2/(tr-tl), ys=2/(tu-td), a=(tl+tr)/(tl-tr), b=(tu+td)/(td-tu).
        for (int eye = 0; eye < 2; ++eye) {
            if (!haveProj[eye]) continue;
            const float* P = matchedProj[eye];
            const XrFovf& f = matched[eye].fov;
            const float tl = std::tan(f.angleLeft), tr = std::tan(f.angleRight), tu = std::tan(f.angleUp), td = std::tan(f.angleDown);
            Log("vrcam-proj: eye=%d P0=%.4f P5=%.4f P8=%.4f P9=%.4f P2=%.4f P6=%.4f P10=%.4f P11=%.4f P14=%.4f P15=%.4f expect xs=%.4f ys=%.4f a=%.4f b=%.4f\n",
                eye, P[0], P[5], P[8], P[9], P[2], P[6], P[10], P[11], P[14], P[15], 2.0f / (tr - tl), 2.0f / (tu - td), (tl + tr) / (tl - tr), (tu + td) / (td - tu));
            haveProj[eye] = false;
        }
#endif
        Log("vrcam: centreFovDeg=%.1f viewRotated=%ld\n", lastCentreFov.load() * 57.2958f, viewRotated);
        viewRotated = 0;
        if (viewCallers[0]) {
            Log("vrcam: SetViewCamera callers");
            for (int k = 0; k < 4 && viewCallers[k]; ++k) { Log(" %X:%ld", viewCallers[k], viewCallerHits[k]); viewCallerHits[k] = 0; }
            Log("\n");
        }
        if (options.cutsceneScreen || viewSwitches)
            Log("vrcam-cut: active=%d frames=%ld enters=%ld leaves=%ld fovDeg=%.1f cl_fov=%.0f(%s) view=%p viewSwitches=%ld\n",
                cutscene.load() ? 1 : 0, cutFrames, cutEnters, cutLeaves, cutFovDeg, options.cullFov, cullFovLive ? "live" : "not set",
                activeView, viewSwitches);
        LogWide();
        cutFrames = 0;
        Log("vrcam: built=%ld centreMismatch=%ld noPose=%ld rtCalls=%ld matchedL=%ld matchedR=%ld framesBoth=%ld framesOne=%ld bestMiss=%.5f conventionCols=%ld conventionRows=%ld\n",
            stats.built, stats.centreMismatch, stats.noPose, stats.rtCalls, stats.rtMatched[0], stats.rtMatched[1],
            stats.submitted, stats.submittedPartial, stats.bestMiss, stats.convention[0], stats.convention[1]);
        stats = {};
        lastReport = now;
    }
    return ok[0] || ok[1];
}
#endif
}
