// Diagnostic view of what the game actually renders and presents. Evidence only:
// counts Present calls, saves the back buffer on request and, opt-in, takes a
// per-frame census of draw calls and render targets on the D3D11 immediate
// context. Changes no render state, arguments or call order.
#pragma once
#include <cstdint>
#include <cstdio>
#include <filesystem>

struct ID3D11DeviceContext;
struct ID3D11Texture2D;
struct ID3D11Device;
struct ID3D11RenderTargetView;
struct ID3D11ShaderResourceView;
struct ID3D11DepthStencilView;
struct D3D11_VIEWPORT;
struct IDXGISwapChain;

namespace gfx {
// Patches IDXGISwapChain::Present in the shared DXGI vtable. Refuses if the slot
// does not point into dxgi.dll. Call off the loader lock.
bool InstallPresentProbe(FILE* log, const std::filesystem::path& logPath);
// The next Present saves the back buffer as a BMP under %LOCALAPPDATA%\RaptureVR\captures.
void RequestCapture();
// Explicit diagnostic readback of a same-frame source pair and its desktop output.
// Call on the render owner only; the stalls invalidate performance measurements.
void CaptureStereoPair(ID3D11DeviceContext*, ID3D11Texture2D* left,
                       ID3D11Texture2D* right, ID3D11Texture2D* back);
// E059: the same pair without a render-thread stall (GPU copy now, chunked no-wait readback on later Presents through
// PollStereoCapture, half-size BMPs written by a worker thread). False while a pair is in flight or for odd formats.
bool CaptureStereoPairAsync(ID3D11DeviceContext*, ID3D11Texture2D* left, ID3D11Texture2D* right);
// E066: one texture saved as <name> (BMP) in the captures folder; synchronous readback (stalls), diagnostic only.
bool SaveTextureBmp(ID3D11DeviceContext*, ID3D11Texture2D* texture, const wchar_t* name);
void PollStereoCapture(ID3D11DeviceContext*);
void StereoCaptureCounts(unsigned& started, unsigned& written, unsigned& dropped);
long PresentCount();
// Thread of the latest non-test Present (the render owner), 0 before the first one.
unsigned long PresentThreadId();
// Sparse descriptors only, no draw hooks or texture readbacks. Installs with Present probe.
void DescribeEvery(unsigned milliseconds);
// Present timing and thread/process CPU deltas only; no draw hooks or readbacks.
void TimingEvery(unsigned milliseconds);

// --- Per-frame census (E010) -------------------------------------------------
// One entry per distinct texture that was bound as a render target (or as the
// only depth target) or cleared between two Presents.
struct CensusTarget {
    std::uintptr_t id{};      // ID3D11Resource pointer, identity only
    unsigned width{}, height{};
    int format{};
    unsigned samples{};
    long draws{};             // draws while bound (a draw into N colour targets counts in each)
    long binds{};             // OMSetRenderTargets* calls that bound it
    long clears{};
    bool depth{};             // bound as depth-stencil; draws are counted here only when no colour target was bound
    bool backBuffer{};
};
constexpr int censusMaxTargets = 64;
struct CensusFrame {
    long presents{};          // Present counter at the end of this frame
    long draws{};             // all Draw* variants on the immediate context
    long drawsNoTarget{};     // draws with neither colour nor depth target bound
    long setTargets{};        // OMSetRenderTargets + OMSetRenderTargetsAndUnorderedAccessViews
    long clears{};            // ClearRenderTargetView
    long copies{};            // CopyResource + CopySubresourceRegion
    long copiesToBack{};      // of those, destination is the back buffer
    std::uintptr_t backCopySource{};
    long resolves{};
    long dispatches{};
    // ExecuteCommandList on the immediate context. Draws recorded on deferred contexts are
    // NOT counted; a non-zero value here means `draws` is an undercount.
    long executeLists{};
    long clearStates{};
    long hookLost{};          // times the shadow table was found replaced (0 = nothing missed that way)
    unsigned long drawThread{}, presentThread{};
    int targetCount{};
    int targetsDropped{};     // distinct targets beyond censusMaxTargets (their draws are still in `draws`)
    CensusTarget targets[censusMaxTargets]{};
};
struct CensusOptions {
    unsigned everyMs{};        // log `frames` consecutive frames this often (0 = only on request)
    unsigned frames{2};
    unsigned captureEveryMs{}; // also save the busiest scene-sized targets of one frame this often (0 = off)
    unsigned captureMinWidth{640}, captureMinHeight{360};
    unsigned traceAfterMs{};   // E011: one traced frame this long after census installation (0 = request only)
    bool traceStacks{};        // E015: log the caller chain (executable RVAs) at each traced group and copy; read-only
    unsigned long long dumpRvas[8]{}; // E015: executable RVAs whose containing functions are saved after the first trace
    unsigned dumpCount{};
    bool stereoDecalFix{};     // D013: restore the deferred-decal list count for the second eye render (data write, opt-in)
    unsigned traceMenuAfterMs{}; // optional earlier reference frame, before loading the level
    unsigned traceMaxSnapshots{64};
};
// Arms the census; at the next Present the immediate context of the presenting device gets
// a shadow function table (see gfx_probe.cpp). Refuses (and logs) if the context is not laid
// out as expected or a hooked slot does not point into d3d11.dll.
void EnableCensus(const CensusOptions& options);
// Log the next frames; with capture, also save that frame's busiest scene-sized targets.
void RequestCensus(bool withCapture);
// Copy of the last completed frame. False until one complete frame has been seen.
bool LastCensus(CensusFrame& out);
// One diagnostic frame: pass dependencies and bounded snapshots before target reuse.
void RequestTrace();

// --- D013 decal repair without the census (N3) --------------------------------
// Arms the repair on its own light hook path: at the next Present the immediate context
// gets a shadow table hooking only CopyResource and OMSetRenderTargets(AndUAVs); no draw
// hooks. Byte verification and refusal are the same as on the census path. No effect if
// EnableCensus ran (that path carries the repair when CensusOptions::stereoDecalFix is set).
void EnableStereoDecalFix();
// D017: non-blocking occlusion readback; only acts on the light hook path (needs EnableStereoDecalFix, no census).
void EnableReadbackNoWait(bool tiny = false, int tinyMaxStale = 8);   // E056: tiny = also the 32x32 RGBA8 staging readback; E059: its stale limit
// E056: ReadbackDepthMode 0 = max 2 stale then wait (E054), 1 = never wait, 2 = never wait + constant depth farValue.
void SetReadbackDepthMode(int mode, float farValue);
// D027 (foveated rendering): a client of the light hook path. Arms the light path (also without the
// decal repair) and, on install, adds RSSetViewports to its shadow table. Callbacks run on the thread
// that owns the immediate context: install once when the light hooks go in; targets/viewports after the
// runtime call; present at the start of Present (before the XR transport draws anything). Not used with the census.
struct LightClient {
    void (*install)(ID3D11Device*, ID3D11DeviceContext*, IDXGISwapChain*){};
    void (*targets)(ID3D11DeviceContext*, unsigned, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*){};
    void (*viewports)(ID3D11DeviceContext*, unsigned, const D3D11_VIEWPORT*){};
    void (*present)(IDXGISwapChain*){};
};
void EnableLightClient(const LightClient& client);
// E036 (interaction prompt, Phase 5): a second client of the light hook path that sees draw calls. Arms the light
// path and adds PSSetShaderResources, PSSetShader and all Draw* slots to its shadow table. Callbacks run on the thread
// that owns the immediate context and never for draws made inside our own Present work. `draw` runs BEFORE the
// runtime call; returning true skips that draw (the only change it can make). `after` runs after the runtime call.
struct DrawCall {
    int kind{};               // 0 DrawIndexed, 1 Draw, 2 DrawIndexedInstanced, 3 DrawInstanced, 4 DrawAuto, 5/6 indirect
    unsigned count{}, instances{1}, start{};
    int base{};
};
struct DrawClient {
    void (*install)(ID3D11Device*, ID3D11DeviceContext*){};
    void (*psResources)(unsigned start, unsigned count, ID3D11ShaderResourceView* const* views){};
    void (*psShader)(void* shader){};
    void (*targets)(ID3D11DeviceContext*, unsigned, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*){};
    bool (*draw)(ID3D11DeviceContext*, const DrawCall&){};
    void (*after)(ID3D11DeviceContext*, const DrawCall&){};
    void (*present)(IDXGISwapChain*){};
};
void EnableDrawClient(const DrawClient& client);
struct DecalFixStats {
    bool armed{}, refused{}, lightHooked{}, lightStopped{}, pending{};
    long framesRepaired{}, framesSingle{}, restores{}, hookLost{}, setTargetCalls{}, copyCalls{};
};
bool DecalFixState(DecalFixStats& out);
// Offline test only: use a synthetic image laid out like the pinned executable instead of
// the process's own executable. Call before the first decal-pass copy.
void DecalFixUseImageForTest(const void* base);
}
