#define XR_NO_PROTOTYPES
#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#include <Windows.h>
#include <d3d11.h>
#include <d3d11_4.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include "xr_screen.h"
#include "prompt_draw.h"
#include "video_wide.h"
#include "gpu_prof.h"
#include "gpu_eye_copy.h"
#include "gfx_probe.h"
#include "vr_camera.h"
#include "xr_input.h"
#include "xr_laser.h"
#include "xr_icon.h"
#include "xr_hud.h"
#include "eye_aa.h"
#include "xr_vignette.h"
#include "foveation.h"
#include "vr_settings.h"
#include "xr_framegen.h"
#include "xr_auto_wait.h"
#include "xr_decoupled_device.h"
#include "xr_slot_pacer.h"
#include "xr_eye_images.h"
#include "xr_dlss.h"
#include "xr_start_retry.h"
#include "eye_depth.h"
#include "game_cfg.h"
#include <atomic>
#include <wrl/client.h>
#include <array>
#include <vector>
#include <cstring>
#include <cstdio>
#include <cstdarg>
#include <cmath>

#include <atomic>
namespace { std::atomic<unsigned long long> projectedTotal{0}, waitMicros{0}, waitFrames{0}; std::atomic<unsigned> eyeImageW{0}, eyeImageH{0}; }
namespace { std::atomic<unsigned long long> qualityNew{0}, qualityLate{0}; }   // E062: wall gaps between new images (all / late)
namespace { std::atomic<int> frameClassNow{-1}; }   // E064: last XR frame's class (E041), read by the haptics policy
namespace xrdiag {
void PaceTotals(unsigned long long& newFrames, unsigned long long& late) { newFrames = qualityNew.load(std::memory_order_relaxed); late = qualityLate.load(std::memory_order_relaxed); }
unsigned long long ProjectedFrames() { return projectedTotal.load(std::memory_order_relaxed); }
void WaitTotals(unsigned long long& micros, unsigned long long& frames) { micros = waitMicros.load(std::memory_order_relaxed); frames = waitFrames.load(std::memory_order_relaxed); }
int FrameClass() { return frameClassNow.load(std::memory_order_relaxed); }
double DisplayHz();
using Microsoft::WRL::ComPtr;
namespace {
#define XR_FUNCTIONS(F) \
 F(EnumerateInstanceExtensionProperties) F(CreateInstance) F(DestroyInstance) F(GetSystem) F(GetSystemProperties) \
 F(GetD3D11GraphicsRequirementsKHR) F(CreateSession) F(DestroySession) F(EnumerateSwapchainFormats) \
 F(CreateSwapchain) F(DestroySwapchain) F(EnumerateSwapchainImages) F(CreateReferenceSpace) F(DestroySpace) \
 F(PollEvent) F(BeginSession) F(EndSession) F(WaitFrame) F(BeginFrame) F(EndFrame) \
 F(AcquireSwapchainImage) F(WaitSwapchainImage) F(ReleaseSwapchainImage) F(LocateViews) \
 F(EnumerateViewConfigurationViews)
struct State {
    bool enabled{}, failed{}, running{};
    DWORD thread{}, lastReport{};
    std::filesystem::path log;
    HMODULE loader{};
    PFN_xrGetInstanceProcAddr get{};
#define DECLARE(name) PFN_xr##name name{};
    XR_FUNCTIONS(DECLARE)
#undef DECLARE
    PFN_xrEnumerateDisplayRefreshRatesFB enumerateRates{};
    PFN_xrRequestDisplayRefreshRateFB requestRate{};
    PFN_xrGetDisplayRefreshRateFB getRate{};
    XrInstance instance{XR_NULL_HANDLE};
    XrSession session{XR_NULL_HANDLE};
    XrSpace viewSpace{XR_NULL_HANDLE};
    XrSpace localSpace{XR_NULL_HANDLE};   // Phase 3 projection layers and view location
    std::atomic<XrTime> lastDisplay{0}, period{0};
    bool projection{};
    bool pad{};                   // E030 XrPad: controller actions -> pad slot 0
    uint32_t maxLayers{2};        // E031: room for the laser/panel quads
    bool windowSent{};
    float screenFovDeg{52.f};
    bool anchorScreen{};          // world-anchored (LOCAL) cinema screen instead of head-locked
    bool anchored{}; XrPosef anchor{}; unsigned projectedStreak{};   // vertical angular size of the head-locked screen (menus, videos, fallback)
    std::atomic<unsigned> projected{0}, fallback{0};
    std::array<XrSwapchain,2> chains{};
    std::array<std::vector<XrSwapchainImageD3D11KHR>,2> images;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11Device> xrDevice;
    ComPtr<ID3D11DeviceContext> xrContext;
    xrdecoupled::Device decoupled;
    ComPtr<ID3D11PixelShader> compositor;
    // E038: why Present frames reached Submit without eyes ([0] other last pixel shader, [1] output is not the back
    // buffer, [2] missing/non-texture input, [3] input format/size, [4] aliased inputs), and the compositor follow-up.
    unsigned emptyWhy[5]{};
    bool relearn{};               // XrFollowCompositor=1: follow the compositor after a graphics-option change (D029)
    unsigned foreignStreak{}; ID3D11PixelShader* foreignShader{};
    std::array<ID3D11PixelShader*,8> foreignLogged{};
    unsigned relearned{}, offBackAccepted{};
    std::array<const void*,4> offBackLogged{};
    std::array<ComPtr<ID3D11PixelShader>,4> alsoCompositor;   // relearned ones; the menu keeps the first
    UINT width{}, height{};
    int64_t format{};
    unsigned submitted{}, skipped{};
    DWORD captureMs{}, lastCapture{};
    bool captureAsync{}; unsigned captureMax{12};   // E059: XrCaptureAsync, XrCaptureMax
    unsigned captures{}, requestedCaptures{};
    // Per-report-window cost of each XR step, in ms: sum and maximum. [5] is the game's own time between two Submit calls.
    double stepSum[6]{}, stepMax[6]{};
    LARGE_INTEGER prevMark{}; unsigned late12{}, late20{};   // E059: submit-to-submit intervals over 12.5 / 20 ms
    // E060 Quality mode: every submitted frame is submitted again (same layers, same images) for the next display period,
    // so new eye images arrive exactly every second period. gapHist: display periods between frames with NEW images
    // (from predictedDisplayTime, projection frames only), [0] = 1, [1] = 2, [2] = 3, [3] = 4+; repeats = repeat submissions.
    bool halfRate{}, initialHalfRate{}, livePace{true}; XrTime lastNewDisplay{};
    // E080 pace guard (B002): a fixed render size that misses the full rate is paced like Quality (half rate + frame
    // generation) for the rest of the session or until the resolution choice changes.
    // E081 two-thirds cadence (60 engine frames + 30 synthesized at 90 Hz): engine frames alternate between two display
    // periods (A: the previous frame, then itself) and one (B: S(A, B)); see Submit.
    bool cad3{}, autoCad3{}, pace3{true}, forceCad3{}; unsigned cadPhase{}; bool heldValid{};
    Microsoft::WRL::ComPtr<ID3D11Texture2D> held[2]; XrPosef heldPose[2]{}; XrFovf heldFov[2]{};
    unsigned cad3Shown[3]{}, cad3Slow{};
    bool paceGuard{true}, autoHalf{}; int paceScale{-12345}; unsigned paceSlow{}, paceN{}, paceSkip{}; double paceWallMs{}, pacePeriodMs{11.1}; unsigned gapHist[4]{}, repeats{}, repeatFails{};
    LARGE_INTEGER lastNewWall{}; unsigned wallHist[4]{};   // wall clock between new images: <16.7, <27.8, <38.9, more ms
    unsigned stepFrames{};
    LARGE_INTEGER lastSubmitEnd{};
    // E066: Quality frame generation. fgShown = projection frames whose first period showed a synthesized frame;
    // latency = Present entry (QPC -> XrTime, XR_KHR_win32_convert_performance_counter_time) to the predicted display
    // time of the period that first shows the NEW engine image (repeat: period k, synthesis: period k+1).
    PFN_xrConvertWin32PerformanceCounterToTimeKHR qpcToTime{};
    double latSum{}, latMax{}; unsigned latN{};
    unsigned fgShown{}, fgExtrapShown{}, fgNativeFails{};   // E068: fgExtrapShown = second periods with an extrapolated S
    bool gazeOk{}; float gaze[3]{};
    // E086 DLAA shared per-eye depth/motion state (reused by xrfg::Synthesize so eye_depth runs once per frame).
    eyedepth::Camera prevDlssCam[2]{};
    bool havePrevDlssCam{};
    XrTime prevDlssTime{};
    // E041: what each XR frame showed. 0 projection layer (head-tracked eyes), 1 cinema screen with an engine stereo
    // scene (no head-tracked eyes: cutscene, not tracking yet), 2 cinema screen without a 3D scene this frame (menu,
    // splash, loading card, video), 3 no eye textures.
    bool skipDesk{};              // E057 XrSkipDesktopCompositor=1 (needs XrMirrorLeftEye=1 and the prompt draw client)
    std::atomic<void*> deskShader{};
    bool copyBeforeAa{};          // E057 XrCopyBeforeAa=1: copy the pair before FXAA (old order); default 0 = FXAA writes
    bool mirrorLeft{};            // E056 XrMirrorLeftEye=1: the desktop window shows the left eye instead of the SBS frame
    bool mirrorRefused{};
    unsigned wideHold{};          // B005: frames left in which class-1 images count as 16:9 cutscene frames
    bool flatMono{};              // XrScreenFlatMono=1: class-2 frames show the left eye image in both eyes
    int frameClass{-1};
    unsigned classFrames[4]{}, classStreak{};
    int classLogs{};
    unsigned monoFrames{};
    unsigned noSceneStreak{};      // consecutive frames without a 3D scene (class 2 needs 3: the main thread runs a frame ahead)
    // Diagnostic captures (only with XrCaptureEverySeconds > 0): at class changes and during the first 24 s.
    DWORD firstPresent{}, extraDue[2]{};
    unsigned extraCaptures{}, startupCaptures{};
    // Diagnostic eye compare (XrCaptureEverySeconds > 0): 16 small patches of each eye, read two frames later.
    ComPtr<ID3D11Texture2D> cmp[3];
    // E073 upscaler: render-size eye images (AA output, txfg push input); the swapchain stays at the eye (output) size.
    bool upscale{}; ComPtr<ID3D11Texture2D> ups[2]; UINT upsW{}, upsH{};
    unsigned upsFails{};
    int cmpClass[3]{-1,-1,-1};
    unsigned cmpNext{};
    unsigned cmpSame[4]{}, cmpDiff[4]{}, cmpUniform[4]{};
};
std::atomic<bool> captureNow{false};
// E040/D030: the runtime's recommended per-eye rectangle (follows the SteamVR resolution slider); 0 until known.
std::atomic<unsigned> recommendedW{0}, recommendedH{0};
State& state=*new State; // process-lifetime module; no GPU/XR destruction under the loader lock

struct AutoLayers {
    std::array<XrCompositionLayerProjectionView,2> views{};
    std::array<XrCompositionLayerProjectionView,2> nativeViews{};
    std::array<XrCompositionLayerQuad,8> quads{};
    XrSpace space{};
    unsigned quadCount{};
    bool projection{};
    bool valid{};
};
struct AutoPresentation {
    xrauto::Wait waits;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11DeviceContext1> context1;
    ComPtr<ID3DDeviceContextState> ctxState;
    ComPtr<ID3D11Multithread> protection;
    AutoLayers layers;
    bool active{}, priorProtection{}, unavailable{}, decoupledMode{};
    HANDLE thread{};
    std::atomic<bool> stop{false};
    std::atomic<unsigned> native{0}, generated{0}, repeated{0}, errors{0};
    unsigned prevNative{}, prevGenerated{}, prevRepeated{};
    SRWLOCK timingLock = SRWLOCK_INIT;
    double waitMsSum{}, beginMsSum{}, workMsSum{}, endMsSum{};
    unsigned timingN{};
    XrTime pLastNewDisplay{};
    LARGE_INTEGER pLastNewWall{};
    unsigned pGapHist[4]{}, pWallHist[4]{};
    double pLatSum{}, pLatMax{};
    unsigned pLatN{};
    std::uint64_t lastNativeSerial{0};
    XrTime lastNativeDisplay{0};
    unsigned consecutiveGaps{0};
    int pacerMode{xrpace::Off};   // XrSlotScheduler
    xrpace::SlotPacer pacer;
    std::string pacerReport;      // under timingLock
};
AutoPresentation& automatic=*new AutoPresentation;

void StopAutoPresentation()
{
    if (!automatic.active) return;
    if (automatic.decoupledMode) {
        automatic.stop.store(true);
        if (state.decoupled.presenterWake) SetEvent(state.decoupled.presenterWake);
        if (automatic.thread) {
            WaitForSingleObject(automatic.thread, INFINITE);
            CloseHandle(automatic.thread);
            automatic.thread = nullptr;
        }
        automatic.pacer.Stop();
        automatic.decoupledMode=false;
        automatic.active=false;
        automatic.layers={};
        automatic.lastNativeSerial=0;
        automatic.lastNativeDisplay=0;
        automatic.consecutiveGaps=0;
        xrfg::NoteRepeat();
        return;
    }
    automatic.waits.Stop();
    automatic.active=false;
    automatic.layers={};
    automatic.protection->SetMultithreadProtected(automatic.priorProtection);
    automatic.protection.Reset();
    automatic.ctxState.Reset();
    automatic.context1.Reset();
    automatic.context.Reset();
    xrfg::NoteRepeat();
}

// One failed start is not final: the headset software may still be starting (src/xr_start_retry.h).
struct StartState {
    xr_start::Starter retry;
    xr_start::Outcome outcome{xr_start::Outcome::NoRuntime};
    const char* step{"instance"};
    XrResult result{XR_SUCCESS};
    bool possible{};   // false: a missing file, waiting does not help
} startup;
void Log(const char* format, ...)
{
    FILE* file{};
    if (_wfopen_s(&file, state.log.c_str(), L"a") || !file) return;
    va_list args; va_start(args, format); vfprintf(file, format, args); va_end(args); fclose(file);
}
bool Ok(XrResult result, const char* call)
{
    if (XR_SUCCEEDED(result)) return true;
    Log("xr-screen: %s failed result=%d%s\n", call, result, state.session ? "; VR stops" : "");
    startup.result = result;
    state.failed = true;
    return false;
}
bool Load(const char* name, PFN_xrVoidFunction* output, XrInstance instance)
{
    return Ok(state.get(instance, name, output), name);
}
bool Resize(UINT width,UINT height)
{
    StopAutoPresentation();
    std::array<XrSwapchain,2> chains{};
    std::array<std::vector<XrSwapchainImageD3D11KHR>,2> images;
    bool success=true;
    for (unsigned eye=0;eye<2 && success;++eye) {
        XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        info.usageFlags=XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT|XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT|XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        info.format=state.format; info.sampleCount=1; info.width=width; info.height=height; info.faceCount=info.arraySize=info.mipCount=1;
        success=Ok(state.CreateSwapchain(state.session,&info,&chains[eye]),"create eye image chain");
        uint32_t count{};
        if (success) success=Ok(state.EnumerateSwapchainImages(chains[eye],0,&count,nullptr),"images count");
        if (success) {
            images[eye].resize(count,{XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});
            success=Ok(state.EnumerateSwapchainImages(chains[eye],count,&count,
                reinterpret_cast<XrSwapchainImageBaseHeader*>(images[eye].data())),"images");
        }
    }
    if (!success) { for (auto chain:chains) if (chain) state.DestroySwapchain(chain); return false; }
    if (state.decoupled.active && !state.decoupled.EnsureRing(width, height)) {
        for (auto chain:chains) if (chain) state.DestroySwapchain(chain);
        Log("xr-screen: decoupled shared ring resize %ux%u failed\n",width,height);
        state.failed=true;
        return false;
    }
    for (auto chain:state.chains) if (chain) state.DestroySwapchain(chain);
    state.chains=chains; state.images=std::move(images); state.width=width; state.height=height;
    Log("xr-screen: eye images resized to %ux%u\n",width,height);
    return true;
}
// E073: the render-size images the AA pass writes when the upscaler is on (same format/bind flags as the swapchain images).
bool EnsureUpscaleImages(UINT w, UINT h)
{
    if (state.ups[0] && state.upsW==w && state.upsH==h) return true;
    state.ups[0].Reset(); state.ups[1].Reset();
    if (state.images[0].empty() || !state.images[0][0].texture) return false;
    D3D11_TEXTURE2D_DESC d{};
    state.images[0][0].texture->GetDesc(&d);
    d.Width=w; d.Height=h; d.MiscFlags=0; d.MipLevels=1; d.ArraySize=1; d.Usage=D3D11_USAGE_DEFAULT; d.CPUAccessFlags=0;
    d.BindFlags|=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
    for (auto& t:state.ups) if (FAILED(state.device->CreateTexture2D(&d,nullptr,&t))) { state.ups[0].Reset(); state.ups[1].Reset(); return false; }
    state.upsW=w; state.upsH=h;
    Log("xr-screen: E073 upscaler: engine eyes %ux%u -> render images for AA/txfg, swapchain %ux%u\n",w,h,state.width,state.height);
    return true;
}
void Cleanup()
{
    // Called on the Present owner, never from DllMain. At process termination
    // the runtime also observes the client disconnect; no loader-lock XR calls.
    StopAutoPresentation();
    for (auto& chain : state.chains) {
        if (chain && state.DestroySwapchain) state.DestroySwapchain(chain);
        chain = XR_NULL_HANDLE;
    }
    if (state.localSpace && state.DestroySpace) state.DestroySpace(state.localSpace);
    state.localSpace = XR_NULL_HANDLE;
    if (state.viewSpace && state.DestroySpace) state.DestroySpace(state.viewSpace);
    state.viewSpace = XR_NULL_HANDLE;
    if (state.session && state.DestroySession) state.DestroySession(state.session);
    state.session = XR_NULL_HANDLE;
    if (state.instance && state.DestroyInstance) state.DestroyInstance(state.instance);
    state.instance = XR_NULL_HANDLE;
    state.decoupled.Reset();
    state.xrContext.Reset();
    state.xrDevice.Reset();
    state.device.Reset();
    state.running = false;
}
bool Initialise(ID3D11Device* device, UINT width, UINT height)
{
    state.thread = GetCurrentThreadId();
    startup.outcome=xr_start::Outcome::NoRuntime; startup.step="instance"; startup.result=XR_ERROR_RUNTIME_FAILURE; startup.possible=false;
    // E060: Quality = half the headset rate for this session (the panel choice applies at the next start, like the size).
    state.initialHalfRate = state.halfRate = vrsettings::RenderScalePercent()==vrsettings::RenderScaleQuality;
    if (state.halfRate) Log("xr-pace: Quality mode: each frame is shown for two display periods (half rate, E060)\n");
    {   // E069: XrPaceLive=0 restores the E060 rule (pacing fixed for the session)
        const auto ini=state.log.parent_path()/L"RaptureVR.ini";
        state.livePace=GetPrivateProfileIntW(L"RaptureVR",L"XrPaceLive",1,ini.c_str())!=0;
        state.paceGuard=GetPrivateProfileIntW(L"RaptureVR",L"XrPaceGuard",1,ini.c_str())!=0;   // E080
        state.pace3=GetPrivateProfileIntW(L"RaptureVR",L"XrPaceTwoThirds",1,ini.c_str())!=0;   // E081
        automatic.pacerMode=static_cast<int>(GetPrivateProfileIntW(L"RaptureVR",L"XrSlotScheduler",0,ini.c_str()));
        state.forceCad3=GetPrivateProfileIntW(L"RaptureVR",L"XrPaceForce",0,ini.c_str())==3;   // E081 lab: two-thirds cadence from the start
    }
    // App-local loader deployed by receipt, never a path from the working dir.
    wchar_t executable[MAX_PATH]{}; GetModuleFileNameW(nullptr, executable, MAX_PATH);
    const auto loaderPath = std::filesystem::path(executable).parent_path() / L"openxr_loader.dll";
    if (!state.loader) state.loader = LoadLibraryExW(loaderPath.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!state.loader) { Log("xr-screen: app-local loader missing/error=%lu\n", GetLastError()); state.failed = true; return false; }
    state.get = reinterpret_cast<PFN_xrGetInstanceProcAddr>(GetProcAddress(state.loader, "xrGetInstanceProcAddr"));
    if (!state.get) { state.failed = true; return false; }
    startup.possible=true;
    startup.retry.Before();
    if (!Load("xrEnumerateInstanceExtensionProperties", reinterpret_cast<PFN_xrVoidFunction*>(&state.EnumerateInstanceExtensionProperties), XR_NULL_HANDLE) ||
        !Load("xrCreateInstance", reinterpret_cast<PFN_xrVoidFunction*>(&state.CreateInstance), XR_NULL_HANDLE)) return false;
    uint32_t count{};
    if (!Ok(state.EnumerateInstanceExtensionProperties(nullptr,0,&count,nullptr),"extensions count")) return false;
    std::vector<XrExtensionProperties> extensions(count,{XR_TYPE_EXTENSION_PROPERTIES});
    if (!Ok(state.EnumerateInstanceExtensionProperties(nullptr,count,&count,extensions.data()),"extensions")) return false;
    bool d3d{}, refresh{}, gaze{}, mask{}, qpc{};
    for (const auto& e : extensions) {
        mask = mask || !std::strcmp(e.extensionName,XR_KHR_VISIBILITY_MASK_EXTENSION_NAME);
        d3d = d3d || !std::strcmp(e.extensionName,XR_KHR_D3D11_ENABLE_EXTENSION_NAME);
        refresh = refresh || !std::strcmp(e.extensionName,XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
        gaze = gaze || !std::strcmp(e.extensionName,XR_EXT_EYE_GAZE_INTERACTION_EXTENSION_NAME);
        qpc = qpc || !std::strcmp(e.extensionName,XR_KHR_WIN32_CONVERT_PERFORMANCE_COUNTER_TIME_EXTENSION_NAME);   // E066 latency
    }
    if (!d3d) { startup.outcome=xr_start::Outcome::Refused; startup.result=XR_ERROR_EXTENSION_NOT_PRESENT; state.failed = true; return false; }
    // D027: eye-tracked foveation asks for XR_EXT_eye_gaze_interaction (only when foveation is armed).
    gaze = gaze && state.pad && fovea::GazeWanted();
    mask = mask && fovea::MaskWanted();   // E061: mask-shaped foveation cull
    const char* names[5]{XR_KHR_D3D11_ENABLE_EXTENSION_NAME};
    uint32_t nameCount=1;
    if (refresh) names[nameCount++]=XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME;
    if (gaze) names[nameCount++]=XR_EXT_EYE_GAZE_INTERACTION_EXTENSION_NAME;
    if (mask) names[nameCount++]=XR_KHR_VISIBILITY_MASK_EXTENSION_NAME;
    if (qpc) names[nameCount++]=XR_KHR_WIN32_CONVERT_PERFORMANCE_COUNTER_TIME_EXTENSION_NAME;
    if (fovea::MaskWanted()) Log("xr-screen: visibility mask extension %s\n", mask ? "requested" : "not available; mask cull off");
    xrinput::EnableGaze(gaze);
    XrInstanceCreateInfo create{XR_TYPE_INSTANCE_CREATE_INFO};
    strcpy_s(create.applicationInfo.applicationName,"RaptureVR");
    create.applicationInfo.apiVersion=XR_MAKE_VERSION(1,0,0);
    create.enabledExtensionCount=nameCount; create.enabledExtensionNames=names;
    if (fovea::GazeWanted()) Log("xr-screen: eye gaze extension %s\n", gaze ? "requested" : "not available (or XrPad off); eye-tracked foveation runs fixed");
    if (!Ok(state.CreateInstance(&create,&state.instance),"create instance")) return false;
#define LOAD(name) if (!Load("xr" #name,reinterpret_cast<PFN_xrVoidFunction*>(&state.name),state.instance)) return false;
    XR_FUNCTIONS(LOAD)
#undef LOAD
    if (qpc && XR_FAILED(state.get(state.instance,"xrConvertWin32PerformanceCounterToTimeKHR",reinterpret_cast<PFN_xrVoidFunction*>(&state.qpcToTime)))) state.qpcToTime=nullptr;
    XrSystemGetInfo get{XR_TYPE_SYSTEM_GET_INFO}; get.formFactor=XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSystemId system{};
    startup.outcome=xr_start::Outcome::NoHeadset; startup.step="headset";
    if (!Ok(state.GetSystem(state.instance,&get,&system),"get HMD")) return false;
    startup.outcome=xr_start::Outcome::Refused; startup.step="session"; startup.result=XR_ERROR_RUNTIME_FAILURE;
    XrSystemProperties props{XR_TYPE_SYSTEM_PROPERTIES};
    if (!Ok(state.GetSystemProperties(state.instance,system,&props),"system properties")) return false;
    if (props.graphicsProperties.maxLayerCount < 2) { state.failed=true; return false; }
    {   // E040/D030: recommended eye size for winsize's runtime-derived render size. Read-only; failure only logged.
        XrViewConfigurationView views[2]{{XR_TYPE_VIEW_CONFIGURATION_VIEW},{XR_TYPE_VIEW_CONFIGURATION_VIEW}};
        uint32_t viewCount{};
        const XrResult r=state.EnumerateViewConfigurationViews(state.instance,system,XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,2,&viewCount,views);
        if (XR_SUCCEEDED(r) && viewCount==2 && views[0].recommendedImageRectWidth && views[0].recommendedImageRectHeight) {
            Log("xr-screen: runtime recommends %ux%u per eye (right %ux%u, max %ux%u) system=%s\n",
                views[0].recommendedImageRectWidth,views[0].recommendedImageRectHeight,views[1].recommendedImageRectWidth,
                views[1].recommendedImageRectHeight,views[0].maxImageRectWidth,views[0].maxImageRectHeight,props.systemName);
            recommendedH=views[0].recommendedImageRectHeight;
            recommendedW=views[0].recommendedImageRectWidth;
        } else Log("xr-screen: recommended view size unavailable result=%d views=%u\n",static_cast<int>(r),viewCount);
    }
    state.maxLayers=props.graphicsProperties.maxLayerCount;
    XrGraphicsRequirementsD3D11KHR requirements{XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR};
    if (!Ok(state.GetD3D11GraphicsRequirementsKHR(state.instance,system,&requirements),"graphics requirements")) return false;
    ComPtr<IDXGIDevice> dxgi; ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC desc{};
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) || FAILED(dxgi->GetAdapter(&adapter)) ||
        FAILED(adapter->GetDesc(&desc)) || std::memcmp(&desc.AdapterLuid,&requirements.adapterLuid,sizeof(LUID)) ||
        device->GetFeatureLevel()<requirements.minFeatureLevel) {
        Log("xr-screen: game adapter/feature level does not match HMD; refused\n"); startup.step="graphics device"; startup.result=XR_ERROR_GRAPHICS_DEVICE_INVALID; state.failed=true; return false;
    }
    state.device=device;
    const bool upscalePlanned=xrfg::UpscaleActive();
    if (!upscalePlanned && state.decoupled.Init(device)) {
        state.xrDevice=state.decoupled.xrDevice;
        state.xrContext=state.decoupled.xrContext;
        Log("xr-screen: decoupled high-priority presenter device active (gpuPriority=%d priorityHr=0x%08lX)\n",
            state.decoupled.gpuPriority, static_cast<unsigned long>(state.decoupled.priorityHr));
    } else {
        state.xrDevice=device;
        device->GetImmediateContext(&state.xrContext);
        Log("xr-screen: decoupled presenter unavailable (%s); single-device mode\n",
            upscalePlanned?"upscaler active":"D3D11.4 shared fence init failed");
    }
    XrGraphicsBindingD3D11KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR}; binding.device=state.xrDevice.Get();
    XrSessionCreateInfo session{XR_TYPE_SESSION_CREATE_INFO}; session.next=&binding; session.systemId=system;
    if (!Ok(state.CreateSession(state.instance,&session,&state.session),"create session")) return false;
    if (mask) {   // E061: the runtime's visibility mask (line loop per view) for the mask-shaped foveation cull
        PFN_xrGetVisibilityMaskKHR getMask{};
        Load("xrGetVisibilityMaskKHR",reinterpret_cast<PFN_xrVoidFunction*>(&getMask),state.instance);
        for (uint32_t eye=0; getMask && eye<2; ++eye) {
            XrVisibilityMaskKHR m{XR_TYPE_VISIBILITY_MASK_KHR};
            if (getMask(state.session,XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,eye,XR_VISIBILITY_MASK_TYPE_LINE_LOOP_KHR,&m)!=XR_SUCCESS || m.vertexCountOutput<3) {
                Log("xr-screen: visibility mask view %u: no line loop\n",eye); continue;
            }
            std::vector<XrVector2f> v(m.vertexCountOutput); std::vector<uint32_t> ix(m.indexCountOutput);
            m.vertexCapacityInput=m.vertexCountOutput; m.vertices=v.data(); m.indexCapacityInput=m.indexCountOutput; m.indices=ix.data();
            if (getMask(state.session,XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,eye,XR_VISIBILITY_MASK_TYPE_LINE_LOOP_KHR,&m)!=XR_SUCCESS) continue;
            std::vector<float> xy;   // loop order = index order
            for (uint32_t i=0; i<m.indexCountOutput; ++i) if (ix[i]<v.size()) { xy.push_back(v[ix[i]].x); xy.push_back(v[ix[i]].y); }
            fovea::SetVisibilityLoop(static_cast<int>(eye),xy.data(),static_cast<int>(xy.size()/2));
        }
    }
    if (refresh) {
        Load("xrEnumerateDisplayRefreshRatesFB",reinterpret_cast<PFN_xrVoidFunction*>(&state.enumerateRates),state.instance);
        Load("xrRequestDisplayRefreshRateFB",reinterpret_cast<PFN_xrVoidFunction*>(&state.requestRate),state.instance);
        Load("xrGetDisplayRefreshRateFB",reinterpret_cast<PFN_xrVoidFunction*>(&state.getRate),state.instance);
        if (state.failed) return false;
    }
    XrReferenceSpaceCreateInfo space{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    space.referenceSpaceType=XR_REFERENCE_SPACE_TYPE_VIEW; space.poseInReferenceSpace.orientation.w=1;
    if (!Ok(state.CreateReferenceSpace(state.session,&space,&state.viewSpace),"create VIEW space")) return false;
    space.referenceSpaceType=XR_REFERENCE_SPACE_TYPE_LOCAL;
    if (!Ok(state.CreateReferenceSpace(state.session,&space,&state.localSpace),"create LOCAL space")) return false;
    if (!Ok(state.EnumerateSwapchainFormats(state.session,0,&count,nullptr),"formats count")) return false;
    std::vector<int64_t> formats(count);
    if (!Ok(state.EnumerateSwapchainFormats(state.session,count,&count,formats.data()),"formats")) return false;
    int64_t format{};
    // Native game LDR bytes are display-encoded; preserve them in an sRGB XR image.
    for (auto value : formats) if (value==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) format=value;
    if (!format) { Log("xr-screen: runtime has no RGBA8 sRGB image format; refused\n"); startup.step="formats"; startup.result=XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED; state.failed=true; return false; }
    state.format=format;
    if (!Resize(width,height)) return false;
    const bool padReady=state.pad && xrinput::Create(state.get, state.instance, state.session, state.log);
    // E031 menu laser + VR panel (XrLaser=1; refused without the anchored screen and the controller pad).
    xrlaser::Configure(state.log, state.anchorScreen, padReady);
    if (xrlaser::Enabled()) xrlaser::Create(state.get, state.instance, state.session, state.xrDevice.Get(), state.format);
    // E034 own interaction icon (InteractionIcon=1).
    xricon::Configure(state.log);
    eyeaa::Configure(state.log);
    xrvignette::Configure(state.log);
    xrfg::Configure(state.log);   // E066
    eyedepth::Configure(state.log);   // E074
    xrdlss::Configure(state.log);   // E086
    xrvignette::Create(state.get, state.instance, state.session, state.xrDevice.Get(), state.format);
    if (xricon::Enabled()) xricon::Create(state.get, state.instance, state.session, state.xrDevice.Get(), state.format);
    xrhud::SetLog(state.log);
    videowide::SetLog(state.log);   // B005   // E069 text layer (HudPlace=3)
    if (xrhud::Wanted()) xrhud::Create(state.get, state.instance, state.session, state.format);
    Log("xr-screen: ready %ux%u per eye; TWO NATIVE EYE SCREEN layers, head-locked, NO game camera tracking\n",width,height);
    return true;
}
// Starts VR, or waits for the next attempt. Called each Present while there is no instance.
bool Start(ID3D11Device* device, UINT width, UINT height)
{
    const ULONGLONG now=GetTickCount64();
    if (!startup.retry.Due(now)) return false;
    if (Initialise(device,width,height)) { Log("%s\n",startup.retry.Succeeded().c_str()); return true; }
    Cleanup();   // the loader allows one instance at a time
    if (!startup.possible) {
        startup.retry.Finish();
        Log("[XRStart] openxr_loader.dll is missing or damaged; the game stays flat, reinstall the mod\n");
        return false;
    }
    Log("%s\n",startup.retry.Failed(startup.outcome,startup.result,startup.step,now).c_str());
    if (startup.retry.Pending()) { state.failed=false; state.thread=0; }
    return false;
}
bool Events()
{
    XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};
    XrResult result{};
    while ((result=state.PollEvent(state.instance,&event))==XR_SUCCESS) {
        if (event.type==XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
            const auto& changed=*reinterpret_cast<XrEventDataSessionStateChanged*>(&event);
            Log("xr-screen: session state=%d\n",changed.state);
            if (state.pad) xrinput::OnSessionState(changed.state);
            if (changed.state==XR_SESSION_STATE_READY) {
                XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO}; begin.primaryViewConfigurationType=XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                if (!Ok(state.BeginSession(state.session,&begin),"begin session")) return false;
                state.running=true;
                if (state.requestRate && vrsettings::FrameGen()!=3) {
                    uint32_t count{};
                    if (XR_SUCCEEDED(state.enumerateRates(state.session,0,&count,nullptr))) {
                        std::vector<float> rates(count);
                        if (XR_SUCCEEDED(state.enumerateRates(state.session,count,&count,rates.data()))) {
                            for (float hz : rates) if (std::fabs(hz-90.f)<.1f) {
                                Log("xr-screen: request 90Hz result=%d\n",state.requestRate(state.session,90.f)); break;
                            }
                        }
                    }
                }
            } else if (changed.state==XR_SESSION_STATE_STOPPING) {
                StopAutoPresentation();
                if (state.running) state.EndSession(state.session);
                state.running=false;
            } else if (changed.state==XR_SESSION_STATE_EXITING || changed.state==XR_SESSION_STATE_LOSS_PENDING) {
                state.failed=true; return false;
            }
        } else if (event.type==XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) { state.failed=true; return false; }
        else if (event.type==XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED && state.pad) xrinput::OnProfileChanged();
        event={XR_TYPE_EVENT_DATA_BUFFER};
    }
    return result==XR_EVENT_UNAVAILABLE || Ok(result,"poll events");
}
// E041 diagnostic: are the two eye images the same picture (2D content) or a stereo pair? Copies a 4x4 grid of
// 16x4 patches from each eye into a small staging texture and reads the copy made two frames earlier without waiting.
void CompareEyes(ID3D11DeviceContext* context,const std::array<ID3D11Texture2D*,2>& eyes,int cls)
{
    if (!eyes[0] || !eyes[1] || cls<0 || cls>3) return;
    D3D11_TEXTURE2D_DESC d{}; eyes[0]->GetDesc(&d);
    if (d.Width<64 || d.Height<32 || d.Format!=DXGI_FORMAT_R8G8B8A8_UNORM) return;
    const unsigned slot=state.cmpNext%3;
    if (!state.cmp[slot]) {
        D3D11_TEXTURE2D_DESC sd{}; sd.Width=128; sd.Height=16; sd.MipLevels=sd.ArraySize=1; sd.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.SampleDesc.Count=1; sd.Usage=D3D11_USAGE_STAGING; sd.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Device> device; context->GetDevice(&device);
        if (!device || FAILED(device->CreateTexture2D(&sd,nullptr,&state.cmp[slot]))) return;
    }
    // Read the oldest slot first (written two frames ago), then overwrite this slot.
    const unsigned old=(state.cmpNext+1)%3;
    if (state.cmp[old] && state.cmpClass[old]>=0) {
        D3D11_MAPPED_SUBRESOURCE m{};
        if (SUCCEEDED(context->Map(state.cmp[old].Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&m))) {
            bool same=true; int lo=255, hi=0;
            for (unsigned y=0;y<16;++y) {
                const auto* row=static_cast<const unsigned char*>(m.pData)+y*m.RowPitch;
                for (unsigned x=0;x<64;++x) for (unsigned c=0;c<3;++c) {
                    const int l=row[4*x+c], r=row[4*(x+64)+c];
                    same=same && l==r; if (l<lo) lo=l; if (l>hi) hi=l;
                }
            }
            context->Unmap(state.cmp[old].Get(),0);
            const int k=state.cmpClass[old];
            if (hi-lo<8) ++state.cmpUniform[k]; else if (same) ++state.cmpSame[k]; else ++state.cmpDiff[k];
            state.cmpClass[old]=-1;
        }
    }
    for (unsigned eye=0;eye<2;++eye) for (unsigned k=0;k<16;++k) {
        const UINT x=static_cast<UINT>(d.Width*(0.15f+0.7f*(k%4)/3.f))-8, y=static_cast<UINT>(d.Height*(0.15f+0.7f*(k/4)/3.f))-2;
        const D3D11_BOX box{x,y,0,x+16,y+4,1};
        context->CopySubresourceRegion(state.cmp[slot].Get(),0,eye*64+(k%4)*16,(k/4)*4,0,eyes[eye],0,&box);
    }
    state.cmpClass[slot]=cls;
    ++state.cmpNext;
}
void NoteFrameClass(int cls)
{
    ++state.classFrames[cls];
    if (cls==state.frameClass) { ++state.classStreak; return; }
    static const char* names[4]{"projection","screen-stereo-scene","screen-flat-2d","no-eyes"};
    if (state.classLogs<120) {
        ++state.classLogs;
        Log("xr-frame: %s -> %s after %u frames cutscene=%d tick=%llu\n",state.frameClass>=0?names[state.frameClass]:"start",
            names[cls],state.classStreak,vrcam::CutsceneActive()?1:0,GetTickCount64());
    }
    if (state.captureMs && cls!=3) { const DWORD now=GetTickCount(); state.extraDue[0]=now|1; state.extraDue[1]=(now+1500)|1; }
    state.frameClass=cls; state.classStreak=1;
    frameClassNow.store(cls,std::memory_order_relaxed);
}

bool CopyAutoGap(const XrFrameState& frame, AutoLayers& layers, bool& generated)
{
    std::array<uint32_t,2> index{};
    std::array<bool,2> waited{};
    bool valid=true;
    for (unsigned eye=0; eye<2 && valid; ++eye) {
        XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        if (XR_FAILED(state.AcquireSwapchainImage(state.chains[eye], &acquire, &index[eye]))) { valid=false; break; }
        XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wait.timeout=XR_INFINITE_DURATION;
        waited[eye]=state.WaitSwapchainImage(state.chains[eye], &wait)==XR_SUCCESS;
        valid=waited[eye] && index[eye]<state.images[eye].size();
    }
    xrfg::Output out;
    if (valid) {
        ID3D11Texture2D* eyes[2]{state.images[0][index[0]].texture, state.images[1][index[1]].texture};
        automatic.protection->Enter();
        ComPtr<ID3DDeviceContextState> prevState;
        if (automatic.context1 && automatic.ctxState) automatic.context1->SwapDeviceContextState(automatic.ctxState.Get(), &prevState);
        valid=xrfg::SynthesizeNext(automatic.context.Get(), eyes, out, frame.predictedDisplayTime);
        if (prevState) automatic.context1->SwapDeviceContextState(prevState.Get(), nullptr);
        automatic.protection->Leave();
    }
    for (unsigned eye=0; eye<2; ++eye) {
        if (!waited[eye]) continue;
        XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        if (XR_FAILED(state.ReleaseSwapchainImage(state.chains[eye], &release))) valid=false;
    }
    if (!valid) return false;
    if (out.synthesized) {
        for (unsigned eye=0; eye<2; ++eye) {
            layers.views[eye].pose=out.pose[eye];
            layers.views[eye].fov=out.fov[eye];
        }
    } else {
        layers.views=layers.nativeViews;
    }
    generated=out.synthesized;
    return true;
}

void RenderAutoGap(const XrFrameState& frame, bool stopping)
{
    XrFrameBeginInfo begin{XR_TYPE_FRAME_BEGIN_INFO};
    if (XR_FAILED(state.BeginFrame(state.session, &begin))) { ++automatic.errors; return; }
    state.period.store(frame.predictedDisplayPeriod);
    state.lastDisplay.store(frame.predictedDisplayTime);
    auto layers=automatic.layers;
    const bool render=!stopping && frame.shouldRender!=XR_FALSE;
    bool valid=render, generated=false;
    if (render && layers.projection && vrsettings::FrameGen()==3 &&
        xrfg::AutoGapReady(frame.predictedDisplayTime, frame.predictedDisplayPeriod)) {
        valid=CopyAutoGap(frame, layers, generated);
        if (valid) automatic.layers.views=layers.views;
        else { ++automatic.errors; automatic.layers={}; }
    }

    XrCompositionLayerProjection projection{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    projection.space=layers.space; projection.viewCount=2; projection.views=layers.views.data();
    std::array<const XrCompositionLayerBaseHeader*,9> headers{};
    uint32_t count{};
    if (valid) {
        if (layers.projection) headers[count++]=reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projection);
        for (unsigned i=0; i<layers.quadCount; ++i)
            headers[count++]=reinterpret_cast<const XrCompositionLayerBaseHeader*>(&layers.quads[i]);
    }
    XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO};
    end.displayTime=frame.predictedDisplayTime; end.environmentBlendMode=XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    end.layerCount=count; end.layers=count ? headers.data() : nullptr;
    automatic.protection->Enter();
    ComPtr<ID3DDeviceContextState> prevState;
    if (automatic.context1 && automatic.ctxState) automatic.context1->SwapDeviceContextState(automatic.ctxState.Get(), &prevState);
    const auto ended=state.EndFrame(state.session, &end);
    if (prevState) automatic.context1->SwapDeviceContextState(prevState.Get(), nullptr);
    automatic.protection->Leave();
    if (XR_FAILED(ended)) ++automatic.errors;
    else if (valid && layers.projection) {
        if (generated) ++automatic.generated;
        else ++automatic.repeated;
    }
}

DWORD WINAPI DecoupledPresenterThread(void*)
{
    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);
    auto msBetween = [&](LARGE_INTEGER a, LARGE_INTEGER b) {
        return static_cast<double>(b.QuadPart - a.QuadPart) * 1000.0 / freq.QuadPart;
    };
    ID3D11DeviceContext* xrCtx = state.decoupled.xrContext.Get();
    xrpace::SlotPacer& pacer = automatic.pacer;
    const auto toNs = [&](LARGE_INTEGER t) { return t.QuadPart / freq.QuadPart * 1000000000LL + t.QuadPart % freq.QuadPart * 1000000000LL / freq.QuadPart; };
    std::int64_t reportedNs = txfg::pacing::NowNs();
    xrdecoupled::EyeImages eyeImages;   // outlives a slot: a timed-out wait continues in the next one
    auto eyesReady = [&] {
        if (!eyeImages.Acquire(state, state.chains, 5000000)) return false;
        if (eyeImages.Index(0) < state.images[0].size() && eyeImages.Index(1) < state.images[1].size()) return true;
        (void)eyeImages.Release(state, state.chains);
        return false;
    };
    while (!automatic.stop.load(std::memory_order_acquire)) {
        LARGE_INTEGER t0{}, t1{}, t2{}, t3{}, t4{};
        QueryPerformanceCounter(&t0);
        XrFrameWaitInfo waitInfo{XR_TYPE_FRAME_WAIT_INFO};
        XrFrameState frame{XR_TYPE_FRAME_STATE};
        const XrResult wr = state.WaitFrame(state.session, &waitInfo, &frame);
        QueryPerformanceCounter(&t1);
        if (XR_FAILED(wr) || wr == XR_SESSION_LOSS_PENDING) {
            automatic.errors.fetch_add(1, std::memory_order_relaxed);
            Sleep(4);
            continue;
        }
        if (automatic.stop.load(std::memory_order_acquire)) break;
        state.period.store(frame.predictedDisplayPeriod);
        state.lastDisplay.store(frame.predictedDisplayTime);
        XrFrameBeginInfo beginInfo{XR_TYPE_FRAME_BEGIN_INFO};
        const XrResult br = state.BeginFrame(state.session, &beginInfo);
        QueryPerformanceCounter(&t2);
        if (XR_FAILED(br)) {
            automatic.errors.fetch_add(1, std::memory_order_relaxed);
            continue;
        }

        if (frame.shouldRender == XR_FALSE) {
            XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO};
            end.displayTime = frame.predictedDisplayTime;
            end.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
            QueryPerformanceCounter(&t3);
            if (XR_FAILED(state.EndFrame(state.session, &end)))
                automatic.errors.fetch_add(1, std::memory_order_relaxed);
            QueryPerformanceCounter(&t4);
            AcquireSRWLockExclusive(&automatic.timingLock);
            automatic.waitMsSum += msBetween(t0, t1);
            automatic.beginMsSum += msBetween(t1, t2);
            automatic.workMsSum += msBetween(t2, t3);
            automatic.endMsSum += msBetween(t3, t4);
            ++automatic.timingN;
            ReleaseSRWLockExclusive(&automatic.timingLock);
            continue;
        }

        if (pacer.Active()) {
            XrTime wokeAt{};
            const std::int64_t woke = toNs(t1);
            const bool known = state.qpcToTime && XR_SUCCEEDED(state.qpcToTime(state.instance, &t1, &wokeAt));
            pacer.Begin(woke, known ? woke + (frame.predictedDisplayTime - wokeAt) : 0, frame.predictedDisplayTime, frame.predictedDisplayPeriod, true);
            if (woke - reportedNs > 10000000000LL) {
                auto text = pacer.Report(static_cast<double>(woke - reportedNs) / 1e9);
                reportedNs = woke;
                AcquireSRWLockExclusive(&automatic.timingLock);
                automatic.pacerReport = std::move(text);
                ReleaseSRWLockExclusive(&automatic.timingLock);
            }
        }
        const XrDuration dueThresh = (std::max)(frame.predictedDisplayPeriod * 3 / 2, static_cast<XrDuration>(16000000LL));
        const bool nativeDue = automatic.lastNativeSerial != 0 && automatic.lastNativeDisplay > 0 &&
            (frame.predictedDisplayTime - automatic.lastNativeDisplay) >= dueThresh;
        const DWORD waitMs = (automatic.lastNativeSerial == 0 || nativeDue) ? 4u : 0u;
        const bool gapPossible = automatic.layers.valid && automatic.layers.projection &&
            xrfg::AutoGapReady(frame.predictedDisplayTime, frame.predictedDisplayPeriod);
        int slotIdx = pacer.Enabled() ? pacer.Choose(automatic.lastNativeSerial, gapPossible, automatic.stop)
            : state.decoupled.PromoteReadySlot(automatic.lastNativeSerial, waitMs);
        if (slotIdx < 0) {
            static bool faultLogged{};
            if (!faultLogged) {
                std::uint64_t gDone{}, xDone{};
                HRESULT gHr{}, xHr{};
                state.decoupled.Diagnose(gDone, xDone, gHr, xHr);
                if (xDone == UINT64_MAX || FAILED(gHr) || FAILED(xHr)) {
                    faultLogged = true;
                    Log("xr-auto: decoupled presenter device/fence fault (gameFence=%llu xrFence=%llu nextFence=%llu gameRemoved=0x%08lX xrRemoved=0x%08lX)\n",
                        static_cast<unsigned long long>(gDone), static_cast<unsigned long long>(xDone),
                        static_cast<unsigned long long>(state.decoupled.nextFence),
                        static_cast<unsigned long>(gHr), static_cast<unsigned long>(xHr));
                }
            }
        }

        // No writable swapchain image in this slot: drop the engine frame and repeat the last layers below, not black.
        bool imagesBusy = false;
        if (slotIdx >= 0 && state.decoupled.ring[slotIdx].copyOk && !eyesReady()) {
            if (state.decoupled.ring[slotIdx].recentredNow) state.anchored = false;
            automatic.errors.fetch_add(1, std::memory_order_relaxed);
            xrfg::NoteRepeat();
            pacer.Forget();   // the scheduler counted this frame as shown
            state.decoupled.FinishReadingSlot(slotIdx);
            slotIdx = -1;
            imagesBusy = true;
        }

        if (slotIdx >= 0) {
            const xrdecoupled::Slot& sl = state.decoupled.ring[slotIdx];
            if (sl.recentredNow) state.anchored = false;
            bool copied = sl.copyOk;
            if (copied) {
                ID3D11Texture2D* eyes[2]{state.images[0][eyeImages.Index(0)].texture, state.images[1][eyeImages.Index(1)].texture};
                for (unsigned eye = 0; eye < 2; ++eye) xrCtx->CopyResource(eyes[eye], sl.xrTex[eye].Get());
                if (sl.cls == 0 && sl.renderedOk[0] && sl.renderedOk[1] && xrfg::Wanted()) {
                    xrfg::Input in{};
                    in.eye[0] = eyes[0];
                    in.eye[1] = eyes[1];
                    in.format = state.format;
                    for (unsigned eye = 0; eye < 2; ++eye) { in.pose[eye] = sl.pose[eye]; in.fov[eye] = sl.fov[eye]; }
                    in.displayTime = frame.predictedDisplayTime;
                    in.engineTime = sl.entryTime;
                    in.period = frame.predictedDisplayPeriod;
                    in.reset = sl.recentredNow || sl.sceneStreakReset ||
                        (automatic.lastNativeSerial != 0 && sl.serial != automatic.lastNativeSerial + 1);
                    in.gazeValid = sl.gazeOk; std::memcpy(in.gaze, sl.gaze, sizeof in.gaze);
                    in.foveaMode = sl.foveaMode;
                    in.haveWorldRot = sl.haveWorldRot;
                    if (sl.haveWorldRot) std::memcpy(in.worldRot, sl.worldRot, sizeof in.worldRot);
                    in.haveWorldPos = sl.haveWorldPos;
                    if (sl.haveWorldPos) std::memcpy(in.worldPos, sl.worldPos, sizeof in.worldPos);
                    in.haveCams = sl.haveCams;
                    if (sl.haveCams) {
                        std::memcpy(in.camRot, sl.camRot, sizeof in.camRot);
                        std::memcpy(in.camPos, sl.camPos, sizeof in.camPos);
                        in.camFar = sl.camFar;
                    }
                    // Decoupled presenter runs on xrDevice/xrContext; eye_depth owns gameDevice state and queries.
                    in.preBuiltTried = true;
                    if (sl.motionTried && sl.motionOk && sl.xrMv[0] && sl.xrMv[1] && sl.xrNr[0] && sl.xrNr[1]) {
                        in.preBuiltMotion[0] = sl.xrMv[0].Get();
                        in.preBuiltMotion[1] = sl.xrMv[1].Get();
                        in.preBuiltDepth[0] = sl.xrNr[0].Get();
                        in.preBuiltDepth[1] = sl.xrNr[1].Get();
                    }
                    xrfg::Output fgOut{};
                    (void)xrfg::Synthesize(xrCtx, in, fgOut);
                } else {
                    xrfg::NoteRepeat();
                }
            } else {
                xrfg::NoteRepeat();
            }
            if (copied) copied = eyeImages.Release(state, state.chains);

            std::array<XrCompositionLayerQuad, 2> quadLayers{};
            std::array<const XrCompositionLayerBaseHeader*, 2> quadHeaders{};
            for (unsigned eye = 0; eye < 2; ++eye) {
                auto& layer = quadLayers[eye];
                layer.type = XR_TYPE_COMPOSITION_LAYER_QUAD;
                layer.space = state.viewSpace;
                layer.eyeVisibility = eye ? XR_EYE_VISIBILITY_RIGHT : XR_EYE_VISIBILITY_LEFT;
                layer.subImage.swapchain = state.chains[eye];
                layer.subImage.imageRect.extent = {static_cast<int32_t>(state.width), static_cast<int32_t>(state.height)};
                layer.pose.orientation.w = 1;
                layer.pose.position.z = -2;
                layer.size.height = 4.f * std::tan(static_cast<float>(vrsettings::ScreenFovDeg()) * 0.5f * 3.14159265f / 180.f);
                layer.size.width = sl.wideScreen ? layer.size.height * 16.f / 9.f : layer.size.height * state.width / state.height;
                quadHeaders[eye] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&layer);
            }
            XrCompositionLayerProjection projectionLayer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
            std::array<XrCompositionLayerProjectionView, 2> views{{{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}}};
            const XrCompositionLayerBaseHeader* projectionHeader = nullptr;
            if (state.projection) {
                if (copied && sl.projection && sl.renderedOk[0] && sl.renderedOk[1]) {
                    for (unsigned eye = 0; eye < 2; ++eye) {
                        views[eye].pose = sl.pose[eye];
                        views[eye].fov = sl.fov[eye];
                        views[eye].subImage.swapchain = state.chains[eye];
                        views[eye].subImage.imageRect.extent = {static_cast<int32_t>(state.width), static_cast<int32_t>(state.height)};
                    }
                    projectionLayer.space = state.localSpace;
                    projectionLayer.viewCount = 2;
                    projectionLayer.views = views.data();
                    projectionHeader = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projectionLayer);
                    ++state.projected;
                    projectedTotal.fetch_add(1, std::memory_order_relaxed);
                } else if (copied) ++state.fallback;
            }
            if (projectionHeader) ++state.projectedStreak;
            else if (copied && state.anchorScreen) {
                if (!state.anchored || state.projectedStreak > 45) {
                    XrView v[2]{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
                    if (LocateAhead(0, v)) {
                        const XrQuaternionf q = v[0].pose.orientation;
                        const float fx = -(2.f * (q.x * q.z + q.w * q.y)), fz = -(1.f - 2.f * (q.x * q.x + q.y * q.y));
                        const float len = std::sqrt(fx * fx + fz * fz);
                        if (len > 1e-3f) {
                            const float yaw = std::atan2(-fx / len, -fz / len);
                            state.anchor.orientation = {0.f, std::sin(yaw * 0.5f), 0.f, std::cos(yaw * 0.5f)};
                            state.anchor.position = {
                                (v[0].pose.position.x + v[1].pose.position.x) * 0.5f + fx / len * 2.f,
                                (v[0].pose.position.y + v[1].pose.position.y) * 0.5f,
                                (v[0].pose.position.z + v[1].pose.position.z) * 0.5f + fz / len * 2.f};
                            state.anchored = true;
                            Log("xr-screen: cinema screen anchored at yaw %.1f deg\n", yaw * 57.2958f);
                        }
                    }
                }
                state.projectedStreak = 0;
                if (state.anchored) for (auto& ql : quadLayers) { ql.space = state.localSpace; ql.pose = state.anchor; }
            }

            XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO};
            end.displayTime = frame.predictedDisplayTime;
            end.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
            end.layerCount = copied ? 2u : 0u;
            end.layers = copied ? quadHeaders.data() : nullptr;
            if (projectionHeader) { end.layerCount = 1; end.layers = &projectionHeader; }

            std::array<XrCompositionLayerQuad, 3> extra{};
            std::array<const XrCompositionLayerBaseHeader*, 8> all{};
            if (xrlaser::Enabled()) {
                const bool screenShown = copied && !projectionHeader && state.anchored;
                const int room = static_cast<int>(state.maxLayers > end.layerCount ? state.maxLayers - end.layerCount : 0);
                const int n = xrlaser::Frame(xrCtx, state.localSpace, frame.predictedDisplayTime, screenShown, state.anchor,
                    quadLayers[0].size.width, quadLayers[0].size.height, extra.data(), room < 3 ? room : 3);
                if (n > 0) {
                    for (uint32_t i = 0; i < end.layerCount; ++i) all[i] = end.layers[i];
                    for (int i = 0; i < n; ++i) all[end.layerCount + i] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&extra[i]);
                    end.layerCount += static_cast<uint32_t>(n); end.layers = all.data();
                }
            }
            XrCompositionLayerQuad vignetteLayer{XR_TYPE_COMPOSITION_LAYER_QUAD};
            if (end.layerCount < state.maxLayers && end.layerCount < all.size() &&
                xrvignette::Frame(xrCtx, state.viewSpace, projectionHeader != nullptr, &vignetteLayer)) {
                if (end.layers != all.data()) { for (uint32_t i = 0; i < end.layerCount; ++i) all[i] = end.layers[i]; end.layers = all.data(); }
                all[end.layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&vignetteLayer);
            }
            XrCompositionLayerQuad hudLayer{XR_TYPE_COMPOSITION_LAYER_QUAD};
            if (xrhud::Ready() && end.layerCount < state.maxLayers && end.layerCount < all.size() &&
                xrhud::Frame(xrCtx, state.viewSpace, projectionHeader != nullptr, &hudLayer)) {
                if (end.layers != all.data()) { for (uint32_t i = 0; i < end.layerCount; ++i) all[i] = end.layers[i]; end.layers = all.data(); }
                all[end.layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&hudLayer);
            }
            XrCompositionLayerQuad iconLayer{XR_TYPE_COMPOSITION_LAYER_QUAD};
            if (xricon::Enabled() && end.layerCount < state.maxLayers && end.layerCount < all.size() &&
                xricon::Frame(xrCtx, state.viewSpace, projectionHeader != nullptr, &iconLayer)) {
                if (end.layers != all.data()) { for (uint32_t i = 0; i < end.layerCount; ++i) all[i] = end.layers[i]; end.layers = all.data(); }
                all[end.layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&iconLayer);
            }

            if (copied) { pacer.Submitted(0, false); xrCtx->Flush(); pacer.Flushed(); }
            if (!copied || !projectionHeader) pacer.Forget();
            QueryPerformanceCounter(&t3);
            const XrResult ended = state.EndFrame(state.session, &end);
            QueryPerformanceCounter(&t4);
            const bool endOk = XR_SUCCEEDED(ended);
            if (!endOk) automatic.errors.fetch_add(1, std::memory_order_relaxed);
            automatic.layers = {};
            if (endOk && copied) {
                automatic.layers.valid = true;
                automatic.layers.projection = projectionHeader != nullptr;
                if (automatic.layers.projection) automatic.native.fetch_add(1, std::memory_order_relaxed);
                automatic.layers.space = projectionLayer.space;
                automatic.layers.views = views;
                automatic.layers.nativeViews = views;
                for (uint32_t i = 0; i < end.layerCount && automatic.layers.quadCount < automatic.layers.quads.size(); ++i) {
                    const auto* layer = end.layers[i];
                    if (layer->type == XR_TYPE_COMPOSITION_LAYER_QUAD)
                        automatic.layers.quads[automatic.layers.quadCount++] = *reinterpret_cast<const XrCompositionLayerQuad*>(layer);
                }
            }
            automatic.lastNativeSerial = sl.serial;
            automatic.lastNativeDisplay = frame.predictedDisplayTime;
            automatic.consecutiveGaps = 0;

            AcquireSRWLockExclusive(&automatic.timingLock);
            automatic.waitMsSum += msBetween(t0, t1);
            automatic.beginMsSum += msBetween(t1, t2);
            automatic.workMsSum += msBetween(t2, t3);
            automatic.endMsSum += msBetween(t3, t4);
            ++automatic.timingN;
            if (endOk && copied && projectionHeader) {
                if (sl.entryTime && frame.predictedDisplayTime > sl.entryTime) {
                    const double ms = (frame.predictedDisplayTime - sl.entryTime) / 1e6;
                    automatic.pLatSum += ms; ++automatic.pLatN;
                    if (ms > automatic.pLatMax) automatic.pLatMax = ms;
                }
                const XrTime p = frame.predictedDisplayPeriod;
                if (automatic.pLastNewDisplay && p > 0 && frame.predictedDisplayTime - automatic.pLastNewDisplay < p * 30) {
                    const long long gap = (frame.predictedDisplayTime - automatic.pLastNewDisplay + p / 2) / p;
                    ++automatic.pGapHist[gap <= 1 ? 0 : gap == 2 ? 1 : gap == 3 ? 2 : 3];
                }
                automatic.pLastNewDisplay = frame.predictedDisplayTime;
                LARGE_INTEGER nowWall{}; QueryPerformanceCounter(&nowWall);
                if (automatic.pLastNewWall.QuadPart) {
                    const double ms = (nowWall.QuadPart - automatic.pLastNewWall.QuadPart) * 1000.0 / freq.QuadPart;
                    if (ms < 1000.0) ++automatic.pWallHist[ms < 16.7 ? 0 : ms < 27.8 ? 1 : ms < 38.9 ? 2 : 3];
                }
                automatic.pLastNewWall = nowWall;
            }
            ReleaseSRWLockExclusive(&automatic.timingLock);
            state.decoupled.FinishReadingSlot(slotIdx);
        } else {
            auto layers = automatic.layers;
            bool generated = false;
            bool flushedGpu = false;
            const std::int64_t gapStarted = txfg::pacing::NowNs();
            if (!imagesBusy && gapPossible && (pacer.Enabled() ? pacer.Generate() : automatic.consecutiveGaps < 2)) {
                bool ok = eyesReady();
                xrfg::Output out{};
                if (ok) {
                    ID3D11Texture2D* eyes[2]{state.images[0][eyeImages.Index(0)].texture, state.images[1][eyeImages.Index(1)].texture};
                    ok = xrfg::SynthesizeNext(xrCtx, eyes, out, frame.predictedDisplayTime);
                    flushedGpu = ok;
                }
                // Without an image the pair stays held: releasing it would show its undefined contents.
                if (ok) ok = eyeImages.Release(state, state.chains);
                if (ok) {
                    if (out.synthesized) {
                        for (unsigned eye = 0; eye < 2; ++eye) {
                            layers.views[eye].pose = out.pose[eye];
                            layers.views[eye].fov = out.fov[eye];
                        }
                        generated = true;
                    } else {
                        layers.views = layers.nativeViews;
                    }
                    automatic.layers.views = layers.views;
                } else {
                    layers.views = layers.nativeViews;
                }
            }
            XrCompositionLayerProjection projection{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
            projection.space = layers.space; projection.viewCount = 2; projection.views = layers.views.data();
            std::array<const XrCompositionLayerBaseHeader*, 9> headers{};
            uint32_t count{};
            if (layers.valid) {
                if (layers.projection) headers[count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projection);
                for (unsigned i = 0; i < layers.quadCount; ++i)
                    headers[count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&layers.quads[i]);
            }
            if (!generated) pacer.GenerateFailed();
            if (flushedGpu) {
                if (generated) pacer.Submitted(gapStarted, true);
                xrCtx->Flush();
                pacer.Flushed();
            }
            XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO};
            end.displayTime = frame.predictedDisplayTime;
            end.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
            end.layerCount = count;
            end.layers = count ? headers.data() : nullptr;
            QueryPerformanceCounter(&t3);
            const XrResult ended = state.EndFrame(state.session, &end);
            QueryPerformanceCounter(&t4);
            if (XR_FAILED(ended)) {
                automatic.errors.fetch_add(1, std::memory_order_relaxed);
                automatic.layers = {};
            } else if (layers.valid && layers.projection) {
                if (generated) automatic.generated.fetch_add(1, std::memory_order_relaxed);
                else automatic.repeated.fetch_add(1, std::memory_order_relaxed);
                ++automatic.consecutiveGaps;
            }
            AcquireSRWLockExclusive(&automatic.timingLock);
            automatic.waitMsSum += msBetween(t0, t1);
            automatic.beginMsSum += msBetween(t1, t2);
            automatic.workMsSum += msBetween(t2, t3);
            automatic.endMsSum += msBetween(t3, t4);
            ++automatic.timingN;
            ReleaseSRWLockExclusive(&automatic.timingLock);
        }
    }
    eyeImages.Drain(state, state.chains, 100000000);
    return 0;
}

bool StartAutoPresentation(ID3D11DeviceContext* context)
{
    if (automatic.active) return true;
    if (automatic.unavailable || !context || !state.qpcToTime || !xrfg::Compiled()) return false;
    if (state.decoupled.active && !state.upscale && state.decoupled.EnsureRing(state.width, state.height)) {
        if (eyedepth::MotionForFrameGen()) (void)state.decoupled.EnsureMotionRing(state.width, state.height);
        automatic.stop.store(false, std::memory_order_release);
        automatic.layers = {};
        automatic.lastNativeSerial = 0;
        automatic.lastNativeDisplay = 0;
        automatic.consecutiveGaps = 0;
        const bool paced = automatic.pacer.Start(automatic.pacerMode, state.decoupled);
        if (automatic.pacerMode != xrpace::Off) Log("xr-slots: XrSlotScheduler=%d %s\n", automatic.pacerMode, !paced ? "not available" : automatic.pacer.Enabled() ? "on" : "measuring only");
        automatic.thread = CreateThread(nullptr, 0, &DecoupledPresenterThread, nullptr, 0, nullptr);
        if (automatic.thread) {
            SetThreadPriority(automatic.thread, THREAD_PRIORITY_HIGHEST);
            automatic.decoupledMode = true;
            automatic.active = true;
            Log("xr-auto: decoupled 90 Hz high-priority presenter enabled (gpuPriority=%d)\n", state.decoupled.gpuPriority);
            return true;
        }
    }
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    context->GetDevice(device.GetAddressOf());
    if (!device || (device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)) {
        automatic.unavailable=true;
        return false;
    }
    if ((state.device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED) ||
        FAILED(context->QueryInterface(IID_PPV_ARGS(&automatic.protection)))) {
        automatic.unavailable=true;
        Log("xr-auto: the D3D11 context cannot be shared; using native frames\n");
        return false;
    }
    automatic.decoupledMode=false;
    automatic.context=context;
    context->QueryInterface(IID_PPV_ARGS(&automatic.context1));
    ComPtr<ID3D11Device1> dev1;
    if (automatic.context1 && SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dev1))) && dev1) {
        const D3D_FEATURE_LEVEL fl = device->GetFeatureLevel();
        dev1->CreateDeviceContextState(0, &fl, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device), nullptr, &automatic.ctxState);
    }
    automatic.priorProtection=automatic.protection->SetMultithreadProtected(TRUE)!=FALSE;
    automatic.active=automatic.waits.Start(state.session, state.WaitFrame, state.instance, state.qpcToTime, &RenderAutoGap);
    if (!automatic.active) {
        automatic.protection->SetMultithreadProtected(automatic.priorProtection);
        automatic.protection.Reset();
        automatic.context.Reset();
        automatic.unavailable=true;
        Log("xr-auto: display worker creation failed; using native frames\n");
    } else Log("xr-auto: native-first display slots enabled\n");
    return automatic.active;
}

void ReportPeriodic(bool autoActive, bool autoMode)
{
    const DWORD now=GetTickCount();
    if (!state.lastReport) state.lastReport=now;
    if (now-state.lastReport<10000) return;
    float hz{}; if (state.getRate) state.getRate(state.session,&hz);
    Log("xr-screen: submitted=%u skipped=%u inMs=%lu applicationSubmitFps=%.2f displayHz=%.1f endTick=%llu\n",
        state.submitted,state.skipped,now-state.lastReport,state.submitted*1000.0/(now-state.lastReport),hz,GetTickCount64());
    Log("xr-screen: noEyes otherShader=%u notBackBuffer=%u noInput=%u inputLayout=%u aliased=%u compositor=%p relearned=%u offBackAccepted=%u\n",
        state.emptyWhy[0],state.emptyWhy[1],state.emptyWhy[2],state.emptyWhy[3],state.emptyWhy[4],
        static_cast<void*>(state.compositor.Get()),state.relearned,state.offBackAccepted);
    state.offBackAccepted=0;
    for (auto& n:state.emptyWhy) n=0;
    const double n=state.stepFrames?state.stepFrames:1;
    Log("xr-timing: frames=%u meanMs/maxMs waitFrame=%.2f/%.2f beginFrame=%.2f/%.2f acquireWaitImages=%.2f/%.2f copyRelease=%.2f/%.2f endFrame=%.2f/%.2f gameBetweenSubmits=%.2f/%.2f intervals>12.5ms=%u >20ms=%u\n",
        state.stepFrames,state.stepSum[0]/n,state.stepMax[0],state.stepSum[1]/n,state.stepMax[1],state.stepSum[2]/n,state.stepMax[2],
        state.stepSum[3]/n,state.stepMax[3],state.stepSum[4]/n,state.stepMax[4],state.stepSum[5]/n,state.stepMax[5],state.late12,state.late20);
    state.late12=state.late20=0;
    if (state.projection) { Log("xr-projection: projected=%u fallbackHeadLocked=%u\n",state.projected.exchange(0),state.fallback.exchange(0)); }
    Log("xr-frame: projection=%u screenStereoScene=%u screenFlat2d=%u noEyes=%u monoFlat=%u cutscene=%d\n",state.classFrames[0],state.classFrames[1],
        state.classFrames[2],state.classFrames[3],state.monoFrames,vrcam::CutsceneActive()?1:0);
    for (auto& count:state.classFrames) count=0;
    state.monoFrames=0;
    unsigned gapHist[4]{}, wallHist[4]{};
    double latSum{}, latMax{}; unsigned latN{};
    if (automatic.decoupledMode) {
        AcquireSRWLockExclusive(&automatic.timingLock);
        for (int i=0;i<4;++i) { gapHist[i]=automatic.pGapHist[i]; automatic.pGapHist[i]=0; wallHist[i]=automatic.pWallHist[i]; automatic.pWallHist[i]=0; }
        latSum=automatic.pLatSum; latMax=automatic.pLatMax; latN=automatic.pLatN;
        automatic.pLatSum=automatic.pLatMax=0; automatic.pLatN=0;
        ReleaseSRWLockExclusive(&automatic.timingLock);
    } else {
        for (int i=0;i<4;++i) { gapHist[i]=state.gapHist[i]; state.gapHist[i]=0; wallHist[i]=state.wallHist[i]; state.wallHist[i]=0; }
        latSum=state.latSum; latMax=state.latMax; latN=state.latN;
        state.latSum=state.latMax=0; state.latN=0;
    }
    Log("xr-pace: %s new-image display gaps 1=%u 2=%u 3=%u 4+=%u periods, wall ~11/22/33/44+ ms %u/%u/%u/%u; repeats=%u repeatFails=%u\n",
        state.halfRate?"Quality (half rate)":"Performance (full rate)",gapHist[0],gapHist[1],gapHist[2],gapHist[3],
        wallHist[0],wallHist[1],wallHist[2],wallHist[3],state.repeats,state.repeatFails);
    Log("xr-pace: new image present->display mean/max %.1f/%.1f ms (n=%u)%s; Quality second period: %s, synthesized-first frames=%u extrapolated-second frames=%u nativeFails=%u\n",
        latN?latSum/latN:0.0,latMax,latN,state.qpcToTime?"":" (no XR_KHR_win32_convert_performance_counter_time)",
        !state.halfRate?"n/a":!xrfg::Wanted()?"repeat":vrsettings::FrameGen()==2?"extrapolated (XrFrameGen=2)":"synthesized (XrFrameGen=1)",
        state.fgShown,state.fgExtrapShown,state.fgNativeFails);
    state.fgShown=state.fgExtrapShown=state.fgNativeFails=0;
    vrsettings::SetSynthPacing((state.halfRate || state.cad3) && xrfg::Wanted());
    if (state.paceSkip) { --state.paceSkip; state.paceN=0; state.paceWallMs=0; }
    if (!autoMode && state.paceGuard && state.livePace && !state.halfRate && !state.autoHalf && state.paceN>=200 && state.paceWallMs>0) {
        const double newRate=state.paceN*1000.0/state.paceWallMs, displayHz=1000.0/state.pacePeriodMs, deficit=1.0-newRate/displayHz;
        if (state.cad3) {
            const double want=displayHz*2.0/3.0;
            state.cad3Slow=newRate<want*0.9?state.cad3Slow+1:0;
            if (state.cad3Slow>=2) {
                state.autoCad3=false; state.autoHalf=true;
                Log("xr-pace: pace guard: %.1f new images/s in the two-thirds cadence (wants %.1f) -> half rate for this session (E081)\n",newRate,want);
            }
        } else if (deficit>0.20 || (deficit>0.12 && state.paceSlow>=1)) {
            const bool twoThirds=state.pace3 && deficit<0.32 && xrfg::Wanted() && !state.upscale;
            if (twoThirds) state.autoCad3=true; else state.autoHalf=true;
            Log("xr-pace: pace guard: %.1f new images/s at %.1f Hz (%.0f %% short) at the full rate -> %s for this session (XrPaceGuard, E080/E081)\n",
                newRate,displayHz,deficit*100.0,twoThirds?"two-thirds cadence (60 + 30 at 90 Hz)":"half rate");
        }
        if (!state.cad3) state.paceSlow=deficit>0.12?state.paceSlow+1:0;
    }
    if (state.cad3) {
        Log("xr-pace: two-thirds cadence: engine frames A=%u B=%u (S shown %u, fallback %u)\n",state.cad3Shown[0],state.cad3Shown[1]+state.cad3Shown[2],state.cad3Shown[1],state.cad3Shown[2]);
        for (auto& c:state.cad3Shown) c=0;
    }
    state.paceN=0; state.paceWallMs=0;
    if (autoActive) {
        const unsigned curNative = automatic.native.load(std::memory_order_relaxed);
        const unsigned curGenerated = automatic.generated.load(std::memory_order_relaxed);
        const unsigned curRepeated = automatic.repeated.load(std::memory_order_relaxed);
        const unsigned curErrors = automatic.errors.load(std::memory_order_relaxed);
        const unsigned dn = curNative - automatic.prevNative;
        const unsigned dg = curGenerated - automatic.prevGenerated;
        const unsigned dr = curRepeated - automatic.prevRepeated;
        automatic.prevNative = curNative;
        automatic.prevGenerated = curGenerated;
        automatic.prevRepeated = curRepeated;
        double wMs{}, bMs{}, wkMs{}, eMs{}; unsigned tN{};
        if (automatic.decoupledMode) {
            AcquireSRWLockExclusive(&automatic.timingLock);
            tN = automatic.timingN;
            if (tN) {
                wMs = automatic.waitMsSum / tN; bMs = automatic.beginMsSum / tN;
                wkMs = automatic.workMsSum / tN; eMs = automatic.endMsSum / tN;
            }
            automatic.waitMsSum = automatic.beginMsSum = automatic.workMsSum = automatic.endMsSum = 0;
            automatic.timingN = 0;
            ReleaseSRWLockExclusive(&automatic.timingLock);
        }
        const double sec = (now - state.lastReport) > 0 ? (now - state.lastReport) / 1000.0 : 10.0;
        Log("xr-auto: 10s native=%u generated=%u repeated=%u (total=%.1f/s) | session native=%u generated=%u repeated=%u errors=%u | decoupled=%d gpuPriority=%d | presenterMs wait=%.2f begin=%.2f work=%.2f end=%.2f\n",
            dn, dg, dr, static_cast<double>(dn + dg + dr) / sec,
            curNative, curGenerated, curRepeated, curErrors,
            automatic.decoupledMode ? 1 : 0, state.decoupled.active ? state.decoupled.gpuPriority : 0,
            wMs, bMs, wkMs, eMs);
    }
    {
        std::string slots;
        AcquireSRWLockExclusive(&automatic.timingLock);
        slots.swap(automatic.pacerReport);
        ReleaseSRWLockExclusive(&automatic.timingLock);
        if (!slots.empty()) Log("xr-slots: %s\n", slots.c_str());
    }
    xrfg::Report();
    xrdlss::Report();
    eyedepth::Report();
    state.repeats=state.repeatFails=0;
    if (state.captureAsync) { unsigned st{}, wr{}, dr{}; gfx::StereoCaptureCounts(st,wr,dr); Log("xr-capture: async pairs started=%u read=%u dropped=%u (max %u, every %lu ms)\n",st,wr,dr,state.captureMax,state.captureMs); }
    if (state.captureMs) {
        Log("xr-eyecompare: same/differ/uniform projection=%u/%u/%u screenStereoScene=%u/%u/%u screenFlat2d=%u/%u/%u\n",
            state.cmpSame[0],state.cmpDiff[0],state.cmpUniform[0],state.cmpSame[1],state.cmpDiff[1],state.cmpUniform[1],
            state.cmpSame[2],state.cmpDiff[2],state.cmpUniform[2]);
        for (int k=0;k<4;++k) state.cmpSame[k]=state.cmpDiff[k]=state.cmpUniform[k]=0;
    }
    for (int i=0;i<6;++i) state.stepSum[i]=state.stepMax[i]=0;
    state.stepFrames=0;
    state.submitted=state.skipped=0; state.lastReport=now;
}

void Submit(ID3D11DeviceContext* context,const std::array<ID3D11Texture2D*,2>& sources)
{
    if (!Events() || !state.running) return;
    const bool autoMode=vrsettings::FrameGen()==3;
    if (!autoMode) StopAutoPresentation();
    const bool autoActive=autoMode && StartAutoPresentation(context);
    const bool autoDecoupled=autoActive && automatic.decoupledMode;
    {   // E069 (L4 play7): the panel's Quality choice switches the pacing at once. The session had started at a fixed 140 %
        // (full rate) and the user chose Quality in the panel; the pacing waited for a restart that never came, so the
        // whole session ran 3744x3824 at 90 Hz (GPU 17 ms, new images 69 % one / 30 % two periods = the uneven fps in
        // fpsVR) and frame generation never ran. The eye size still changes only at the next start (E059).
        const int scale=vrsettings::RenderScalePercent();
        if (scale!=state.paceScale) { state.paceScale=scale; state.autoHalf=false; state.autoCad3=false; state.paceSlow=0; state.cad3Slow=0; }   // E080: a new choice starts over
        const bool want=!autoMode && (state.livePace ? (scale==vrsettings::RenderScaleQuality || state.autoHalf) : state.initialHalfRate);
        if (want!=state.halfRate) {
            state.halfRate=want; state.paceSkip=1; state.paceN=0; state.paceWallMs=0;   // E082: the window of a change mixes two cadences
            Log("xr-pace: pacing switched live to %s (%s; eye size %ux%u stays until the next start)\n",
                want?"Quality (half rate)":"Performance (full rate)",state.autoHalf?"pace guard, E080":"VR panel",state.width,state.height);
        }
        // E081: two-thirds cadence while the guard chose it (never together with the half rate or the upscaler).
        const bool want3=!autoMode && state.livePace && (state.autoCad3 || state.forceCad3) && !state.halfRate && !state.upscale && xrfg::Wanted();
        if (want3!=state.cad3) {
            state.cad3=want3; state.cadPhase=0; state.heldValid=false; state.paceSkip=1; state.paceN=0; state.paceWallMs=0;
            Log("xr-pace: two-thirds cadence %s (2 engine frames + 1 synthesized per 3 display periods, E081)\n",want3?"on":"off");
        }
    }
    static LARGE_INTEGER frequency{}; if (!frequency.QuadPart) QueryPerformanceFrequency(&frequency);
    LARGE_INTEGER mark{}; QueryPerformanceCounter(&mark);
    const auto step=[&](int slot) {
        LARGE_INTEGER now{}; QueryPerformanceCounter(&now);
        const double ms=(now.QuadPart-mark.QuadPart)*1000.0/frequency.QuadPart;
        state.stepSum[slot]+=ms; if (ms>state.stepMax[slot]) state.stepMax[slot]=ms; mark=now;
        if (slot==0) { waitMicros.fetch_add(static_cast<unsigned long long>(ms*1000.0),std::memory_order_relaxed); waitFrames.fetch_add(1,std::memory_order_relaxed); }
    };
    if (state.lastSubmitEnd.QuadPart) {
        const double ms=(mark.QuadPart-state.lastSubmitEnd.QuadPart)*1000.0/frequency.QuadPart;
        state.stepSum[5]+=ms; if (ms>state.stepMax[5]) state.stepMax[5]=ms;
    }
    ++state.stepFrames;
    if (state.prevMark.QuadPart) {
        const double interval=(mark.QuadPart-state.prevMark.QuadPart)*1000.0/frequency.QuadPart;
        if (interval>12.5) ++state.late12;
        if (interval>20.0) ++state.late20;
    }
    state.prevMark=mark;
    XrTime entryTime{};   // E066: XrTime of this Present (latency to the display of the new image)
    if (state.qpcToTime && XR_FAILED(state.qpcToTime(state.instance,&mark,&entryTime))) entryTime=0;
    XrFrameWaitInfo wait{XR_TYPE_FRAME_WAIT_INFO}; XrFrameState frame{XR_TYPE_FRAME_STATE};
    if (!autoDecoupled) {
        if (autoActive && !automatic.waits.Take(frame)) {
            StopAutoPresentation();
            automatic.unavailable=true;
            return;
        }
    } else {
        frame.predictedDisplayPeriod = state.period.load();
        frame.predictedDisplayTime = state.lastDisplay.load();
        frame.shouldRender = XR_TRUE;
    }
    struct NativeTicket { bool owned; ~NativeTicket() { if (owned) automatic.waits.Complete(); } } nativeTicket{autoActive && !autoDecoupled};
    if (!autoActive && !Ok(state.WaitFrame(state.session,&wait,&frame),"wait frame")) return;
    if (!autoDecoupled) {
        state.period.store(frame.predictedDisplayPeriod);
        state.lastDisplay.store(frame.predictedDisplayTime);
    }
    if (state.pad) xrinput::Sync();
    if (state.pad && fovea::GazeWanted()) {   // D027: gaze for eye-tracked foveation (VIEW space, this frame's display time)
        float gazeDir[3]{};
        bool gazeOk = false;
        if (!fovea::SimGaze(gazeDir, gazeOk))   // E073 lab: FoveationSimGaze=1 replaces the tracker
            gazeOk = frame.predictedDisplayTime ? xrinput::LocateGaze(state.viewSpace, frame.predictedDisplayTime, gazeDir) : false;
        fovea::SetGaze(gazeDir, gazeOk);
        state.gazeOk=gazeOk; std::memcpy(state.gaze,gazeDir,sizeof state.gaze);   // E066 frame-generation foveation
    } else state.gazeOk=false;
    bool recentredNow=false;
    if (state.pad && xrinput::TakeRecentre()) {
        recentredNow=true;
        // E031: L3+R3 recentres the head-tracked view (vr_camera, like F8) and re-anchors the cinema screen ahead.
        if (state.projection) vrcam::RequestRecentre();
        if (!autoDecoupled) state.anchored=false;
        Log("xr-screen: recentre (L3+R3): view origin reset, cinema screen re-anchors when next shown\n");
    }
    step(0);
    if (!autoDecoupled) {
        XrFrameBeginInfo begin{XR_TYPE_FRAME_BEGIN_INFO};
        if (!Ok(state.BeginFrame(state.session,&begin),"begin frame")) return;
    }
    step(1);
    gpuprof::Stamp(context,gpuprof::AfterWait);
    // Phase 3: the pose/FOV each eye was rendered with (vr_camera matched them); E041 frame class.
    XrPosef renderedPose[2]{}; XrFovf renderedFov[2]{}; bool renderedOk[2]{};
    if (state.projection) vrcam::TakeRenderedViews(renderedPose,renderedFov,renderedOk);
    const bool sceneNow=!state.projection || vrcam::TakeSceneFrame();
    state.noSceneStreak=sceneNow?0:state.noSceneStreak+1;
    const bool sceneFrame=state.noSceneStreak<3;   // E041: single frames without the flag occur inside scenes (e41-cut2)
    const int cls=!sources[0]||!sources[1] ? 3 : state.projection&&renderedOk[0]&&renderedOk[1] ? 0 : sceneFrame ? 1 : 2;
    NoteFrameClass(cls);
    if (state.captureMs) CompareEyes(context,sources,cls);
    std::array<uint32_t,2> index{};
    std::array<bool,2> acquired{}, waited{};
    bool copied=frame.shouldRender!=XR_FALSE && sources[0] && sources[1];
    int decoupledSlot = -1;
    if (autoDecoupled) {
        if (copied) {
            decoupledSlot = state.decoupled.AcquireWriteSlot();
            if (decoupledSlot < 0) copied = false;
        }
    } else {
        for (unsigned eye=0;eye<2 && copied;++eye) {
            XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
            acquired[eye]=Ok(state.AcquireSwapchainImage(state.chains[eye],&acquire,&index[eye]),"acquire image");
            if (!acquired[eye]) { copied=false; break; }
            XrSwapchainImageWaitInfo imageWait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO}; imageWait.timeout=XR_INFINITE_DURATION;
            waited[eye]=Ok(state.WaitSwapchainImage(state.chains[eye],&imageWait),"wait image");
            copied=waited[eye];
        }
    }
    step(2);
    // E073: with the upscaler the copy/AA pass writes render-size images; txfg upscales them into the swapchain below.
    ID3D11Texture2D* dst[2]{};
    for (unsigned eye=0;eye<2 && copied;++eye) {
        if (autoDecoupled) dst[eye]=state.decoupled.ring[decoupledSlot].gameTex[eye].Get();
        else if (state.decoupled.active && !state.upscale) dst[eye]=state.decoupled.ring[0].gameTex[eye].Get();
        else dst[eye]=state.upscale?state.ups[eye].Get():state.images[eye][index[eye]].texture;
    }
    // E086: DLAA consumer flag for eye_depth (live-switchable via VR panel).
    const bool dlaaSelected = vrsettings::AntiAliasing() == 3 && xrdlss::Available();
    eyedepth::SetDlssConsumer(dlaaSelected);
    bool sharedMotionTried = false, sharedMotionOk = false;
    ID3D11Texture2D* sharedMv[2]{};
    ID3D11Texture2D* sharedNr[2]{};
    if (copied) {
        fovea::DrawGazeMarker(context,sources[0],sources[1]);   // D027 check aid (FoveationGazeMarker=1)
        // E057: with FXAA on, the pair copy was overwritten by the FXAA pass (0.085 ms GPU at 2672x2728, L2 e57-base2):
        // validate only and copy an eye only where FXAA refuses it. XrCopyBeforeAa=1 = old order (copy, then FXAA).
        const bool aaWrites=vrsettings::AntiAliasing()>=1 && !state.copyBeforeAa;
        copied=gfx::CopyStereoPair(context,sources,{dst[0],dst[1]},!aaWrites)==gfx::EyeCopyResult::Copied;
        gpuprof::Stamp(context,gpuprof::AfterCopy);
        // B001 (tester report 2026-11-25): frames for the cinema screen that are not a Track View cutscene show the left
        // image in both eyes: class 2 (menu, pause, video: the eye textures can hold different, canted scene frames) and
        // class 1 outside a cutscene (transition frames). A cutscene keeps the engine's own stereo pair (E041).
        const bool monoScreen=state.flatMono && (cls==2 || (cls==1 && !vrcam::CutsceneActive()));
        if (!copied) Log("xr-screen: pair copy rejected; submitting no layers\n");
        else if (vrsettings::AntiAliasing() >= 1) {   // E052/E063/E086: FXAA / TAA / NVIDIA NGX DLAA
            float rot[2][9]{}, pos[2][3]{}; bool rotOk[2]{};
            const bool haveRot = cls == 0 && !monoScreen && vrcam::RenderedWorldRotation(rot, rotOk, pos);
            bool dlaaDone = false;
            if (dlaaSelected && haveRot && renderedOk[0] && renderedOk[1]) {
                // E086: build per-eye depth + camera motion vectors ONCE and share with both DLAA and txfg.
                float clipNear{}, clipFar{};
                if (vrcam::RenderedClip(clipNear, clipFar)) {
                    D3D11_TEXTURE2D_DESC sd{}; sources[0]->GetDesc(&sd);
                    sharedMotionTried = true;
                    if (eyedepth::TakeFrame(context, sd.Width, sd.Height, vrsettings::FrameGen() == 0)) {
                        eyedepth::Camera curCam[2]{};
                        for (int e = 0; e < 2; ++e) {
                            std::memcpy(curCam[e].rot, rot[e], sizeof curCam[e].rot);
                            std::memcpy(curCam[e].pos, pos[e], sizeof curCam[e].pos);
                            curCam[e].tan[0] = std::tan(renderedFov[e].angleLeft); curCam[e].tan[1] = std::tan(renderedFov[e].angleRight);
                            curCam[e].tan[2] = std::tan(renderedFov[e].angleUp);   curCam[e].tan[3] = std::tan(renderedFov[e].angleDown);
                        }
                        bool dlssReset = recentredNow || state.noSceneStreak > 0 || !state.havePrevDlssCam;
                        if (!dlssReset) {
                            const float dx = curCam[0].pos[0] - state.prevDlssCam[0].pos[0];
                            const float dy = curCam[0].pos[1] - state.prevDlssCam[0].pos[1];
                            const float dz = curCam[0].pos[2] - state.prevDlssCam[0].pos[2];
                            float tr = 0.0f;
                            for (int i = 0; i < 9; ++i) tr += state.prevDlssCam[0].rot[i] * curCam[0].rot[i];
                            const float c = (tr - 1.0f) * 0.5f;
                            const float deg = std::acos(c > 1.0f ? 1.0f : c < -1.0f ? -1.0f : c) * 57.29578f;
                            if (dx * dx + dy * dy + dz * dz > 0.25f || deg > 25.0f) dlssReset = true;
                        }
                        ID3D11Texture2D* dep[2]{eyedepth::Depth(0), eyedepth::Depth(1)};
                        sharedMotionOk = eyedepth::Build(context, dep, clipFar, curCam,
                                                         dlssReset ? curCam : state.prevDlssCam, sharedMv, sharedNr);
                        std::memcpy(state.prevDlssCam, curCam, sizeof curCam);
                        state.havePrevDlssCam = true;
                        if (sharedMotionOk) {
                            xrdlss::EvalInput di{};
                            di.color[0] = sources[0]; di.color[1] = sources[1];
                            di.depth[0] = sharedNr[0]; di.depth[1] = sharedNr[1];
                            di.motion[0] = sharedMv[0]; di.motion[1] = sharedMv[1];
                            vrcam::RenderedJitter(di.jitterX, di.jitterY);
                            const float dtMs = state.prevDlssTime > 0 && frame.predictedDisplayTime > state.prevDlssTime
                                                   ? static_cast<float>(frame.predictedDisplayTime - state.prevDlssTime) * 1e-6f
                                                   : (frame.predictedDisplayPeriod > 0 ? static_cast<float>(frame.predictedDisplayPeriod) * 1e-6f : 11.111f);
                            di.deltaMs = dtMs;
                            di.reset = dlssReset;
                            if (vrsettings::DlaaWindow() && !xrlaser::EditingSettings()) {
                                di.area = vrsettings::DlaaArea();
                                for (int e = 0; e < 2; ++e) fovea::DlaaCentre(e, di.u[e], di.v[e]);
                            }
                            const xrdlss::EvalOutput dout = xrdlss::Evaluate(context, di);
                            if (dout.ok && dout.color[0] && dout.color[1]) {
                                for (unsigned eye = 0; eye < 2; ++eye) {
                                    if (!eyeaa::ApplyPostGrade(context, dout.color[eye], dst[eye]))
                                        context->CopyResource(dst[eye], dout.color[eye]);
                                }
                                eyeaa::ResetTemporal();
                                dlaaDone = true;
                                state.prevDlssTime = frame.predictedDisplayTime;
                            }
                        }
                    }
                }
            } else {
                xrdlss::NoteReset();
                state.havePrevDlssCam = false;
            }
            if (!dlaaDone) {
                // E063: VrAntiAliasing=2 (or DLAA fallback when depth/NGX unavailable) adds temporal accumulation on projection frames;
                // any other frame (menu, cinema screen, unmatched eye) restarts the histories.
                const bool temporal = (vrsettings::AntiAliasing() == 2 || vrsettings::AntiAliasing() == 3) && haveRot;
                if (!temporal) eyeaa::ResetTemporal();
                for (unsigned eye=0;eye<2;++eye) {
                    // B001: the mono rule below never ran with anti-aliasing on (this branch comes first); same rule here.
                    if (eye==1 && monoScreen) { context->CopyResource(dst[1],dst[0]); ++state.monoFrames; break; }
                    bool done=false;
                    if (temporal) {
                        eyeaa::TemporalView v;
                        v.tan[0]=std::tan(renderedFov[eye].angleLeft); v.tan[1]=std::tan(renderedFov[eye].angleRight);
                        v.tan[2]=std::tan(renderedFov[eye].angleUp); v.tan[3]=std::tan(renderedFov[eye].angleDown);
                        std::memcpy(v.rot,rot[eye],sizeof v.rot);
                        std::memcpy(v.pos,pos[eye],sizeof v.pos); v.havePos=true;
                        done=eyeaa::ApplyTemporal(context,sources[eye],dst[eye],static_cast<int>(eye),v);
                    }
                    if (!done) done=eyeaa::Apply(context,sources[eye],dst[eye]);
                    if (!done && aaWrites) context->CopyResource(dst[eye],sources[eye]);
                }
            }
            gpuprof::Stamp(context,gpuprof::AfterAa);
        }
        else if (monoScreen) {
            // E041: no 3D scene this frame (menu, splash, loading card, video): the picture is 2D, so both eyes get the
            // left image; it can only fuse at the screen distance, also when the eye textures hold different frames.
            context->CopyResource(dst[1],sources[0]);
            ++state.monoFrames;
        }
        if (autoDecoupled && !sharedMotionTried && cls == 0 && !monoScreen && renderedOk[0] && renderedOk[1] &&
            eyedepth::MotionForFrameGen() && xrfg::Wanted()) {
            float rot[2][9]{}, pos[2][3]{}; bool rotOk[2]{};
            float clipNear{}, clipFar{};
            if (vrcam::RenderedWorldRotation(rot, rotOk, pos) && rotOk[0] && rotOk[1] &&
                vrcam::RenderedClip(clipNear, clipFar)) {
                D3D11_TEXTURE2D_DESC sd{}; sources[0]->GetDesc(&sd);
                sharedMotionTried = true;
                if (eyedepth::TakeFrame(context, sd.Width, sd.Height)) {
                    eyedepth::Camera curCam[2]{};
                    for (int e = 0; e < 2; ++e) {
                        std::memcpy(curCam[e].rot, rot[e], sizeof curCam[e].rot);
                        std::memcpy(curCam[e].pos, pos[e], sizeof curCam[e].pos);
                        curCam[e].tan[0] = std::tan(renderedFov[e].angleLeft); curCam[e].tan[1] = std::tan(renderedFov[e].angleRight);
                        curCam[e].tan[2] = std::tan(renderedFov[e].angleUp);   curCam[e].tan[3] = std::tan(renderedFov[e].angleDown);
                    }
                    bool mvReset = recentredNow || state.noSceneStreak > 0 || !state.havePrevDlssCam;
                    if (!mvReset) {
                        const float dx = curCam[0].pos[0] - state.prevDlssCam[0].pos[0];
                        const float dy = curCam[0].pos[1] - state.prevDlssCam[0].pos[1];
                        const float dz = curCam[0].pos[2] - state.prevDlssCam[0].pos[2];
                        float tr = 0.0f;
                        for (int i = 0; i < 9; ++i) tr += state.prevDlssCam[0].rot[i] * curCam[0].rot[i];
                        const float c = (tr - 1.0f) * 0.5f;
                        const float deg = std::acos(c > 1.0f ? 1.0f : c < -1.0f ? -1.0f : c) * 57.29578f;
                        if (dx * dx + dy * dy + dz * dz > 0.25f || deg > 25.0f) mvReset = true;
                    }
                    ID3D11Texture2D* dep[2]{eyedepth::Depth(0), eyedepth::Depth(1)};
                    sharedMotionOk = eyedepth::Build(context, dep, clipFar, curCam,
                                                     mvReset ? curCam : state.prevDlssCam, sharedMv, sharedNr);
                    std::memcpy(state.prevDlssCam, curCam, sizeof curCam);
                    state.havePrevDlssCam = true;
                }
            }
        }
    }
    if (autoDecoupled) {
        {
            const bool wideEyes=vrcam::CutsceneWideFrame(), wide2d=promptdraw::TakeWideFrame();
            if (wideEyes || wide2d) state.wideHold=6; else if (state.wideHold) --state.wideHold;
        }
        int slotIdx = decoupledSlot;
        if (slotIdx < 0) slotIdx = state.decoupled.AcquireWriteSlot();
        if (slotIdx >= 0) {
            xrdecoupled::Slot& sl = state.decoupled.ring[slotIdx];
            sl.cls = cls;
            sl.projection = state.projection && copied && cls == 0 && renderedOk[0] && renderedOk[1];
            sl.wideScreen = (cls == 1 || cls == 2) && state.wideHold > 0;
            sl.recentredNow = recentredNow;
            sl.sceneStreakReset = state.noSceneStreak > 0;
            sl.copyOk = copied;
            sl.entryTime = entryTime;
            for (unsigned eye = 0; eye < 2; ++eye) {
                sl.pose[eye] = renderedPose[eye];
                sl.fov[eye] = renderedFov[eye];
                sl.renderedOk[eye] = renderedOk[eye];
            }
            sl.gazeOk = state.gazeOk;
            std::memcpy(sl.gaze, state.gaze, sizeof sl.gaze);
            sl.foveaMode = vrsettings::FoveationMode();
            sl.haveWorldRot = sl.haveWorldPos = sl.haveCams = false;
            if (sl.projection) {
                float wr[2][9]{}; bool wok[2]{}; float wp[2][3]{};
                if (vrcam::RenderedWorldRotation(wr, wok, wp) && wok[0]) {
                    sl.haveWorldRot = true; std::memcpy(sl.worldRot, wr[0], sizeof sl.worldRot);
                    sl.haveWorldPos = true; std::memcpy(sl.worldPos, wp[0], sizeof sl.worldPos);
                }
                float clipNear{}, clipFar{};
                if (wok[0] && wok[1] && vrcam::RenderedClip(clipNear, clipFar)) {
                    sl.haveCams = true;
                    std::memcpy(sl.camRot, wr, sizeof sl.camRot);
                    std::memcpy(sl.camPos, wp, sizeof sl.camPos);
                    sl.camFar = clipFar;
                }
            }
            sl.motionOk = false;
            if (copied && sl.projection && sharedMotionOk && sharedMv[0] && sharedMv[1] && sharedNr[0] && sharedNr[1] &&
                state.decoupled.EnsureMotionRing(state.width, state.height)) {
                bool ringOk = true;
                for (unsigned eye = 0; eye < 2; ++eye) {
                    if (!sl.gameMv[eye] || !sl.gameNr[eye]) { ringOk = false; break; }
                    context->CopyResource(sl.gameMv[eye].Get(), sharedMv[eye]);
                    context->CopyResource(sl.gameNr[eye].Get(), sharedNr[eye]);
                }
                sl.motionOk = ringOk;
            }
            sl.motionTried = sharedMotionTried;
            const std::uint64_t fval = copied ? state.decoupled.SignalGameAndFlush() : 0;
            if (copied && !fval) sl.copyOk = false;
            state.decoupled.PublishSlot(slotIdx, fval);
            automatic.pacer.game.Watch(fval);
            if (sl.copyOk) ++state.submitted; else ++state.skipped;
        } else {
            ++state.skipped;
        }
        step(4);
        gpuprof::Stamp(context, gpuprof::AfterSubmit);
        state.lastSubmitEnd = mark;
        ReportPeriodic(autoActive, autoMode);
        return;
    }
    ID3D11DeviceContext* xrCtx = (state.decoupled.active && !state.upscale) ? state.decoupled.xrContext.Get() : context;
    if (copied && state.decoupled.active && !state.upscale) {
        const std::uint64_t fval = state.decoupled.SignalGameAndFlush();
        if (fval && state.decoupled.xrCtx4 && state.decoupled.xrFence) {
            state.decoupled.xrCtx4->Wait(state.decoupled.xrFence.Get(), fval);
            for (unsigned eye = 0; eye < 2; ++eye) {
                xrCtx->CopyResource(state.images[eye][index[eye]].texture, state.decoupled.ring[0].xrTex[eye].Get());
            }
            if (sharedMotionOk) {
                for (unsigned eye = 0; eye < 2; ++eye) {
                    sharedMv[eye] = state.decoupled.OpenSharedOnXr(sharedMv[eye]);
                    sharedNr[eye] = state.decoupled.OpenSharedOnXr(sharedNr[eye]);
                    if (!sharedMv[eye] || !sharedNr[eye]) sharedMotionOk = false;
                }
            }
        } else {
            copied = false;
        }
    }
    // E066 Quality frame generation: period k shows S(N-1, N) with interpolated poses, period k+1 shows N (below).
    // E068 extrapolation: period k shows N, period k+1 shows S extrapolated to t = 1.5 (below).
    xrfg::Output fgOut;
    xrfg::Next fgNext=xrfg::Next::None;
    const bool fgFrame=copied && cls==0 && renderedOk[0] && renderedOk[1] && frame.shouldRender!=XR_FALSE;
    bool cadSingle=false;   // E081: this engine frame takes one display period (B of the pair)
    if (state.cad3 && !fgFrame) { state.cadPhase=0; state.heldValid=false; }
    if ((state.halfRate && fgFrame && xrfg::Wanted()) || (!state.halfRate && fgFrame)) {
        xrfg::Input in;
        in.eye[0]=state.images[0][index[0]].texture; in.eye[1]=state.images[1][index[1]].texture;
        if (state.upscale) { in.src[0]=dst[0]; in.src[1]=dst[1]; }   // E073
        in.format=state.format;
        for (unsigned eye=0;eye<2;++eye) { in.pose[eye]=renderedPose[eye]; in.fov[eye]=renderedFov[eye]; }
        in.displayTime=frame.predictedDisplayTime; in.period=frame.predictedDisplayPeriod;
        in.reset=recentredNow || state.noSceneStreak>0;
        in.gazeValid=state.gazeOk; std::memcpy(in.gaze,state.gaze,sizeof in.gaze);
        in.foveaMode=vrsettings::FoveationMode();
        {   // E071: game-world eye rotation for the snap-turn reset
            float wr[2][9]{}; bool wok[2]{};
            float wp[2][3]{};
            if (vrcam::RenderedWorldRotation(wr,wok,wp) && wok[0]) {
                in.haveWorldRot=true; std::memcpy(in.worldRot,wr[0],sizeof in.worldRot);
                in.haveWorldPos=true; std::memcpy(in.worldPos,wp[0],sizeof in.worldPos);   // E073
            }
            float clipNear{}, clipFar{};
            if (wok[0] && wok[1] && vrcam::RenderedClip(clipNear,clipFar)) {   // E074: camera motion vectors
                in.haveCams=true; std::memcpy(in.camRot,wr,sizeof in.camRot); std::memcpy(in.camPos,wp,sizeof in.camPos); in.camFar=clipFar;
            }
            if (sharedMotionTried) {   // E086: reuse eye_depth motion + depth already built for DLAA
                in.preBuiltTried=true;
                if (sharedMotionOk) {
                    in.preBuiltMotion[0]=sharedMv[0]; in.preBuiltMotion[1]=sharedMv[1];
                    in.preBuiltDepth[0]=sharedNr[0];  in.preBuiltDepth[1]=sharedNr[1];
                }
            }
        }
        if (autoActive && xrfg::Wanted()) (void)xrfg::Synthesize(xrCtx,in,fgOut);
        else if (state.halfRate && xrfg::Wanted()) fgNext=xrfg::Synthesize(xrCtx,in,fgOut);
        else if (state.cad3) {
            ID3D11Texture2D* cur[2]{in.eye[0],in.eye[1]};
            if (!state.held[0] || !state.held[1]) {
                Microsoft::WRL::ComPtr<ID3D11Device> dev; xrCtx->GetDevice(&dev);
                for (unsigned eye=0;eye<2;++eye) {
                    D3D11_TEXTURE2D_DESC d{}; cur[eye]->GetDesc(&d);
                    d.BindFlags=D3D11_BIND_SHADER_RESOURCE; d.MiscFlags=0; d.Usage=D3D11_USAGE_DEFAULT; d.CPUAccessFlags=0;
                    if (!dev || FAILED(dev->CreateTexture2D(&d,nullptr,&state.held[eye]))) { state.held[0].Reset(); state.held[1].Reset(); break; }
                }
            }
            const bool haveHeldTex=state.held[0] && state.held[1];
            if (state.cadPhase==1 && haveHeldTex) {
                for (unsigned eye=0;eye<2;++eye) { xrCtx->CopyResource(state.held[eye].Get(),cur[eye]); state.heldPose[eye]=renderedPose[eye]; state.heldFov[eye]=renderedFov[eye]; }
                state.heldValid=true;
                const xrfg::Next n=xrfg::Synthesize(xrCtx,in,fgOut,1);
                fgNext=n==xrfg::Next::Native?xrfg::Next::Native:xrfg::Next::None;
                ++state.cad3Shown[fgNext==xrfg::Next::Native?1:2];
                cadSingle=true; state.cadPhase=0;
            } else {
                xrfg::Synthesize(xrCtx,in,fgOut,2);
                fgOut=xrfg::Output{}; fgOut.eyeWritten=true;
                if (state.heldValid && haveHeldTex) {
                    for (unsigned eye=0;eye<2;++eye) { xrCtx->CopyResource(cur[eye],state.held[eye].Get()); fgOut.pose[eye]=state.heldPose[eye]; fgOut.fov[eye]=state.heldFov[eye]; }
                    fgOut.synthesized=true;
                    fgNext=xrfg::Next::Native;
                } else fgNext=xrfg::Next::None;
                state.heldValid=false; ++state.cad3Shown[0];
                state.cadPhase=haveHeldTex?1:0;
            }
        }
        else if (!state.upscale) xrfg::TruthStep(xrCtx,in);
        if (state.halfRate && !xrfg::Wanted()) xrfg::NoteRepeat();
    } else if (state.halfRate) xrfg::NoteRepeat();
    if (copied && state.upscale && !fgOut.eyeWritten) {
        // E073: no synthesis wrote the swapchain (Performance, Repeat, menus, cinema screen, txfg fallback before push).
        ID3D11Texture2D* sc[2]{state.images[0][index[0]].texture,state.images[1][index[1]].texture};
        const bool views=cls==0 && renderedOk[0] && renderedOk[1];
        if (!xrfg::Upscale(context,dst,sc,state.format,views?renderedPose:nullptr,views?renderedFov:nullptr,frame.predictedDisplayTime)) {
            copied=false;
            if (!state.upsFails++) Log("xr-screen: E073 upscale failed; frame not submitted\n");
        }
        fgNext=xrfg::Next::None; fgOut=xrfg::Output{};   // shown as a plain (upscaled) engine frame
    }
    for (unsigned eye=0;eye<2;++eye) if (acquired[eye] && waited[eye]) {
        XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        if (!Ok(state.ReleaseSwapchainImage(state.chains[eye],&release),"release image")) copied=false;
    }
    step(3);
    {   // B005: frames whose image is anamorphic for 16:9 (cutscene eye frustum, squeezed 2D draws); the render thread runs a frame or two behind
        const bool wideEyes=vrcam::CutsceneWideFrame(), wide2d=promptdraw::TakeWideFrame();
        if (wideEyes || wide2d) state.wideHold=6; else if (state.wideHold) --state.wideHold;
    }
    const bool wideScreen=(cls==1 || cls==2) && state.wideHold>0;
    std::array<XrCompositionLayerQuad,2> layers{};
    std::array<const XrCompositionLayerBaseHeader*,2> headers{};
    for (unsigned eye=0;eye<2;++eye) {
        auto& layer=layers[eye]; layer.type=XR_TYPE_COMPOSITION_LAYER_QUAD; layer.space=state.viewSpace;
        layer.eyeVisibility=eye?XR_EYE_VISIBILITY_RIGHT:XR_EYE_VISIBILITY_LEFT;
        layer.subImage.swapchain=state.chains[eye];
        layer.subImage.imageRect.extent={static_cast<int32_t>(state.width),static_cast<int32_t>(state.height)};
        layer.pose.orientation.w=1; layer.pose.position.z=-2;
        // E042: size from vr_settings (INI XrScreenFovDegrees, user file, VR panel); same clamp as screenFovDeg.
        layer.size.height=4.f*std::tan(static_cast<float>(vrsettings::ScreenFovDeg())*0.5f*3.14159265f/180.f);
        // B005: a cutscene rendered with the 16:9 frustum (anamorphic in the eye image) goes on a 16:9 screen.
        layer.size.width=wideScreen?layer.size.height*16.f/9.f:layer.size.height*state.width/state.height;
        headers[eye]=reinterpret_cast<const XrCompositionLayerBaseHeader*>(&layer);
    }
    // Phase 3: projection layer with the pose/FOV each eye was rendered with (vr_camera matched them).
    XrCompositionLayerProjection projectionLayer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    std::array<XrCompositionLayerProjectionView,2> views{{{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW},{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}}};
    const XrCompositionLayerBaseHeader* projectionHeader=nullptr;
    if (state.projection) {
        const XrPosef* pose=renderedPose; const XrFovf* fov=renderedFov; const bool* ok=renderedOk;
        if (copied && ok[0] && ok[1]) {
            for (unsigned eye=0;eye<2;++eye) {
                const bool synthFirst=fgNext==xrfg::Next::Native;
                views[eye].pose=synthFirst?fgOut.pose[eye]:pose[eye]; views[eye].fov=synthFirst?fgOut.fov[eye]:fov[eye];
                views[eye].subImage.swapchain=state.chains[eye];
                views[eye].subImage.imageRect.extent={static_cast<int32_t>(state.width),static_cast<int32_t>(state.height)};
            }
            projectionLayer.space=state.localSpace; projectionLayer.viewCount=2; projectionLayer.views=views.data();
            projectionHeader=reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projectionLayer);
            ++state.projected;
            projectedTotal.fetch_add(1, std::memory_order_relaxed);
        } else if (copied) ++state.fallback;
    }
    // Cinema screen anchored in the world: placed 2 m in front of the head (yaw only) when it first
    // appears and again whenever it reappears after at least half a second of tracked VR frames.
    if (projectionHeader) ++state.projectedStreak;
    else if (copied && state.anchorScreen) {
        if (!state.anchored || state.projectedStreak>45) {
            XrView v[2]{{XR_TYPE_VIEW},{XR_TYPE_VIEW}};
            if (LocateAhead(0,v)) {
                const XrQuaternionf q=v[0].pose.orientation;
                // forward = q * (0,0,-1)
                const float fx=-(2.f*(q.x*q.z+q.w*q.y)), fz=-(1.f-2.f*(q.x*q.x+q.y*q.y));
                const float len=std::sqrt(fx*fx+fz*fz);
                if (len>1e-3f) {
                    const float yaw=std::atan2(-fx/len,-fz/len);
                    state.anchor.orientation={0.f,std::sin(yaw*0.5f),0.f,std::cos(yaw*0.5f)};
                    state.anchor.position={(v[0].pose.position.x+v[1].pose.position.x)*0.5f+fx/len*2.f,
                                           (v[0].pose.position.y+v[1].pose.position.y)*0.5f,
                                           (v[0].pose.position.z+v[1].pose.position.z)*0.5f+fz/len*2.f};
                    state.anchored=true;
                    Log("xr-screen: cinema screen anchored at yaw %.1f deg\n",yaw*57.2958f);
                }
            }
        }
        state.projectedStreak=0;
        if (state.anchored) for (auto& layer:layers) { layer.space=state.localSpace; layer.pose=state.anchor; }
    }
    XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO}; end.displayTime=frame.predictedDisplayTime;
    end.environmentBlendMode=XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    end.layerCount=copied?2u:0u; end.layers=copied?headers.data():nullptr;
    if (projectionHeader) { end.layerCount=1; end.layers=&projectionHeader; }
    // E031: laser ray/dot and the VR panel only while the anchored cinema screen is shown (no projection layer).
    std::array<XrCompositionLayerQuad,3> extra{};
    std::array<const XrCompositionLayerBaseHeader*,8> all{};
    if (xrlaser::Enabled()) {
        const bool screenShown=copied && !projectionHeader && state.anchored;
        const int room=static_cast<int>(state.maxLayers>end.layerCount?state.maxLayers-end.layerCount:0);
        const int n=xrlaser::Frame(xrCtx,state.localSpace,frame.predictedDisplayTime,screenShown,state.anchor,
                                   layers[0].size.width,layers[0].size.height,extra.data(),room<3?room:3);
        if (n>0) {
            for (uint32_t i=0;i<end.layerCount;++i) all[i]=end.layers[i];
            for (int i=0;i<n;++i) all[end.layerCount+i]=reinterpret_cast<const XrCompositionLayerBaseHeader*>(&extra[i]);
            end.layerCount+=static_cast<uint32_t>(n); end.layers=all.data();
        }
    }
    // E044: comfort vignette (head-locked, tracked gameplay frames only), under the icon.
    XrCompositionLayerQuad vignetteLayer{XR_TYPE_COMPOSITION_LAYER_QUAD};
    if (end.layerCount<state.maxLayers && end.layerCount<all.size() &&
        xrvignette::Frame(xrCtx,state.viewSpace,projectionHeader!=nullptr,&vignetteLayer)) {
        if (end.layers!=all.data()) { for (uint32_t i=0;i<end.layerCount;++i) all[i]=end.layers[i]; end.layers=all.data(); }
        all[end.layerCount++]=reinterpret_cast<const XrCompositionLayerBaseHeader*>(&vignetteLayer);
    }
    // E069: the game's text (subtitles) as one head-locked quad, under the icon.
    XrCompositionLayerQuad hudLayer{XR_TYPE_COMPOSITION_LAYER_QUAD};
    if (xrhud::Ready() && end.layerCount<state.maxLayers && end.layerCount<all.size() &&
        xrhud::Frame(xrCtx,state.viewSpace,projectionHeader!=nullptr,&hudLayer)) {
        if (end.layers!=all.data()) { for (uint32_t i=0;i<end.layerCount;++i) all[i]=end.layers[i]; end.layers=all.data(); }
        all[end.layerCount++]=reinterpret_cast<const XrCompositionLayerBaseHeader*>(&hudLayer);
    }
    // E034: own interaction icon, head-locked, only in tracked gameplay frames.
    XrCompositionLayerQuad iconLayer{XR_TYPE_COMPOSITION_LAYER_QUAD};
    if (xricon::Enabled() && end.layerCount<state.maxLayers && end.layerCount<all.size() &&
        xricon::Frame(xrCtx,state.viewSpace,projectionHeader!=nullptr,&iconLayer)) {
        if (end.layers!=all.data()) { for (uint32_t i=0;i<end.layerCount;++i) all[i]=end.layers[i]; end.layers=all.data(); }
        all[end.layerCount++]=reinterpret_cast<const XrCompositionLayerBaseHeader*>(&iconLayer);
    }
    if (xrCtx != context && copied) xrCtx->Flush();
    const bool endOk=Ok(state.EndFrame(state.session,&end),"end frame");
    if (autoActive) {
        automatic.layers={};
        if (endOk && copied) {
            automatic.layers.valid=true;
            automatic.layers.projection=projectionHeader!=nullptr;
            if (automatic.layers.projection) automatic.native.fetch_add(1,std::memory_order_relaxed);
            automatic.layers.space=projectionLayer.space;
            automatic.layers.views=views;
            automatic.layers.nativeViews=views;
            for (uint32_t i=0; i<end.layerCount && automatic.layers.quadCount<automatic.layers.quads.size(); ++i) {
                const auto* layer=end.layers[i];
                if (layer->type==XR_TYPE_COMPOSITION_LAYER_QUAD)
                    automatic.layers.quads[automatic.layers.quadCount++]=*reinterpret_cast<const XrCompositionLayerQuad*>(layer);
            }
            if (!projectionHeader) xrfg::NoteRepeat();
        } else xrfg::NoteRepeat();
        automatic.waits.SetGapAllowed(endOk && copied && projectionHeader!=nullptr);
    }
    if (endOk && copied) ++state.submitted; else ++state.skipped;
    if (endOk && copied && projectionHeader && fgNext!=xrfg::Next::Native && entryTime && frame.predictedDisplayTime>entryTime) {   // E066 latency (new image now)
        const double ms=(frame.predictedDisplayTime-entryTime)/1e6; state.latSum+=ms; ++state.latN; if (ms>state.latMax) state.latMax=ms;
    }
    if (endOk && copied && projectionHeader) {   // E060: display periods between new images (gameplay frames)
        const XrTime p=frame.predictedDisplayPeriod;
        if (state.lastNewDisplay && p>0 && frame.predictedDisplayTime-state.lastNewDisplay<p*30) {
            const long long gap=(frame.predictedDisplayTime-state.lastNewDisplay+p/2)/p;
            ++state.gapHist[gap<=1?0:gap==2?1:gap==3?2:3];
        }
        state.lastNewDisplay=frame.predictedDisplayTime;
        LARGE_INTEGER nowWall{}; QueryPerformanceCounter(&nowWall);
        if (state.lastNewWall.QuadPart) {
            const double ms=(nowWall.QuadPart-state.lastNewWall.QuadPart)*1000.0/frequency.QuadPart;
            if (ms<1000.0) ++state.wallHist[ms<16.7?0:ms<27.8?1:ms<38.9?2:3];
            if (ms<200.0) { state.paceWallMs+=ms; ++state.paceN; if (frame.predictedDisplayPeriod>0) state.pacePeriodMs=frame.predictedDisplayPeriod/1e6; }   // E080
            if (ms<1000.0) {   // late: 1.5 display periods (2.5 in Quality)
                const double periodMs=frame.predictedDisplayPeriod>0?frame.predictedDisplayPeriod/1e6:11.1;
                qualityNew.fetch_add(1,std::memory_order_relaxed); if (ms>=periodMs*(state.halfRate?2.5:1.5)) qualityLate.fetch_add(1,std::memory_order_relaxed); }
        }
        state.lastNewWall=nowWall;
    }
    if ((state.halfRate || (state.cad3 && fgFrame && !cadSingle)) && endOk && copied && projectionHeader) {   // gameplay only: menus/cinema screen stay at full rate
        // E060 Quality: the same layers (poses unchanged, swapchain images not re-acquired = the images just released)
        // once more for the next display period. SteamVR reprojects them to the head pose of that period; the game's
        // next frame starts after this wait, so its new images land two periods after these. Not AFR: both eyes
        // still come from one engine frame.
        XrFrameWaitInfo wait2{XR_TYPE_FRAME_WAIT_INFO}; XrFrameState frame2{XR_TYPE_FRAME_STATE};
        XrFrameBeginInfo begin2{XR_TYPE_FRAME_BEGIN_INFO};
        if (Ok(state.WaitFrame(state.session,&wait2,&frame2),"wait frame (repeat)") && Ok(state.BeginFrame(state.session,&begin2),"begin frame (repeat)")) {
            state.period.store(frame2.predictedDisplayPeriod);
            state.lastDisplay.store(frame2.predictedDisplayTime);
            end.displayTime=frame2.predictedDisplayTime;
            if (fgNext!=xrfg::Next::None) {
                // E066: period k showed the synthesized frame; now N itself, with the poses it was rendered with.
                // E068: period k showed N; now the extrapolated S (or N again on a txfg fallback).
                const bool native=fgNext==xrfg::Next::Native;
                if (native) ++state.fgShown;
                std::array<uint32_t,2> index2{}; std::array<bool,2> got{};
                bool ok2=true;
                for (unsigned eye=0;eye<2 && ok2;++eye) {
                    XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
                    got[eye]=ok2=Ok(state.AcquireSwapchainImage(state.chains[eye],&acquire,&index2[eye]),"acquire image (native)");
                    if (!ok2) break;
                    XrSwapchainImageWaitInfo imageWait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO}; imageWait.timeout=XR_INFINITE_DURATION;
                    ok2=Ok(state.WaitSwapchainImage(state.chains[eye],&imageWait),"wait image (native)");
                    if (!ok2) { got[eye]=false; XrSwapchainImageReleaseInfo rel{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO}; state.ReleaseSwapchainImage(state.chains[eye],&rel); }
                }
                ID3D11Texture2D* nativeImg[2]{ok2?state.images[0][index2[0]].texture:nullptr,ok2?state.images[1][index2[1]].texture:nullptr};
                xrfg::Output ext;
                ok2=ok2 && (native?xrfg::CopyNative(xrCtx,nativeImg):xrfg::SynthesizeNext(xrCtx,nativeImg,ext,frame2.predictedDisplayTime));
                for (unsigned eye=0;eye<2;++eye) if (got[eye]) { XrSwapchainImageReleaseInfo rel{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO}; if (!Ok(state.ReleaseSwapchainImage(state.chains[eye],&rel),"release image (native)")) ok2=false; }
                if (ok2) for (unsigned eye=0;eye<2;++eye) {
                    views[eye].pose=ext.synthesized?ext.pose[eye]:renderedPose[eye]; views[eye].fov=ext.synthesized?ext.fov[eye]:renderedFov[eye];
                }
                else ++state.fgNativeFails;   // interp: the synthesized frame stays for this period (no stale N-1)
                if (ok2 && ext.synthesized) ++state.fgExtrapShown;
                if (ok2 && native && entryTime && frame2.predictedDisplayTime>entryTime) {
                    const double ms=(frame2.predictedDisplayTime-entryTime)/1e6; state.latSum+=ms; ++state.latN; if (ms>state.latMax) state.latMax=ms;
                }
            }
            if (xrCtx != context) xrCtx->Flush();
            if (Ok(state.EndFrame(state.session,&end),"end frame (repeat)")) ++state.repeats; else ++state.repeatFails;
        } else ++state.repeatFails;
    }
    step(4);
    gpuprof::Stamp(context,gpuprof::AfterSubmit);
    state.lastSubmitEnd=mark;
    ReportPeriodic(autoActive, autoMode);
}
}
bool LocateAhead(int frames, XrView out[2])
{
    // Main thread. xrLocateViews needs no external synchronisation with the frame calls.
    const XrTime base=state.lastDisplay.load(), step=state.period.load();
    if (!state.running || !base || !state.localSpace || !state.LocateViews || state.failed) return false;
    XrViewLocateInfo info{XR_TYPE_VIEW_LOCATE_INFO};
    info.viewConfigurationType=XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    info.displayTime=base+step*(frames<0?0:frames>4?4:frames);
    info.space=state.localSpace;
    XrViewState viewState{XR_TYPE_VIEW_STATE};
    XrView views[2]{{XR_TYPE_VIEW},{XR_TYPE_VIEW}};
    uint32_t count{};
    if (XR_FAILED(state.LocateViews(state.session,&info,&viewState,2,&count,views)) || count!=2) return false;
    if (!(viewState.viewStateFlags&XR_VIEW_STATE_ORIENTATION_VALID_BIT)) return false;
    out[0]=views[0]; out[1]=views[1];
    return true;
}
bool AheadTime(int frames, XrSpace* local, XrTime* time)
{
    // VrAimMode (vr_aim.cpp): LOCAL space and the display time LocateAhead uses, for the right-controller aim.
    const XrTime base=state.lastDisplay.load(), step=state.period.load();
    if (!state.running || !base || !state.localSpace || state.failed) return false;
    *local=state.localSpace;
    *time=base+step*(frames<0?0:frames>4?4:frames);
    return true;
}
bool EyeImageSize(unsigned& width, unsigned& height)
{
    width=eyeImageW.load(std::memory_order_relaxed); height=eyeImageH.load(std::memory_order_relaxed);
    return width && height;
}
bool RecommendedEyeSize(unsigned& width, unsigned& height)
{
    width=recommendedW.load(); height=recommendedH.load();
    return width && height;
}
void EnableProjection(bool on) { state.projection=on; }
void EnablePad(bool on) { state.pad=on; }
void RequestCapture() { captureNow=true; }
namespace { struct LeftSave { bool on{true}; int mode{1}; int lastEye{-1}; ComPtr<ID3D11Texture2D> src, copy, rsrc; bool fresh{}, rSeen{}, restored{}; unsigned diag{}; unsigned long long presents{}; std::string trace; unsigned long long saved{}, used{}, failed{}, restores{}; } leftSave; }
void OnEyeStart(int eye) {
    const int prev=leftSave.lastEye; leftSave.lastEye=eye;
    if (!leftSave.on || eye!=1 || prev!=0 || !leftSave.src) return;
    ComPtr<ID3D11Device> dev; leftSave.src->GetDevice(&dev); if (!dev) return;
    D3D11_TEXTURE2D_DESC d{}; leftSave.src->GetDesc(&d);
    if (leftSave.copy) { D3D11_TEXTURE2D_DESC c{}; leftSave.copy->GetDesc(&c); if (c.Width!=d.Width||c.Height!=d.Height||c.Format!=d.Format) leftSave.copy.Reset(); }
    if (!leftSave.copy) { D3D11_TEXTURE2D_DESC n=d; n.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET; n.Usage=D3D11_USAGE_DEFAULT; n.CPUAccessFlags=0; n.MiscFlags=0;
        if (FAILED(dev->CreateTexture2D(&n,nullptr,&leftSave.copy))) { ++leftSave.failed; leftSave.copy.Reset(); return; } }
    ComPtr<ID3D11DeviceContext> ctx; dev->GetImmediateContext(&ctx);
    ctx->CopyResource(leftSave.copy.Get(),leftSave.src.Get()); leftSave.fresh=true; leftSave.rSeen=false; leftSave.restored=false; ++leftSave.saved;
}
// E087b: the chapter title (UI) is drawn into both engine eye textures after both scenes. Once the right eye's texture was
// bound after the right eye started, the next bind of the left texture is the UI: put the saved scene back first.
void OnTargets(ID3D11DeviceContext* context, unsigned count, ID3D11RenderTargetView* const* views) {
    if (leftSave.mode!=2 || !leftSave.fresh || !views || !leftSave.src) return;
    for (unsigned i=0;i<count && i<D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT;++i) {
        if (!views[i]) continue;
        ComPtr<ID3D11Resource> r; views[i]->GetResource(&r);
        const bool isL=r.Get()==static_cast<ID3D11Resource*>(leftSave.src.Get()), isR=leftSave.rsrc && r.Get()==static_cast<ID3D11Resource*>(leftSave.rsrc.Get());
        if (!isL && !isR) continue;
        const bool traceFrame=leftSave.presents<200 || (leftSave.presents%450)==0;
        if (traceFrame && leftSave.trace.size()<200) leftSave.trace+=isL?(leftSave.restored?" L*":(leftSave.rSeen?" L1":" L0")):" R";
        if (leftSave.restored) continue;
        if (isR) { leftSave.rSeen=true; continue; }
        if (leftSave.rSeen) { context->CopyResource(leftSave.src.Get(),leftSave.copy.Get()); leftSave.restored=true; ++leftSave.restores; }
    }
}
void Enable(const std::filesystem::path& log) {
    state.log=log; state.enabled=true;
    const auto ini=log.parent_path()/L"RaptureVR.ini";
    const UINT seconds=GetPrivateProfileIntW(L"RaptureVR",L"XrCaptureEverySeconds",0,ini.c_str());
    state.captureMs=seconds?1000u*(seconds<5?5:seconds>60?60:seconds):0;
    state.captureAsync=GetPrivateProfileIntW(L"RaptureVR",L"XrCaptureAsync",0,ini.c_str())!=0;
    // E087: 1 = submit the saved copy (L4-confirmed, default); 2 = put it back into the engine texture before the UI / at
    // Present (title in both eyes, mirror fixed; L2 only, black left eye at L4 with the decoupled presenter); 0 = off.
    leftSave.mode=static_cast<int>(GetPrivateProfileIntW(L"RaptureVR",L"XrSaveLeftEye",1,ini.c_str())); if (leftSave.mode<0||leftSave.mode>2) leftSave.mode=1;
    leftSave.on=leftSave.mode!=0;
    Log("xr-screen: E087 left-eye save at right-eye start mode %d\n",leftSave.mode);
    {   const UINT most=GetPrivateProfileIntW(L"RaptureVR",L"XrCaptureMax",12,ini.c_str()); state.captureMax=most<1?1:most>1000?1000:most; }
    state.lastCapture=GetTickCount();
    const UINT fov=GetPrivateProfileIntW(L"RaptureVR",L"XrScreenFovDegrees",52,ini.c_str());
    state.screenFovDeg=static_cast<float>(fov<20?20:fov>90?90:fov);
    state.anchorScreen=GetPrivateProfileIntW(L"RaptureVR",L"XrScreenAnchored",0,ini.c_str())!=0;
    state.relearn=GetPrivateProfileIntW(L"RaptureVR",L"XrFollowCompositor",0,ini.c_str())!=0;
    state.flatMono=GetPrivateProfileIntW(L"RaptureVR",L"XrScreenFlatMono",0,ini.c_str())!=0;
    state.mirrorLeft=GetPrivateProfileIntW(L"RaptureVR",L"XrMirrorLeftEye",0,ini.c_str())!=0;
    state.copyBeforeAa=GetPrivateProfileIntW(L"RaptureVR",L"XrCopyBeforeAa",0,ini.c_str())!=0;
    {   // E063: FXAA thresholds and the temporal pass (VrAntiAliasing=2), per mille / percent in the INI.
        const UINT rel=GetPrivateProfileIntW(L"RaptureVR",L"EyeFxaaThreshold",125,ini.c_str());
        const UINT absMin=GetPrivateProfileIntW(L"RaptureVR",L"EyeFxaaThresholdMin",31,ini.c_str());
        eyeaa::ConfigureFxaa(static_cast<float>(rel)/1000.f,static_cast<float>(absMin)/1000.f);
        eyeaa::TemporalOptions t;
        const UINT alpha=GetPrivateProfileIntW(L"RaptureVR",L"EyeTaaAlpha",12,ini.c_str());
        const UINT gamma=GetPrivateProfileIntW(L"RaptureVR",L"EyeTaaClip",125,ini.c_str());
        t.alpha=static_cast<float>(alpha<2?2:alpha>100?100:alpha)/100.f;
        t.gamma=static_cast<float>(gamma<25?25:gamma>400?400:gamma)/100.f;
        t.fxaa=GetPrivateProfileIntW(L"RaptureVR",L"EyeTaaFxaa",1,ini.c_str())!=0;
        const UINT sharpen=GetPrivateProfileIntW(L"RaptureVR",L"EyeTaaSharpen",0,ini.c_str());
        t.sharpen=static_cast<float>(sharpen>200?200:sharpen)/100.f;
        const UINT moveAlpha=GetPrivateProfileIntW(L"RaptureVR",L"EyeTaaMoveAlpha",40,ini.c_str());
        const UINT moveClip=GetPrivateProfileIntW(L"RaptureVR",L"EyeTaaMoveClip",75,ini.c_str());
        const UINT moveMm=GetPrivateProfileIntW(L"RaptureVR",L"EyeTaaMoveMm",40,ini.c_str());
        t.moveAlpha=static_cast<float>(moveAlpha>100?100:moveAlpha)/100.f;
        t.moveGamma=static_cast<float>(moveClip<25?25:moveClip>400?400:moveClip)/100.f;
        t.moveMetres=static_cast<float>(moveMm)/1000.f;
        t.catmull=GetPrivateProfileIntW(L"RaptureVR",L"EyeTaaCatmull",1,ini.c_str())!=0;
        const UINT turnAlpha=GetPrivateProfileIntW(L"RaptureVR",L"EyeTaaTurnAlpha",50,ini.c_str());   // B002
        const UINT turnDeg=GetPrivateProfileIntW(L"RaptureVR",L"EyeTaaTurnDeg100",100,ini.c_str());
        t.turnAlpha=static_cast<float>(turnAlpha>100?100:turnAlpha)/100.f; t.turnDegrees=static_cast<float>(turnDeg)/100.f;
        eyeaa::ConfigureTemporal(t);
    }
    state.skipDesk=GetPrivateProfileIntW(L"RaptureVR",L"XrSkipDesktopCompositor",0,ini.c_str())!=0;
    // E057 lab: XrRuntimeJson=<absolute manifest path> selects another OpenXR runtime for this process
    // only (the simulated PSVR2 runtime tools/xrsim), by setting XR_RUNTIME_JSON before the loader is used.
    // A Steam start cannot carry an environment variable; empty (default) = the system's active runtime.
    {
        wchar_t runtime[MAX_PATH]{};
        GetPrivateProfileStringW(L"RaptureVR",L"XrRuntimeJson",L"",runtime,MAX_PATH,ini.c_str());
        if (runtime[0]) {
            const bool exists=GetFileAttributesW(runtime)!=INVALID_FILE_ATTRIBUTES;
            if (exists) SetEnvironmentVariableW(L"XR_RUNTIME_JSON",runtime);
            Log("xr-screen: XrRuntimeJson %ls %s\n",runtime,exists?"set for this process":"missing - system runtime kept");
        }
    }
}
void Present(IDXGISwapChain* chain)
{
    static thread_local bool inside{};
    if (inside) return;
    struct Guard { bool& value; Guard(bool& v):value(v){value=true;} ~Guard(){value=false;} } guard(inside);
    if (!state.enabled) return;
    if (state.failed) { if (state.instance) Cleanup(); return; }
    if (state.thread && state.thread!=GetCurrentThreadId()) { state.failed=true; return; }
    ComPtr<ID3D11Device> device;
    if (FAILED(chain->GetDevice(IID_PPV_ARGS(&device)))) return;
    if (!state.windowSent && state.instance) {
        DXGI_SWAP_CHAIN_DESC chainDesc{};
        if (SUCCEEDED(chain->GetDesc(&chainDesc)) && chainDesc.OutputWindow) { xrlaser::SetWindow(chainDesc.OutputWindow); state.windowSent=true; }
    }
    ComPtr<ID3D11DeviceContext> context; device->GetImmediateContext(&context);
    // E057 profile: Present entered; the frame closes on every return path below.
    gpuprof::Stamp(context.Get(),gpuprof::PresentEntry);
    struct ProfEnd { ID3D11DeviceContext* c; ~ProfEnd() { gpuprof::Stamp(c,gpuprof::AfterMirror); gpuprof::FrameEnd(c); } } profEnd{context.Get()};
    ComPtr<ID3D11PixelShader> shader; context->PSGetShader(&shader,nullptr,nullptr);
    bool foreign=state.compositor && shader.Get()!=state.compositor.Get();
    for (const auto& known:state.alsoCompositor) if (foreign && known && known.Get()==shader.Get()) foreign=false;
    auto empty=[&](int why) {
        ++state.emptyWhy[why];
        if (state.instance) Submit(context.Get(),{nullptr,nullptr});
    };
    if (!foreign) state.foreignStreak=0;
    ComPtr<ID3D11Texture2D> back;
    ComPtr<ID3D11RenderTargetView> output;
    context->OMGetRenderTargets(1,&output,nullptr);
    ComPtr<ID3D11Resource> outputResource;
    if (output) output->GetResource(&outputResource);
    if (FAILED(chain->GetBuffer(0,IID_PPV_ARGS(&back)))) { empty(1); return; }
    const bool offBack=outputResource.Get()!=back.Get();
    if (offBack) {
        // E038 (gfxopt1): after r_AntialiasingMode is switched on once, the last draw before Present (still the
        // compositor reading both eye textures) writes another target, also after AA goes back to 0. The eye
        // inputs are what XR needs; the output target only served to recognise the final composition.
        const void* key=outputResource.Get();
        bool known=false; size_t slot=state.offBackLogged.size();
        for (size_t i=0;i<state.offBackLogged.size();++i) {
            if (state.offBackLogged[i]==key) known=true;
            if (!state.offBackLogged[i] && slot==state.offBackLogged.size()) slot=i;
        }
        if (!known && slot<state.offBackLogged.size()) {
            state.offBackLogged[slot]=key;
            D3D11_TEXTURE2D_DESC od{}; ComPtr<ID3D11Texture2D> ot;
            if (outputResource && SUCCEEDED(outputResource.As(&ot))) ot->GetDesc(&od);
            Log("xr-screen: last draw writes %p (not the back buffer %p) %ux%u fmt=%d bind=0x%x; pixel shader %p %s tick=%llu\n",
                key,static_cast<void*>(back.Get()),od.Width,od.Height,static_cast<int>(od.Format),od.BindFlags,
                static_cast<void*>(shader.Get()),foreign?"OTHER than the compositor":"= compositor",GetTickCount64());
        }
        // E082 (owner's L4 log): after a second anti-aliasing change in the game's options the last draw was another shader
        // into that target and every frame was dropped here (black headset). A foreign shader now goes on to the eye-input
        // checks and the 30-frame relearn below, like one that writes the back buffer.
        if (!state.relearn || !state.compositor || !outputResource) { empty(1); return; }
    }
    ID3D11ShaderResourceView* raw[2]{}; context->PSGetShaderResources(0,2,raw);
    std::array<ComPtr<ID3D11ShaderResourceView>,2> inputs;
    inputs[0].Attach(raw[0]); inputs[1].Attach(raw[1]);
    std::array<ComPtr<ID3D11Texture2D>,2> eyes;
    D3D11_TEXTURE2D_DESC desc[2]{}, backDesc{}; back->GetDesc(&backDesc);
    for (unsigned eye=0;eye<2;++eye) {
        ComPtr<ID3D11Resource> resource; if (inputs[eye]) inputs[eye]->GetResource(&resource);
        if (!resource || FAILED(resource.As(&eyes[eye]))) { empty(2); return; }
        eyes[eye]->GetDesc(&desc[eye]);
        if (desc[eye].Format!=DXGI_FORMAT_R8G8B8A8_UNORM || desc[eye].ArraySize!=1 || desc[eye].MipLevels!=1 ||
            desc[eye].SampleDesc.Count!=1 || desc[eye].Width!=backDesc.Width || desc[eye].Height!=backDesc.Height) { empty(3); return; }
    }
    if (eyes[0].Get()==eyes[1].Get() || eyes[0].Get()==back.Get() || eyes[1].Get()==back.Get() ||
        eyes[0].Get()==outputResource.Get() || eyes[1].Get()==outputResource.Get()) { empty(4); return; }
    if (offBack) ++state.offBackAccepted;
    if (foreign) {
        // E038: a graphics-option change (r_AntialiasingMode, sys_spec_*) leaves another final pixel shader drawing the
        // two eye textures into the back buffer; the learned pointer no longer matches and every frame went black.
        const auto* current=shader.Get();
        bool known=false; size_t slot=state.foreignLogged.size();
        for (size_t i=0;i<state.foreignLogged.size();++i) {
            if (state.foreignLogged[i]==current) known=true;
            if (!state.foreignLogged[i] && slot==state.foreignLogged.size()) slot=i;
        }
        if (!known && slot<state.foreignLogged.size()) {
            state.foreignLogged[slot]=shader.Get();
            Log("xr-screen: other last pixel shader %p with eye-like inputs %p / %p %ux%u (learned %p) tick=%llu\n",
                static_cast<void*>(shader.Get()),static_cast<void*>(eyes[0].Get()),static_cast<void*>(eyes[1].Get()),
                desc[0].Width,desc[0].Height,static_cast<void*>(state.compositor.Get()),GetTickCount64());
        }
        state.foreignStreak=state.foreignShader==current?state.foreignStreak+1:1; state.foreignShader=shader.Get();
        if (!state.relearn || state.foreignStreak<30) { empty(0); return; }
        Log("xr-screen: final compositor also %p (first %p) after %u frames tick=%llu\n",static_cast<void*>(shader.Get()),
            static_cast<void*>(state.compositor.Get()),state.foreignStreak,GetTickCount64());
        state.alsoCompositor[state.relearned++%state.alsoCompositor.size()]=shader; state.foreignStreak=0;
    }
    if (!state.compositor) { state.compositor=shader; Log("xr-screen: learned final compositor=%p; candidate native eye inputs slot0/1\n",static_cast<void*>(shader.Get())); }
    // E073 upscaler: the engine renders at the start render size; the swapchain is the eye (output) size.
    UINT outW=desc[0].Width, outH=desc[0].Height;
    bool upscaleNow=false;
    {
        int ow, oh, rw, rh, pct;
        if (gamecfg::UpscaleStart(ow,oh,rw,rh,pct) && xrfg::UpscaleActive() && static_cast<int>(desc[0].Width)==rw && static_cast<int>(desc[0].Height)==rh) {
            outW=static_cast<UINT>(ow); outH=static_cast<UINT>(oh); upscaleNow=true;
        }
    }
    if (!state.instance && !Start(device.Get(),outW,outH)) return;
    if (state.device.Get()!=device.Get()) {
        Log("xr-screen: device changed; diagnostic stopped, restart required\n"); state.failed=true; Cleanup(); return;
    }
    if ((state.width!=outW || state.height!=outH) && !Resize(outW,outH)) { Cleanup(); return; }
    state.upscale=upscaleNow && EnsureUpscaleImages(desc[0].Width,desc[0].Height);
    if (upscaleNow && !state.upscale && !state.upsFails++) Log("xr-screen: E073 upscaler images not created; frames skipped\n");
    eyeImageW.store(outW,std::memory_order_relaxed); eyeImageH.store(outH,std::memory_order_relaxed);   // E059 (E073: the eye/output size)
    // E087c (L2 e87c-lizzie): frames without UI never bind the left texture again, so the saved scene goes back into the
    // engine texture here, before Submit and the desktop mirror (which reads eyes[0]).
    if (leftSave.mode==2 && leftSave.fresh && !leftSave.restored && leftSave.src.Get()==eyes[0].Get() && leftSave.copy) { context->CopyResource(eyes[0].Get(),leftSave.copy.Get()); leftSave.restored=true; ++leftSave.used; }
    if (state.captureAsync) {
        // E059: periodic same-frame eye pairs without a stall, gameplay (projection) frames only; no start-up/class captures.
        gfx::PollStereoCapture(context.Get());
        if (state.frameClass==0 && state.captures<state.captureMax && GetTickCount()-state.lastCapture>=state.captureMs &&
            gfx::CaptureStereoPairAsync(context.Get(),eyes[0].Get(),eyes[1].Get())) {
            state.lastCapture=GetTickCount(); ++state.captures;
            Log("xr-screen: async eye pair %u/%u started tick=%llu %ux%u\n",state.captures,state.captureMax,GetTickCount64(),desc[0].Width,desc[0].Height);
        }
    } else if (state.captureMs && state.captures<state.captureMax && GetTickCount()-state.lastCapture>=state.captureMs) {
        state.lastCapture=GetTickCount(); ++state.captures;
        gfx::CaptureStereoPair(context.Get(),eyes[0].Get(),eyes[1].Get(),back.Get());
    } else if (state.captureMs && state.requestedCaptures<24 && captureNow.exchange(false)) {
        ++state.requestedCaptures;
        Log("xr-screen: requested eye capture %u\n",state.requestedCaptures);
        gfx::CaptureStereoPair(context.Get(),eyes[0].Get(),eyes[1].Get(),back.Get());
    } else if (state.captureMs) {
        // E041 diagnostic: the start-up images (every 3 s for 24 s) and each change of frame class (at once and 1.5 s later).
        const DWORD now=GetTickCount();
        if (!state.firstPresent) state.firstPresent=now;
        bool due=false; const char* why="";
        if (state.startupCaptures<8 && now-state.firstPresent>=3000u*(state.startupCaptures+1)) { ++state.startupCaptures; due=true; why="start-up"; }
        for (auto& t:state.extraDue) if (!due && t && static_cast<LONG>(now-t)>=0) { t=0; due=true; why="frame class change"; }
        if (due && state.extraCaptures<40) {
            ++state.extraCaptures;
            Log("xr-screen: eye capture (%s) class=%d cutscene=%d\n",why,state.frameClass,vrcam::CutsceneActive()?1:0);
            gfx::CaptureStereoPair(context.Get(),eyes[0].Get(),eyes[1].Get(),back.Get());
        }
    }
    // E087: submit the left eye as it was when the right eye started (a later pass may reuse the engine's texture).
    ID3D11Texture2D* leftEye=eyes[0].Get();
    if (leftSave.mode==1 && leftSave.fresh && leftSave.src.Get()==eyes[0].Get() && leftSave.copy) { leftEye=leftSave.copy.Get(); ++leftSave.used; }
    if (leftSave.presents<200 || (leftSave.presents%450)==0)
        Log("xr-screen: E087 frame %llu binds[%s ] saved=%d restored=%d submit=%s srcSame=%d tick=%llu\n",leftSave.presents,leftSave.trace.c_str(),
            leftSave.fresh?1:0,leftSave.restored?1:0,leftEye==eyes[0].Get()?"engine":"copy",leftSave.src.Get()==eyes[0].Get()?1:0,GetTickCount64());
    ++leftSave.presents; leftSave.trace.clear();
    leftSave.fresh=false; leftSave.restored=false; leftSave.src=eyes[0]; leftSave.rsrc=eyes[1];
    if ((leftSave.presents%5400)==0) Log("xr-screen: E087 left-eye save saved=%llu restoredBeforeUi=%llu restoredAtPresent=%llu failed=%llu\n",leftSave.saved,leftSave.restores,leftSave.used,leftSave.failed);
    Submit(context.Get(),{leftEye,eyes[1].Get()});
    // E056 (HANDOFF item 5): the desktop window gets a 1:1 copy of the left eye over the engine's side-by-side frame.
    // The back buffer has the eye's size (r_Width/r_Height = eye size), so the copy fills the window with square pixels.
    if (state.mirrorLeft && !state.mirrorRefused) {
        auto family=[](DXGI_FORMAT f) {
            return f==DXGI_FORMAT_R8G8B8A8_UNORM || f==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || f==DXGI_FORMAT_R8G8B8A8_TYPELESS;
        };
        if (family(backDesc.Format) && backDesc.SampleDesc.Count==1 && backDesc.ArraySize==1) {
            // The window is as large as the eye (2672x2728 at SteamVR 100 %), usually larger than the monitor: the part of
            // the client area that lies on the monitor shows the whole left eye, scaled with its proportions kept.
            static ULONGLONG lastRect{};
            static RECT visible{};
            const ULONGLONG now=GetTickCount64();
            if (now-lastRect>1000) {
                lastRect=now;
                visible={0,0,static_cast<LONG>(desc[0].Width),static_cast<LONG>(desc[0].Height)};
                DXGI_SWAP_CHAIN_DESC cd{};
                if (SUCCEEDED(chain->GetDesc(&cd)) && cd.OutputWindow) {
                    MONITORINFO mi{sizeof mi};
                    POINT origin{0,0};
                    if (ClientToScreen(cd.OutputWindow,&origin) && GetMonitorInfoW(MonitorFromWindow(cd.OutputWindow,MONITOR_DEFAULTTONEAREST),&mi)) {
                        RECT r{mi.rcMonitor.left-origin.x,mi.rcMonitor.top-origin.y,mi.rcMonitor.right-origin.x,mi.rcMonitor.bottom-origin.y};
                        RECT clipped{};
                        if (IntersectRect(&clipped,&r,&visible)) visible=clipped;
                    }
                }
            }
            const UINT vw=static_cast<UINT>(visible.right-visible.left), vh=static_cast<UINT>(visible.bottom-visible.top);
            // Whole eye scaled into the visible part, aspect kept (black bars); 1:1 centre crop only if the pass is unavailable.
            const float scale=(std::min)(static_cast<float>(vw)/desc[0].Width,static_cast<float>(vh)/desc[0].Height);
            const float dw=desc[0].Width*scale, dh=desc[0].Height*scale;
            const D3D11_VIEWPORT fit{visible.left+(vw-dw)*0.5f,visible.top+(vh-dh)*0.5f,dw,dh,0.f,1.f};
            const bool scaled=eyeaa::Blit(context.Get(),eyes[0].Get(),back.Get(),fit);
            if (!scaled) {
                const UINT sx=(desc[0].Width-vw)/2, sy=(desc[0].Height-vh)/2;
                const D3D11_BOX box{sx,sy,0,sx+vw,sy+vh,1};
                context->CopySubresourceRegion(back.Get(),0,static_cast<UINT>(visible.left),static_cast<UINT>(visible.top),0,eyes[0].Get(),0,&box);
            }
            // E057: from now on the engine's own compositor draw may be skipped (this blit replaces its picture).
            if (state.skipDesk && scaled && !state.deskShader.load() && state.compositor) {
                state.deskShader.store(state.compositor.Get());
                Log("xr-screen: engine desktop compositor %p skipped from now on (XrSkipDesktopCompositor, E057)\n",static_cast<void*>(state.compositor.Get()));
            }
            static bool logged{};
            if (!logged) { logged=true; Log("xr-screen: desktop mirror = left eye %ux%u %s into visible %ux%u at %ld,%ld (XrMirrorLeftEye, E056)\n",desc[0].Width,desc[0].Height,scaled?"scaled":"1:1 centre crop",vw,vh,visible.left,visible.top); }
        } else {
            state.mirrorRefused=true;
            state.deskShader.store(nullptr);
            Log("xr-screen: desktop mirror refused (back buffer fmt=%d samples=%u); side-by-side frame kept\n",static_cast<int>(backDesc.Format),backDesc.SampleDesc.Count);
        }
    }
}
}

namespace xrdiag {
void* DesktopCompositorToSkip() { return state.deskShader.load(std::memory_order_relaxed); }
// E043: the GPU guard compares gameplay frames with the headset rate, not a fixed 90.
double DisplayHz() { const XrTime p = state.period.load(); return p > 0 ? 1e9 / static_cast<double>(p) : 0.0; }
double TargetHz() { return state.halfRate ? DisplayHz() / 2.0 : state.cad3 ? DisplayHz() * 2.0 / 3.0 : DisplayHz(); }
}

namespace xrdiag {
bool CoverAspect(double& aspect)
{
    XrView v[2]{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
    if (!LocateAhead(0, v)) return false;
    double halfW = 0, halfH = 0;
    for (const XrView& e : v) {
        halfW = (std::max)(halfW, (std::max)(std::fabs(std::tan(static_cast<double>(e.fov.angleLeft))), std::fabs(std::tan(static_cast<double>(e.fov.angleRight)))));
        halfH = (std::max)(halfH, (std::max)(std::fabs(std::tan(static_cast<double>(e.fov.angleUp))), std::fabs(std::tan(static_cast<double>(e.fov.angleDown)))));
    }
    if (!(halfW > 0.1 && halfH > 0.1)) return false;
    aspect = halfW / halfH;
    return true;
}
}

namespace xrdiag {
bool CantedAspect(double& aspect)
{
    XrView v[2]{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
    if (!LocateAhead(0, v)) return false;
    double halfW = 0, halfH = 0;
    for (const XrView& e : v) {
        halfW = (std::max)(halfW, std::tan((static_cast<double>(e.fov.angleRight) - e.fov.angleLeft) * 0.5));
        halfH = (std::max)(halfH, std::tan((static_cast<double>(e.fov.angleUp) - e.fov.angleDown) * 0.5));
    }
    if (!(halfW > 0.1 && halfH > 0.1)) return false;
    aspect = halfW / halfH;
    return true;
}
}
