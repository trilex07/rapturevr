// See xr_laser.h.
#define XR_NO_PROTOTYPES
#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#include "xr_laser.h"
#include <openxr/openxr_platform.h>
#include <wrl/client.h>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <condition_variable>
#include <mutex>
#include <string>
#include <vector>
#include "laser_math.h"
#include "menu_pointer.h"
#include "vr_panel.h"
#include "vr_aim.h"
#include "vr_settings.h"
#include "foveation.h"
#include "xr_input.h"
#include "game_cfg.h"
#include "xr_screen.h"
#include "xr_framegen.h"
#include "xr_dlss.h"

namespace xrlaser {
using Microsoft::WRL::ComPtr;
namespace {
enum Img { Ray = 0, Dot = 1, Panel = 2, ImgCount = 3 };
constexpr int kRayW = 8, kRayH = 128, kDotS = 64;
constexpr float kRayWidth = 0.006f, kDotSize = 0.035f, kPanelGap = 0.06f, kRayMiss = 2.5f;

struct State {
    std::filesystem::path log;
    bool enabled{}, panelOn{}, steps{}, ready{};
    PFN_xrCreateSwapchain CreateSwapchain{};
    PFN_xrEnumerateSwapchainImages EnumerateImages{};
    PFN_xrAcquireSwapchainImage Acquire{};
    PFN_xrWaitSwapchainImage Wait{};
    PFN_xrReleaseSwapchainImage Release{};
    XrSession session{XR_NULL_HANDLE};
    std::array<XrSwapchain, ImgCount> chains{};
    std::array<std::vector<XrSwapchainImageD3D11KHR>, ImgCount> images;
    std::array<ComPtr<ID3D11Texture2D>, ImgCount> sources;
    std::array<XrExtent2Di, ImgCount> size{{{kRayW, kRayH}, {kDotS, kDotS}, {vrpanel::Width, vrpanel::ExpandedHeight}}};
    std::array<bool, ImgCount> uploaded{};
    std::array<std::vector<std::uint8_t>, ImgCount> pending;   // CPU image waiting for upload
    std::mutex lock;                 // model + pending panel image (render thread and step thread)
    vrpanel::Model model, drawn;
    bool drawnValid{};
    bool pointerOn{}, triggerWas{};
    int target{};                    // 0 none, 1 screen, 2 panel (for logging)
    DWORD lastReport{};
    long framesShown{}, framesTracked{}, screenHits{}, panelHits{}, panelClicks{};
    // E047: the panel is rendered on a worker thread (GDI+ skin ~20 ms; play2 stalled the render thread ~0.5 s per
    // hover change). The render thread posts the model it wants and uploads the finished image when it is ready.
    std::mutex jobLock;
    std::condition_variable jobWake;
    bool jobPending{}, jobDone{}, workerStarted{};
    vrpanel::Model jobModel, jobResultModel;
    std::vector<std::uint8_t> jobResult;
    vrpanel::Model requested;
    bool requestedValid{};
};
State& s = *new State;   // process lifetime

DWORD WINAPI PanelWorker(LPVOID)
{
    for (;;) {
        vrpanel::Model want;
        {
            std::unique_lock<std::mutex> guard(s.jobLock);
            s.jobWake.wait(guard, [] { return s.jobPending; });
            want = s.jobModel;
            s.jobPending = false;
        }
        std::vector<std::uint8_t> rgba;
        if (!vrpanel::Render(want, rgba)) continue;
        std::lock_guard<std::mutex> guard(s.jobLock);
        s.jobResult.swap(rgba);
        s.jobResultModel = want;
        s.jobDone = true;
    }
}

void Log(const char* format, ...)
{
    FILE* file{};
    if (_wfopen_s(&file, s.log.c_str(), L"a") || !file) return;
    va_list arguments;
    va_start(arguments, format);
    vfprintf(file, format, arguments);
    va_end(arguments);
    fclose(file);
}

laser::V3 V(const XrVector3f& v) { return {v.x, v.y, v.z}; }
laser::Q Qt(const XrQuaternionf& q) { return {q.w, q.x, q.y, q.z}; }
XrPosef ToXr(const laser::Pose& p) { return {{p.q.x, p.q.y, p.q.z, p.q.w}, {p.p.x, p.p.y, p.p.z}}; }

std::vector<std::uint8_t> RayImage()
{
    std::vector<std::uint8_t> px(kRayW * kRayH * 4);
    for (int y = 0; y < kRayH; ++y)
        for (int x = 0; x < kRayW; ++x) {
            // Soft edges across; image row 0 is the quad's top (+Y = towards the hit), so the ray fades out towards the hit.
            const float across = 1.f - std::fabs((x + 0.5f) / kRayW * 2.f - 1.f);
            const float along = 0.35f + 0.65f * (y + 0.5f) / kRayH;
            const float a = (across > 0.5f ? 1.f : across * 2.f) * along * 0.85f;
            const size_t i = (static_cast<size_t>(y) * kRayW + x) * 4;
            px[i] = static_cast<std::uint8_t>(110 * a); px[i + 1] = static_cast<std::uint8_t>(220 * a);
            px[i + 2] = static_cast<std::uint8_t>(255 * a); px[i + 3] = static_cast<std::uint8_t>(255 * a);
        }
    return px;
}

std::vector<std::uint8_t> DotImage()
{
    std::vector<std::uint8_t> px(kDotS * kDotS * 4);
    for (int y = 0; y < kDotS; ++y)
        for (int x = 0; x < kDotS; ++x) {
            const float dx = (x + 0.5f) / kDotS * 2.f - 1.f, dy = (y + 0.5f) / kDotS * 2.f - 1.f;
            const float r = std::sqrt(dx * dx + dy * dy);
            const float a = r > 1.f ? 0.f : r > 0.88f ? (1.f - r) / 0.12f : 1.f;
            const bool rim = r > 0.62f;
            const size_t i = (static_cast<size_t>(y) * kDotS + x) * 4;
            px[i] = static_cast<std::uint8_t>((rim ? 60 : 255) * a); px[i + 1] = static_cast<std::uint8_t>((rim ? 190 : 255) * a);
            px[i + 2] = static_cast<std::uint8_t>((rim ? 230 : 255) * a); px[i + 3] = static_cast<std::uint8_t>(255 * a);
        }
    return px;
}

bool Upload(ID3D11DeviceContext* context, int img, const std::vector<std::uint8_t>& px)
{
    uint32_t index{};
    XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    if (XR_FAILED(s.Acquire(s.chains[img], &acquire, &index))) return false;
    XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    wait.timeout = XR_INFINITE_DURATION;
    const bool waited = XR_SUCCEEDED(s.Wait(s.chains[img], &wait));
    if (waited) {
        context->UpdateSubresource(s.sources[img].Get(), 0, nullptr, px.data(), s.size[img].width * 4, 0);
        context->CopyResource(s.images[img][index].texture, s.sources[img].Get());
    }
    XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    s.Release(s.chains[img], &release);
    if (waited) s.uploaded[img] = true;
    return waited;
}

void SavePanel(const std::vector<std::uint8_t>& rgba, const char* why)
{
    wchar_t local[MAX_PATH]{};
    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH)) return;
    static int n{};
    const auto path = std::filesystem::path(local) / L"RaptureVR" / L"captures" /
                      (L"panel-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(++n) + L".bmp");
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    Log("vr-panel: %s -> %ls (%s)\n", why, path.filename().c_str(), vrpanel::SaveBmp(rgba, path.c_str()) ? "saved" : "save failed");
}

// Live values shown in the panel (aim mode in effect, foveation row, locomotion and view values); s.lock held.
const wchar_t* const kSaved = L"Saved – kept after a restart.";
const wchar_t* const kSaveFailed = L"Could not save the settings file (see RaptureVR.log).";
const wchar_t* const kDefaults = L"Defaults restored (RaptureVR.ini values).";
const wchar_t* const kAutoSave = L"Changes are saved automatically.";
ULONGLONG recentreTick{};
void RefreshModel()
{
    s.model.active = vraim::WalkMode();   // E072: head walk by stick rotation needs no located write
    s.model.foveaMode = vrsettings::FoveationMode();
    s.model.foveaAvailable = vrsettings::FoveationAvailable();
    s.model.foveaStatus = fovea::StatusLabel();
    s.model.walkSpeed = vrsettings::WalkSpeedPercent();
    s.model.snapDeg = vrsettings::SnapTurnDeg();
    s.model.turnSpeed = vrsettings::TurnSpeedPercent();
    s.model.screenDeg = vrsettings::ScreenFovDeg();
    s.model.sharpen = vrsettings::SharpenPercent();
    s.model.vignette = vrsettings::VignetteMode();
    s.model.colour = vrsettings::ColourBoost();
    s.model.seated = vrsettings::Seated();
    s.model.canted = vrsettings::Canted();
    s.model.cantedActive = vrsettings::CantedStart();
    s.model.tilt = vrsettings::TiltMode();
    s.model.leftHanded = vrsettings::LeftHanded();
    s.model.swapSticks = vrsettings::SwapSticks();
    s.model.scale = vrsettings::RenderScalePercent();
    s.model.aa = vrsettings::AntiAliasing();
    s.model.dlaaAvailable = xrdlss::Available();
    s.model.dlaaWindow = vrsettings::DlaaWindow(); s.model.dlaaArea = vrsettings::DlaaArea();
    s.model.dlssPreset = vrsettings::DlssPreset();
    s.model.dlssJitter = vrsettings::DlssJitter();
    s.model.triggers = vrsettings::AdaptiveTriggers();
    s.model.haptics = vrsettings::HapticsStrength();
    s.model.framegen = vrsettings::FrameGen();
    s.model.framegenAvailable = xrfg::Compiled();
    s.model.upscale = vrsettings::Upscale();
    {   // E073: percent in effect this session (the engine size is fixed at the start)
        int ow, oh, rw, rh, pct;
        s.model.upscaleActive = gamecfg::UpscaleStart(ow, oh, rw, rh, pct) ? pct : 0;
    }
    s.model.recentred = recentreTick && GetTickCount64() - recentreTick < 3000;
    if (!s.model.saveStatus || !*s.model.saveStatus) s.model.saveStatus = kAutoSave;
}

void Save(const char* why)
{
    std::string error;
    const bool ok = vrsettings::SaveUser(&error);
    s.model.saveStatus = ok ? kSaved : kSaveFailed;
    const vrsettings::Values v = vrsettings::Choices();
    if (ok) Log("vr-settings: saved (%s) to %ls: aim=%d fovea=%d walk=%d snap=%d turn=%d screen=%d sharpen=%d vignette=%d\n", why, vrsettings::UserFile().c_str(),
                v.aim, v.fovea, v.walk, v.snap, v.turn, v.screen, v.sharpen, v.vignette);
    else Log("vr-settings: save failed (%s): %s\n", why, error.c_str());
}

// Click on a panel element (render thread or step thread); s.lock held.
void PanelClick(int element)
{
    ++s.panelClicks;
    vrpanel::ClickResult result = vrpanel::Click(s.model, element);
    const int mode = result.aim;
    if (result.fovea >= 0) {
        vrsettings::SetFoveationMode(result.fovea);
        Log("vr-settings: FoveatedRendering -> %d (%s) from the VR panel\n", result.fovea,
            result.fovea == 2 ? "eye tracked" : result.fovea == 1 ? "fixed" : "off");
    }
    if (result.walkSpeed >= 0) {
        vrsettings::SetWalkSpeedPercent(result.walkSpeed);
        Log("vr-settings: VrWalkSpeed -> %d %% from the VR panel\n", vrsettings::WalkSpeedPercent());
    }
    if (result.snap >= 0) {
        vrsettings::SetSnapTurnDeg(result.snap);
        Log("vr-settings: VrSnapTurnDeg -> %d (%s) from the VR panel\n", vrsettings::SnapTurnDeg(), result.snap ? "snap" : "smooth");
    }
    if (result.turnSpeed >= 0) {
        vrsettings::SetTurnSpeedPercent(result.turnSpeed);
        Log("vr-settings: VrTurnSpeed -> %d %% from the VR panel\n", vrsettings::TurnSpeedPercent());
    }
    if (result.aa >= 0) {
        vrsettings::SetAntiAliasing(result.aa);
        Log("vr-settings: VrAntiAliasing -> %d from the VR panel\n", vrsettings::AntiAliasing());
    }
    if (result.dlaaWindow >= 0) vrsettings::SetDlaaWindow(result.dlaaWindow, result.dlaaArea);
    if (result.dlssPreset >= 0) {
        vrsettings::SetDlssPreset(result.dlssPreset);
        Log("vr-settings: VrDlssPreset -> %d (%s) from the VR panel (E086)\n", vrsettings::DlssPreset(), vrsettings::DlssPreset() ? "High/K" : "Low/F");
    }
    if (result.dlssJitter >= 0) {
        vrsettings::SetDlssJitter(result.dlssJitter);
        Log("vr-settings: XrDlssJitter -> %d from the VR panel (E086)\n", vrsettings::DlssJitter());
    }
    if (result.scale >= 0) {
        vrsettings::SetRenderScalePercent(result.scale);
        Log("vr-settings: VrRenderScale -> %d %% from the VR panel\n", vrsettings::RenderScalePercent());
    }
    if (result.tilt >= 0) {
        vrsettings::SetTiltMode(result.tilt);
        Log("vr-settings: VrTiltMode -> %d from the VR panel\n", vrsettings::TiltMode());
    }
    if (result.leftHanded >= 0) {   // D034: xr_input takes both over on the next frame
        vrsettings::SetLeftHanded(result.leftHanded);
        Log("vr-settings: VrLeftHanded -> %d from the VR panel\n", vrsettings::LeftHanded());
    }
    if (result.swapSticks >= 0) {
        vrsettings::SetSwapSticks(result.swapSticks);
        Log("vr-settings: VrSwapSticks -> %d from the VR panel\n", vrsettings::SwapSticks());
    }
    if (result.triggers >= 0) {
        vrsettings::SetAdaptiveTriggers(result.triggers);
        Log("vr-settings: VrAdaptiveTriggers -> %d from the VR panel\n", vrsettings::AdaptiveTriggers());
    }
    if (result.framegen >= 0) {
        vrsettings::SetFrameGen(result.framegen);
        Log("vr-settings: XrFrameGen -> %d (%s) from the VR panel\n", vrsettings::FrameGen(), vrsettings::FrameGen() == 2 ? "Quality: extrapolated frame" : vrsettings::FrameGen() ? "Quality: synthesized frame" : "Quality: repeat");
    }
    if (result.upscale >= 0) {   // E073
        vrsettings::SetUpscale(result.upscale);
        Log("vr-settings: XrUpscale -> %d (%s) from the VR panel; applies at the next start\n", vrsettings::Upscale(),
            vrsettings::Upscale() == 67 ? "render 0.67 per axis" : vrsettings::Upscale() == 50 ? "render 0.5 per axis" : "off");
    }
    if (result.canted >= 0) {   // E085 (B001)
        vrsettings::SetCanted(result.canted);
        Log("vr-settings: VrCameraCanted -> %d from the VR panel; applies at the next start (E085)\n", vrsettings::Canted());
    }
    if (result.haptics >= 0) {
        vrsettings::SetHapticsStrength(result.haptics);
        Log("vr-settings: VrHaptics -> %d from the VR panel\n", vrsettings::HapticsStrength());
    }
    if (result.colour >= 0) { vrsettings::SetColourBoost(result.colour); Log("vr-settings: VrColourBoost -> %d from the VR panel (E078)\n", vrsettings::ColourBoost()); }
    if (result.vignette >= 0) {
        vrsettings::SetVignetteMode(result.vignette);
        Log("vr-settings: VrVignette -> %d from the VR panel\n", vrsettings::VignetteMode());
    }
    if (result.sharpen >= 0) {
        vrsettings::SetSharpenPercent(result.sharpen);
        Log("vr-settings: VrSharpening -> %d %% from the VR panel\n", vrsettings::SharpenPercent());
    }
    if (result.screen >= 0) {
        vrsettings::SetScreenFovDeg(result.screen);
        Log("vr-settings: XrScreenFovDegrees -> %d from the VR panel\n", vrsettings::ScreenFovDeg());
    }
    Log("vr-panel: click element=%d expanded=%d tick=%llu\n", element, s.model.expanded, GetTickCount64());
    if (mode >= 0) {
        vrsettings::SetAimChoice(mode);
        // The aim/locomotion module decides what can take effect (stays 0 = game while its hooks are not verified).
        const int effective = vraim::SetMode(mode);
        vrsettings::SetAimMode(effective);
        Log("vr-settings: VrAimMode requested %d (%s) from the VR panel, in effect %d\n", mode,
            mode == 1 ? "head" : mode == 2 ? "controller" : "game", effective);
    }
    if (result.seated >= 0) {   // E079 (F001): the new posture becomes the reference: recentre, head height included
        vrsettings::SetSeated(result.seated);
        result.recentre = true;
        Log("vr-settings: VrSeated -> %d from the VR panel; recentring (E079)\n", vrsettings::Seated());
    }
    if (result.recentre) {
        // Same path as L3+R3: xr_screen recentres the head-tracked view (vr_camera) and re-anchors the cinema screen.
        xrinput::RequestRecentre();
        recentreTick = GetTickCount64();
        Log("vr-panel: recentre requested from the VR panel\n");
    }
    if (result.reset) {
        std::string error;
        const bool ok = vrsettings::ResetToDefaults(&error);
        const vrsettings::Values d = vrsettings::Choices();
        vraim::SetMode(d.aim);
        vrsettings::SetAimChoice(d.aim);
        s.model.aimMode = d.aim;
        s.model.saveStatus = ok ? kDefaults : kSaveFailed;
        Log("vr-settings: reset to defaults from the VR panel (%s): aim=%d fovea=%d walk=%d snap=%d turn=%d screen=%d; user file %ls\n",
            ok ? "file removed" : error.c_str(), d.aim, d.fovea, d.walk, d.snap, d.turn, d.screen, vrsettings::UserFile().c_str());
    }
    if (result.Changed()) Save("panel change");
}

DWORD WINAPI Steps(LPVOID)
{
    wchar_t local[MAX_PATH]{};
    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH)) return 0;
    const auto request = std::filesystem::path(local) / L"RaptureVR" / L"captures" / (L"laser-" + std::to_wstring(GetCurrentProcessId()) + L".req");
    Log("laser-step: waiting for request files\n");
    for (;;) {
        Sleep(100);
        std::error_code error;
        if (!std::filesystem::exists(request, error)) continue;
        char line[128]{};
        if (FILE* file{}; !_wfopen_s(&file, request.c_str(), L"r") && file) { fgets(line, sizeof line, file); fclose(file); }
        std::filesystem::remove(request, error);
        int u{}, v{};
        char word[16]{}, arg[16]{};
        const int n = sscanf_s(line, "%15s %15s", word, static_cast<unsigned>(sizeof word), arg, static_cast<unsigned>(sizeof arg));
        const bool coords = sscanf_s(line, "%*s %d %d", &u, &v) == 2;
        if (n >= 2 && !strcmp(word, "laser")) {
            if (coords) {
                // Like headset frames: the same position every ~11 ms for 300 ms.
                for (int f = 0; f < 27; ++f) { menuptr::Point(u / 1000.f, v / 1000.f); Sleep(11); }
                Log("laser-step: point %d %d tick=%llu\n", u, v, GetTickCount64());
            }
            else if (!strcmp(arg, "click")) { menuptr::Button(true); Sleep(120); menuptr::Button(false); }
            else if (!strcmp(arg, "off")) menuptr::Release();
            else Log("laser-step: unreadable '%s'\n", line);
        } else if (n >= 2 && !strcmp(word, "panel")) {
            std::vector<std::uint8_t> rgba;
            {
                std::lock_guard<std::mutex> guard(s.lock);
                RefreshModel();
                if (coords) {
                    s.model.hover = vrpanel::HitElement(s.model, u / 1000.f, v / 1000.f);
                    Log("laser-step: panel point %d %d -> element %d\n", u, v, s.model.hover);
                } else if (!strcmp(arg, "click")) PanelClick(s.model.hover);
                else Log("laser-step: unreadable '%s'\n", line);
                vrpanel::Render(s.model, rgba);
            }
            SavePanel(rgba, "step");
        } else Log("laser-step: unreadable '%s'\n", line);
    }
}
}

void Configure(const std::filesystem::path& log, bool anchored, bool pad)
{
    s.log = log;
    const auto ini = log.parent_path() / L"RaptureVR.ini";
    const bool want = GetPrivateProfileIntW(L"RaptureVR", L"XrLaser", 0, ini.c_str()) != 0;
    if (!want) return;
    if (!anchored || !pad) {
        Log("xr-laser: XrLaser needs XrScreenAnchored=1 and XrPad=1 (anchored=%d pad=%d); refused, trigger stays A\n", anchored, pad);
        return;
    }
    s.enabled = true;
    s.panelOn = GetPrivateProfileIntW(L"RaptureVR", L"XrVrPanel", 0, ini.c_str()) != 0;
    if (s.panelOn) {   // E045: panel art next to the game (tools/install.ps1); the plain look stays without it
        const auto ui = log.parent_path() / L"RaptureVR-ui";
        Log("xr-laser: panel skin %ls %s\n", ui.c_str(), vrpanel::LoadSkin(ui.wstring()) ? "loaded" : "not found (plain panel)");
    }
    s.steps = GetPrivateProfileIntW(L"RaptureVR", L"LaserSteps", 0, ini.c_str()) != 0;
    s.model.aimMode = vrsettings::AimChoice();   // the INI / user-file choice; `active` is refreshed from vraim every frame
    RefreshModel();
    Log("xr-laser: requested (panel=%d steps=%d VrAimMode=%d)\n", s.panelOn, s.steps, s.model.aimMode);
    menuptr::Arm(log);
    if (s.steps) if (HANDLE thread = CreateThread(nullptr, 0, Steps, nullptr, 0, nullptr)) CloseHandle(thread);
}

bool EditingSettings() { return s.model.expanded; }
bool Enabled() { return s.enabled; }

bool Create(PFN_xrGetInstanceProcAddr get, XrInstance instance, XrSession session, ID3D11Device* device, int64_t format)
{
    if (!s.enabled) return false;
    s.session = session;
#define LOADFN(var, name) if (XR_FAILED(get(instance, name, reinterpret_cast<PFN_xrVoidFunction*>(&s.var))) || !s.var) { Log("xr-laser: %s missing; laser off\n", name); s.enabled = false; return false; }
    LOADFN(CreateSwapchain, "xrCreateSwapchain") LOADFN(EnumerateImages, "xrEnumerateSwapchainImages")
    LOADFN(Acquire, "xrAcquireSwapchainImage") LOADFN(Wait, "xrWaitSwapchainImage") LOADFN(Release, "xrReleaseSwapchainImage")
#undef LOADFN
    for (int img = 0; img < ImgCount; ++img) {
        XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        info.usageFlags = XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
        info.format = format;
        info.sampleCount = 1;
        info.width = s.size[img].width;
        info.height = s.size[img].height;
        info.faceCount = info.arraySize = info.mipCount = 1;
        uint32_t count{};
        if (XR_FAILED(s.CreateSwapchain(session, &info, &s.chains[img])) || XR_FAILED(s.EnumerateImages(s.chains[img], 0, &count, nullptr))) {
            Log("xr-laser: layer image %d failed; laser off\n", img); s.enabled = false; return false;
        }
        s.images[img].resize(count, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});
        if (XR_FAILED(s.EnumerateImages(s.chains[img], count, &count, reinterpret_cast<XrSwapchainImageBaseHeader*>(s.images[img].data())))) {
            Log("xr-laser: layer images %d failed; laser off\n", img); s.enabled = false; return false;
        }
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = s.size[img].width;
        desc.Height = s.size[img].height;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = static_cast<DXGI_FORMAT>(format);
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &s.sources[img]))) { Log("xr-laser: source texture %d failed; laser off\n", img); s.enabled = false; return false; }
    }
    s.pending[Ray] = RayImage();
    s.pending[Dot] = DotImage();
    s.ready = true;
    Log("xr-laser: ready (ray/dot/panel layer images created, format %lld)\n", static_cast<long long>(format));
    return true;
}

void SetWindow(HWND window) { if (s.enabled) menuptr::SetWindow(window); }

int Frame(ID3D11DeviceContext* context, XrSpace local, XrTime time, bool screenShown, const XrPosef& screen, float w, float h,
          XrCompositionLayerQuad* out, int max)
{
    if (!s.ready) return 0;
    for (int img = Ray; img <= Dot; ++img)
        if (!s.pending[img].empty() && Upload(context, img, s.pending[img])) s.pending[img].clear();
    const DWORD now = GetTickCount();
    if (!s.lastReport) s.lastReport = now;
    if (now - s.lastReport >= 10000) {
        Log("xr-laser: shown=%ld tracked=%ld screenHits=%ld panelHits=%ld panelClicks=%ld VrAimMode=%d\n", s.framesShown, s.framesTracked,
            s.screenHits, s.panelHits, s.panelClicks, vrsettings::AimMode());
        s.framesShown = s.framesTracked = s.screenHits = s.panelHits = s.panelClicks = 0;
        s.lastReport = now;
    }
    if (!screenShown) {
        if (s.pointerOn) { xrinput::SetPointerMode(false); menuptr::Release(); s.pointerOn = false; }
        s.triggerWas = false;
        return 0;
    }
    ++s.framesShown;
    static float loggedW{};
    if (std::fabs(w - loggedW) > 1e-3f) {   // E042 evidence: the cinema screen size the panel row sets
        Log("xr-laser: cinema screen %.2f x %.2f m (%d deg) tick=%llu\n", w, h, vrsettings::ScreenFovDeg(), GetTickCount64());
        loggedW = w;
    }
    int count = 0;
    const laser::Pose scr{Qt(screen.orientation), V(screen.position)};
    const float pw = w * 0.45f * vrpanel::Width / 768.f;   // E042: the panel grew from 768 to 1152 px wide (two columns)

    std::lock_guard<std::mutex> guard(s.lock);
    RefreshModel();
    const float ph = pw * vrpanel::Height(s.model) / vrpanel::Width;
    const laser::Pose pnl = laser::Offset(scr, 0.f, -h * 0.5f - kPanelGap - ph * 0.5f, 0.01f);

    XrPosef aim{};
    const bool tracked = xrinput::LocateMainAim(local, time, aim);
    laser::Hit hs, hp;
    laser::Pose hitQuad = scr;
    laser::V3 origin{}, dir{};
    if (tracked) {
        ++s.framesTracked;
        origin = V(aim.position);
        dir = vrm::Rotate(Qt(aim.orientation), {0.f, 0.f, -1.f});
        hs = laser::Intersect(origin, dir, scr, w, h);
        if (s.panelOn) hp = laser::Intersect(origin, dir, pnl, pw, ph);
        if (hp.hit && hs.hit && hs.t < hp.t) hp.hit = false;
        const bool trigger = xrinput::PointerTrigger();
        int target = 0;
        if (hp.hit) {
            target = 2; ++s.panelHits; hitQuad = pnl;
            s.model.hover = vrpanel::HitElement(s.model, hp.u, hp.v);
            menuptr::Button(false);
            if (trigger && !s.triggerWas) PanelClick(s.model.hover);
        } else if (hs.hit) {
            target = 1; ++s.screenHits;
            s.model.hover = vrpanel::None;
            menuptr::Point(hs.u, hs.v);
            menuptr::Button(trigger);
        } else {
            s.model.hover = vrpanel::None;
            menuptr::Button(false);
        }
        if (target != s.target) { Log("xr-laser: target %d -> %d tick=%llu\n", s.target, target, GetTickCount64()); s.target = target; }
        const bool pointer = target != 0;
        if (pointer != s.pointerOn) { xrinput::SetPointerMode(pointer); s.pointerOn = pointer; }
        s.triggerWas = trigger;
    } else if (s.pointerOn) {
        xrinput::SetPointerMode(false); menuptr::Button(false); s.pointerOn = false; s.triggerWas = false;
    }

    auto quad = [&](int img, const XrPosef& pose, float qw, float qh, int rectH) -> XrCompositionLayerQuad& {
        XrCompositionLayerQuad& q = out[count++];
        q = {XR_TYPE_COMPOSITION_LAYER_QUAD};
        q.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        q.space = local;
        q.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
        q.subImage.swapchain = s.chains[img];
        q.subImage.imageRect.extent = {s.size[img].width, rectH};
        q.pose = pose;
        q.size = {qw, qh};
        return q;
    };
    if (s.panelOn && count < max) {
        if (!s.workerStarted) {
            s.workerStarted = true;
            if (HANDLE worker = CreateThread(nullptr, 0, PanelWorker, nullptr, 0, nullptr)) CloseHandle(worker);
        }
        if ((!s.drawnValid || !(s.drawn == s.model)) && (!s.requestedValid || !(s.requested == s.model))) {
            std::lock_guard<std::mutex> jobGuard(s.jobLock);
            s.jobModel = s.model; s.jobPending = true;
            s.requested = s.model; s.requestedValid = true;
            s.jobWake.notify_one();
        }
        std::vector<std::uint8_t> ready;
        vrpanel::Model readyModel;
        {
            std::lock_guard<std::mutex> jobGuard(s.jobLock);
            if (s.jobDone) { ready.swap(s.jobResult); readyModel = s.jobResultModel; s.jobDone = false; }
        }
        if (!ready.empty() && Upload(context, Panel, ready)) {
            if (!s.drawnValid) SavePanel(ready, "first draw");
            s.drawn = readyModel; s.drawnValid = true;
        }
        if (s.uploaded[Panel]) quad(Panel, ToXr(pnl), pw, ph, vrpanel::Height(s.drawn));
    }
    if (tracked && s.uploaded[Ray] && count < max) {
        const laser::Hit& hit = hp.hit ? hp : hs;
        const laser::V3 end = hit.hit ? hit.point : laser::Add(origin, laser::Scale(dir, kRayMiss));
        XrView views[2]{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
        laser::V3 eye = laser::Add(origin, {0.f, 0.3f, 0.2f});
        if (xrdiag::LocateAhead(0, views)) eye = laser::Scale(laser::Add(V(views[0].pose.position), V(views[1].pose.position)), 0.5f);
        laser::Pose rp;
        float length{};
        if (laser::RayQuad(origin, end, eye, rp, length)) quad(Ray, ToXr(rp), kRayWidth, length, kRayH);
        if (hit.hit && s.uploaded[Dot] && count < max) {
            const laser::Pose dp = {hitQuad.q, laser::Add(hit.point, vrm::Rotate(hitQuad.q, {0.f, 0.f, 0.006f}))};
            quad(Dot, ToXr(dp), kDotSize, kDotSize, kDotS);
        }
    }
    return count;
}
}
