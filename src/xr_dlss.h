// Phase 4 (E086): NVIDIA NGX D3D11 DLAA (Deep Learning Anti-Aliasing) on the stereo eye images.
//
// Runs at 100 % native eye resolution (InWidth == InTargetWidth, InHeight == InTargetHeight) per eye with two
// independent NGX temporal histories, driven by RaptureVR's per-eye linear depth -> reversed-Z nearness and exact
// camera motion vectors (src/eye_depth.cpp, shared with txfg frame generation so depth/MV are built once per frame)
// and Halton sub-pixel projection jitter synced from vr_camera.
//
// Cooperation with Frame Gen (txfg) and Eye-Tracked Foveated Rendering (NVAPI VRS):
//   * NVAPI VRS runs during engine scene rendering (1x1 at gaze, 1x2/2x2/4x4 periphery) and is disabled at Present.
//   * DLAA evaluates in an isolated ID3DDeviceContextState on full-resolution eye color + full-resolution depth/MV.
//   * DLAA runs BEFORE txfg synthesis, so frame generation receives flicker-free, temporally anti-aliased frames and
//     reuses the exact same depth/motion textures.
//   * On menus, cutscenes, missing depth/motion, or any NGX error, DLAA arms a history reset and returns false so
//     xr_screen falls back cleanly to TAA/FXAA without black frames.
//
// INI ([RaptureVR]):
//   VrAntiAliasing=3          (0 Off, 1 FXAA, 2 TAA, 3 DLAA — live switchable in VR panel)
//   XrDlssPreset=K            (K = DLSS 4 Transformer sharpest; F = CNN fast ~2x cheaper; J/M/L/Auto)
//   XrDlssJitter=1            (1 = Halton(2,3) 16-phase sub-pixel jitter in vr_camera while DLAA active; 0 = off)
//   XrDlssAutoFallbackMs=0    (optional GPU ms guard per pair; 0 = off, let pace guard + foveation handle 90 Hz)
#pragma once
#include <cstdint>
#include <filesystem>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11Texture2D;

namespace xrdlss {

struct EvalInput {
    int area{};
    float u[2]{.5f,.5f}, v[2]{.5f,.5f};
    ID3D11Texture2D* color[2]{};    // per-eye post-tonemap LDR eye textures (render == output size)
    ID3D11Texture2D* depth[2]{};    // per-eye reversed-Z nearness (R32_FLOAT, 1 near .. 0 sky)
    ID3D11Texture2D* motion[2]{};   // per-eye pixel motion prev - curr (R16G16_FLOAT, +x right +y down)
    float jitterX[2]{};             // Halton sub-pixel jitter applied when rendering each eye ([-0.5, +0.5])
    float jitterY[2]{};
    float deltaMs{11.111f};         // engine frame delta (ms)
    bool reset{};                   // discontinuity (menu/cutscene/recentre/snap turn)
};

struct EvalOutput {
    unsigned windowWidth{}, windowHeight{};
    bool ok{};
    ID3D11Texture2D* color[2]{};    // owned by xrdlss (UAV-capable RGBA8_UNORM), valid until next Evaluate/Reset
};

struct Stats {
    bool compiled{};
    bool initialized{};
    bool available{};
    bool failed{};
    char preset{'K'};
    uint64_t evaluated{};
    uint64_t resets{};
    uint64_t fallbacks{};
    uint64_t errors{};
    double lastGpuMs{};
    uint32_t lastNgxResult{};
};

void Configure(const std::filesystem::path& log);
bool Compiled();
bool Available();           // true once NGX initialized cleanly on an NVIDIA RTX device (or compiled & not yet failed)
bool JitterWanted();        // true when DLAA is selected, compiled, not failed, and XrDlssJitter=1
char ConfiguredPreset();    // 'K', 'F', 'J', 'M', 'L', or 'A' (Auto)

// Probe whether the D3D11 device supports NGX DLAA (safe to call from L1 tests or xr_screen init).
bool ProbeDevice(ID3D11Device* device);

// Render thread: evaluate per-eye DLAA. Isolates D3D11 context state via ID3DDeviceContextState.
// Returns ok=false on missing guides, non-NVIDIA device, or NGX failure (caller falls back to TAA/FXAA).
EvalOutput Evaluate(ID3D11DeviceContext* context, const EvalInput& in);

// Render thread: arm a temporal history reset for the next valid 3D frame (menus, cutscenes, transitions).
void NoteReset();

// Release per-eye NGX features and output textures (e.g. session reset / shutdown).
void ReleaseFeatures();

// Every 10 s from xr_screen's report: logs GPU ms, evaluated frames, resets, preset.
void Report();

Stats ReadStats();

// Pure helpers (L1 testable without NGX/D3D11).
float Halton(uint32_t index, uint32_t base);
void JitterForFrame(uint64_t frameIndex, uint32_t phaseCount, float& jx, float& jy);
char ParsePreset(const char* text);
}
