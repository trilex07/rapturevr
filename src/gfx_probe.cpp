#include "gfx_probe.h"
#include "gpu_prof.h"
#ifdef RAPTURE_OPENXR
#include "xr_screen.h"
#endif

#include <Windows.h>
#include <intrin.h>
#include <d3d11.h>
#include <dxgi.h>

#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <vector>
#include <algorithm>

namespace gfx {
namespace {
using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
constexpr int presentSlot = 8;   // IUnknown 3 + IDXGIObject 4 + IDXGIDeviceSubObject 1

PresentFn realPresent{};
std::atomic<long> presentCount{0};
std::atomic<unsigned long> presentThread{0};
std::atomic<bool> captureRequested{false};
std::atomic<int> captureIndex{0};
std::filesystem::path logFile;
unsigned describeMs{};
DWORD lastDescription{};
unsigned timingMs{};
struct TimingState {
    IDXGISwapChain* chain{}; // identity only; never dereferenced outside Present
    DWORD thread{};
    LARGE_INTEGER frequency{}, previousEnter{};
    ULONGLONG startTick{}, threadCpu{}, processCpu{};
    std::vector<double> intervals;
    double intervalTotal{}, presentTotal{}, maxPresent{};
    long frames{}, errors{}, unretained{};
} timing;

ULONGLONG CpuTime(bool thread)
{
    FILETIME created{}, exited{}, kernel{}, user{};
    const bool ok = thread ? GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user) != 0 :
                            GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user) != 0;
    if (!ok) return 0;
    return (ULONGLONG{kernel.dwHighDateTime} << 32 | kernel.dwLowDateTime) +
           (ULONGLONG{user.dwHighDateTime} << 32 | user.dwLowDateTime);
}

void Log(const char* format, ...)
{
    FILE* file{};
    if (_wfopen_s(&file, logFile.c_str(), L"a") || !file) return;
    va_list arguments;
    va_start(arguments, format);
    vfprintf(file, format, arguments);
    va_end(arguments);
    fclose(file);
}

template <class T> void Release(T*& pointer)
{
    if (pointer) { pointer->Release(); pointer = nullptr; }
}

std::filesystem::path CaptureFolder()
{
    wchar_t local[MAX_PATH]{};
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
    if (!length || length >= MAX_PATH) return {};
    return std::filesystem::path(local) / L"RaptureVR" / L"captures";
}

float HalfToFloat(std::uint16_t half)
{
    const int exponent = (half >> 10) & 0x1F;
    const int mantissa = half & 0x3FF;
    float value;
    if (exponent == 0) value = std::ldexp(static_cast<float>(mantissa), -24);
    else if (exponent == 31) value = mantissa ? 0.0f : 65504.0f;
    else value = std::ldexp(static_cast<float>(mantissa + 1024), exponent - 25);
    return (half & 0x8000) ? -value : value;
}

// Unsigned small float of R11G11B10_FLOAT: 5 exponent bits, `mantissaBits` mantissa bits.
float SmallFloat(std::uint32_t bits, int mantissaBits)
{
    const int exponent = static_cast<int>(bits >> mantissaBits) & 0x1F;
    const int mantissa = static_cast<int>(bits & ((1u << mantissaBits) - 1));
    if (exponent == 0) return std::ldexp(static_cast<float>(mantissa), -14 - mantissaBits);
    if (exponent == 31) return mantissa ? 0.0f : 65024.0f;
    return std::ldexp(static_cast<float>(mantissa + (1 << mantissaBits)), exponent - 15 - mantissaBits);
}

// Linear HDR value to a displayable byte: clamp to [0,1], square-root encode.
std::uint8_t ToneByte(float value)
{
    if (!(value > 0.0f)) return 0;
    if (value > 1.0f) value = 1.0f;
    return static_cast<std::uint8_t>(std::sqrt(value) * 255.0f + 0.5f);
}

// A typed format for resolving / reading a texture created typeless.
DXGI_FORMAT Typed(DXGI_FORMAT format)
{
    switch (format) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_B8G8R8X8_TYPELESS: return DXGI_FORMAT_B8G8R8X8_UNORM;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    default: return format;
    }
}

// Converts one row of a mapped texture to BGRA8. Returns false for formats this
// probe does not understand; the caller logs and skips rather than guessing.
// HDR float formats are clamped to [0,1] and square-root encoded.
bool ConvertRow(DXGI_FORMAT format, const std::uint8_t* source, std::uint8_t* target, UINT width)
{
    switch (Typed(format)) {
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8X8_UNORM:
    case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
        std::memcpy(target, source, width * 4ull);
        return true;
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        for (UINT x = 0; x < width; ++x) {
            target[x * 4 + 0] = source[x * 4 + 2];
            target[x * 4 + 1] = source[x * 4 + 1];
            target[x * 4 + 2] = source[x * 4 + 0];
            target[x * 4 + 3] = 255;
        }
        return true;
    case DXGI_FORMAT_R10G10B10A2_UNORM:
        for (UINT x = 0; x < width; ++x) {
            std::uint32_t pixel{};
            std::memcpy(&pixel, source + x * 4ull, 4);
            target[x * 4 + 2] = static_cast<std::uint8_t>((pixel & 0x3FF) >> 2);
            target[x * 4 + 1] = static_cast<std::uint8_t>(((pixel >> 10) & 0x3FF) >> 2);
            target[x * 4 + 0] = static_cast<std::uint8_t>(((pixel >> 20) & 0x3FF) >> 2);
            target[x * 4 + 3] = 255;
        }
        return true;
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
        for (UINT x = 0; x < width; ++x) {
            std::uint16_t channel[4]{};
            std::memcpy(channel, source + x * 8ull, 8);
            target[x * 4 + 2] = ToneByte(HalfToFloat(channel[0]));
            target[x * 4 + 1] = ToneByte(HalfToFloat(channel[1]));
            target[x * 4 + 0] = ToneByte(HalfToFloat(channel[2]));
            target[x * 4 + 3] = 255;
        }
        return true;
    case DXGI_FORMAT_R16G16B16A16_UNORM:
        for (UINT x = 0; x < width; ++x) {
            target[x * 4 + 2] = source[x * 8 + 1];
            target[x * 4 + 1] = source[x * 8 + 3];
            target[x * 4 + 0] = source[x * 8 + 5];
            target[x * 4 + 3] = 255;
        }
        return true;
    case DXGI_FORMAT_R11G11B10_FLOAT:
        for (UINT x = 0; x < width; ++x) {
            std::uint32_t pixel{};
            std::memcpy(&pixel, source + x * 4ull, 4);
            target[x * 4 + 2] = ToneByte(SmallFloat(pixel & 0x7FF, 6));
            target[x * 4 + 1] = ToneByte(SmallFloat((pixel >> 11) & 0x7FF, 6));
            target[x * 4 + 0] = ToneByte(SmallFloat(pixel >> 22, 5));
            target[x * 4 + 3] = 255;
        }
        return true;
    default:
        return false;
    }
}

// Set while the probe itself uses the game's context, so its own copies are not counted.
bool inProbe{};

// Reads `texture` (resolving if multisampled) and writes it as a top-down 32-bit BMP.
bool SaveTexture(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* texture, const wchar_t* name)
{
    ID3D11Texture2D* resolved{};
    ID3D11Texture2D* staging{};
    bool saved = false;
    inProbe = true;
    do {
        D3D11_TEXTURE2D_DESC description{};
        texture->GetDesc(&description);
        const std::uint8_t zero[8]{};
        std::uint8_t unused[4]{};
        if (!ConvertRow(description.Format, zero, unused, 1)) {
            Log("gfx: %ls skipped, unsupported format %d\n", name, static_cast<int>(description.Format));
            break;
        }
        D3D11_TEXTURE2D_DESC plain = description;
        plain.MipLevels = 1;
        plain.ArraySize = 1;
        plain.SampleDesc = {1, 0};
        plain.MiscFlags = 0;
        ID3D11Texture2D* source = texture;
        if (description.SampleDesc.Count > 1) {
            plain.Usage = D3D11_USAGE_DEFAULT;
            plain.BindFlags = 0;
            plain.CPUAccessFlags = 0;
            if (FAILED(device->CreateTexture2D(&plain, nullptr, &resolved))) { Log("gfx: resolve target failed\n"); break; }
            context->ResolveSubresource(resolved, 0, texture, 0, Typed(description.Format));
            source = resolved;
        }
        plain.Usage = D3D11_USAGE_STAGING;
        plain.BindFlags = 0;
        plain.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(device->CreateTexture2D(&plain, nullptr, &staging))) { Log("gfx: staging texture failed\n"); break; }
        context->CopySubresourceRegion(staging, 0, 0, 0, 0, source, 0, nullptr);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped))) { Log("gfx: map failed\n"); break; }

        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(description.Width) * description.Height * 4);
        for (UINT y = 0; y < description.Height; ++y) {
            ConvertRow(description.Format,
                       static_cast<const std::uint8_t*>(mapped.pData) + static_cast<std::size_t>(y) * mapped.RowPitch,
                       pixels.data() + static_cast<std::size_t>(y) * description.Width * 4, description.Width);
        }
        context->Unmap(staging, 0);

        const auto folder = CaptureFolder();
        std::error_code error;
        std::filesystem::create_directories(folder, error);
        FILE* file{};
        if (folder.empty() || _wfopen_s(&file, (folder / name).c_str(), L"wb") || !file) { Log("gfx: cannot open capture file\n"); break; }
        BITMAPFILEHEADER fileHeader{};
        BITMAPINFOHEADER info{};
        info.biSize = sizeof info;
        info.biWidth = static_cast<LONG>(description.Width);
        info.biHeight = -static_cast<LONG>(description.Height);   // top-down
        info.biPlanes = 1;
        info.biBitCount = 32;
        info.biCompression = BI_RGB;
        fileHeader.bfType = 0x4D42;
        fileHeader.bfOffBits = sizeof fileHeader + sizeof info;
        fileHeader.bfSize = fileHeader.bfOffBits + static_cast<DWORD>(pixels.size());
        fwrite(&fileHeader, sizeof fileHeader, 1, file);
        fwrite(&info, sizeof info, 1, file);
        fwrite(pixels.data(), 1, pixels.size(), file);
        fclose(file);
        saved = true;
    } while (false);
    inProbe = false;
    Release(staging);
    Release(resolved);
    return saved;
}

void Capture(IDXGISwapChain* chain)
{
    ID3D11Texture2D* back{};
    ID3D11Device* device{};
    ID3D11DeviceContext* context{};
    const int index = ++captureIndex;
    do {
        if (FAILED(chain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back)))) {
            Log("gfx: capture %d refused, back buffer is not an ID3D11Texture2D\n", index);
            break;
        }
        back->GetDevice(&device);
        device->GetImmediateContext(&context);
        D3D11_TEXTURE2D_DESC description{};
        back->GetDesc(&description);
        DXGI_SWAP_CHAIN_DESC chainDescription{};
        chain->GetDesc(&chainDescription);
        Log("gfx: capture %d back=%ux%u format=%d samples=%u windowed=%d buffers=%u swapEffect=%d presents=%ld\n",
            index, description.Width, description.Height, static_cast<int>(description.Format),
            description.SampleDesc.Count, chainDescription.Windowed, chainDescription.BufferCount,
            static_cast<int>(chainDescription.SwapEffect), presentCount.load());
        wchar_t name[64]{};
        swprintf_s(name, L"capture-%lu-%03d.bmp", GetCurrentProcessId(), index);
        if (SaveTexture(device, context, back, name)) Log("gfx: capture %d saved %ls\n", index, name);
    } while (false);
    Release(context);
    Release(device);
    Release(back);
}

bool PointsInto(const void* address, const wchar_t* module)
{
    HMODULE owner{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            static_cast<LPCWSTR>(address), &owner))
        return false;
    return owner && owner == GetModuleHandleW(module);
}

// ---------------------------------------------------------------------------
// Per-frame census of the immediate context (E010). Read-only: every hook calls
// the original with unchanged arguments and only counts.
// ---------------------------------------------------------------------------
// How the hook is placed (measured on this OS build, re-verified at install):
// a D3D11 device context keeps its function table INSIDE the object (the vtable pointer
// points a few bytes into the same allocation) and the runtime itself rewrites Draw*,
// Copy*, Clear* and Resolve entries while running, so a patched entry is silently lost.
// Instead the object's vtable pointer is switched to a shadow table: hooked slots hold
// the counting functions, every other slot holds a 6-byte thunk `jmp [rcx + offset]`
// that tail-jumps to whatever the runtime's own table holds at that moment. Hooks call
// through the runtime's table the same way, so every call still reaches the function the
// runtime currently wants, with unchanged arguments.
// Slot numbers are computed from the SDK header (offsetof in ID3D11DeviceContextVtbl);
// the offline test drives every hooked slot and checks the counts.
enum Slot : int {
    slotPSResources = 8, slotPSShader = 9,
    slotDrawIndexed = 12, slotDraw = 13, slotDrawIndexedInstanced = 20, slotDrawInstanced = 21,
    slotSetTargets = 33, slotSetTargetsAndUav = 34, slotDrawAuto = 38, slotDrawIndexedInstancedIndirect = 39,
    slotDrawInstancedIndirect = 40, slotDispatch = 41, slotCopyRegion = 46, slotCopyResource = 47,
    slotClearTarget = 50, slotResolve = 57, slotExecuteList = 58, slotClearState = 110
};
constexpr int shadowSlots = 256;       // more than any ID3D11DeviceContextN interface has
void* shadowTable[shadowSlots]{};
void** innerTable{};                   // the runtime's own table inside the context object
template <class F> F Real(int slot) { return reinterpret_cast<F>(innerTable[slot]); }

struct Census {
    CensusOptions options;
    bool enabled{}, hooked{}, refused{};
    long hookLost{};                    // times the shadow table was found replaced at Present
    ID3D11DeviceContext* immediate{};   // identity of the game's immediate context, not owned
    std::uintptr_t backBuffer{};
    CensusFrame frame;                  // being counted; touched only by the immediate context's thread
    ID3D11Texture2D* held[censusMaxTargets]{};
    int boundIndex[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
    int boundCount{};
    int depthIndex{-1};
    bool holding{};                     // this frame keeps references to its targets for capture
    long framesSinceHook{};
    int reportLeft{};
    DWORD lastReport{}, lastCapture{};
    long lastReportPresent{};
    int captureEvent{};
};
Census census;
CensusFrame lastFrame;
std::atomic<bool> haveLast{false};
std::atomic<int> requestedFrames{0};
std::atomic<bool> requestedCapture{false};
SRWLOCK lastLock = SRWLOCK_INIT;

// E011: bounded one-frame dependency trace. Diagnostic readback can stall this
// frame; it never substitutes a game texture or changes shader/render state.
std::atomic<bool> traceRequested{false};
struct TraceState {
    bool active{}, automaticDone{}, menuDone{};
    DWORD installedAt{};
    int event{}, pass{}, snapshots{}, resources{}, omitted{}, resourceDropped{}, snapshotsSkipped{};
    long draws{};
    bool geometry{};
    bool mainSampleArmed{true};
    int mainSamples{};
    ID3D11Texture2D* textures[256]{};
} trace;

void TraceConstants(ID3D11DeviceContext* context, const wchar_t* tag)
{
    ID3D11Buffer* buffers[D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT]{};
    context->VSGetConstantBuffers(0, D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT, buffers);
    ID3D11Device* device{};
    context->GetDevice(&device);
    inProbe = true;
    const auto folder = CaptureFolder();
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    for (UINT slot = 0; slot < D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT; ++slot) {
        if (!buffers[slot]) continue;
        D3D11_BUFFER_DESC d{};
        buffers[slot]->GetDesc(&d);
        if (d.ByteWidth > 65536) { Release(buffers[slot]); continue; }
        ID3D11Buffer* staging{};
        D3D11_BUFFER_DESC copy{};
        copy.ByteWidth = d.ByteWidth;
        copy.Usage = D3D11_USAGE_STAGING;
        copy.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (SUCCEEDED(device->CreateBuffer(&copy, nullptr, &staging))) {
            context->CopyResource(staging, buffers[slot]);
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (SUCCEEDED(context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped))) {
                wchar_t name[128]{};
                swprintf_s(name, L"constants-%lu-e%d-p%d-%ls-vs%u-%u.bin", GetCurrentProcessId(), trace.event,
                    trace.pass, tag, slot, d.ByteWidth);
                FILE* file{};
                if (!folder.empty() && !_wfopen_s(&file, (folder / name).c_str(), L"wb") && file) {
                    const size_t wrote = fwrite(mapped.pData, 1, d.ByteWidth, file);
                    fclose(file);
                    Log("trace: constants tag=%ls pass=%d vs=%u buffer=%p bytes=%u wrote=%llu file=%ls\n", tag,
                        trace.pass, slot, static_cast<void*>(buffers[slot]), d.ByteWidth,
                        static_cast<unsigned long long>(wrote), name);
                }
                context->Unmap(staging, 0);
            }
        }
        Release(staging);
        Release(buffers[slot]);
    }
    inProbe = false;
    Release(device);
}

int TraceResource(ID3D11Resource* resource, bool includeCopyResource = false)
{
    if (!resource) return -1;
    for (int i = 0; i < trace.resources; ++i)
        if (static_cast<ID3D11Resource*>(trace.textures[i]) == resource) return i;
    ID3D11Texture2D* texture{};
    if (FAILED(resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&texture)))) return -1;
    D3D11_TEXTURE2D_DESC d{};
    texture->GetDesc(&d);
    // Track working render resources, not thousands of immutable material maps.
    // Copy endpoints remain included even when they are SRV-only history images.
    if (!includeCopyResource && !(d.BindFlags & (D3D11_BIND_RENDER_TARGET | D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_UNORDERED_ACCESS))) {
        texture->Release(); return -1;
    }
    if (trace.resources == 256) { texture->Release(); ++trace.resourceDropped; return -1; }
    const int index = trace.resources++;
    trace.textures[index] = texture;
    char name[256]{};
    UINT size = sizeof name - 1;
    if (FAILED(texture->GetPrivateData(WKPDID_D3DDebugObjectName, &size, name))) name[0] = 0;
    for (char& c : name) if (c == '\n' || c == '\r') c = ' ';
    Log("trace: resource r%d tex=%p %ux%u fmt=%d mips=%u array=%u samples=%u bind=0x%x name=[%s]\n",
        index, static_cast<void*>(resource), d.Width, d.Height, static_cast<int>(d.Format), d.MipLevels,
        d.ArraySize, d.SampleDesc.Count, d.BindFlags, name);
    return index;
}

int TraceView(ID3D11View* view)
{
    if (!view) return -1;
    ID3D11Resource* resource{};
    view->GetResource(&resource);
    const int index = TraceResource(resource);
    Release(resource);
    return index;
}

void TraceSnapshot(ID3D11DeviceContext* context, int index, const wchar_t* phase)
{
    if (index < 0) return;
    auto* texture = trace.textures[index];
    D3D11_TEXTURE2D_DESC d{};
    texture->GetDesc(&d);
    if (d.Width < census.options.captureMinWidth || d.Height < census.options.captureMinHeight) return;
    // Do not silently mistake slice zero for an entire array/view.
    if (d.ArraySize != 1 || d.MipLevels != 1) {
        Log("trace: snapshot r%d skipped array=%u mips=%u (subresource capture required)\n", index, d.ArraySize, d.MipLevels);
        return;
    }
    if (trace.snapshots >= static_cast<int>(census.options.traceMaxSnapshots)) { ++trace.snapshotsSkipped; return; }
    if (phase[0] == L'b' && trace.snapshots >= static_cast<int>(census.options.traceMaxSnapshots / 2)) {
        ++trace.snapshotsSkipped; return;   // reserve half the budget for all final full-size resources
    }
    const std::uint8_t zero[8]{};
    std::uint8_t unused[4]{};
    if (!ConvertRow(d.Format, zero, unused, 1)) return;
    const int serial = ++trace.snapshots;
    wchar_t name[128]{};
    swprintf_s(name, L"trace-%lu-e%d-p%d-r%d-s%d-%ls.bmp", GetCurrentProcessId(), trace.event,
        trace.pass, index, serial, phase);
    ID3D11Device* device{};
    texture->GetDevice(&device);
    const bool saved = SaveTexture(device, context, texture, name);
    Release(device);
    Log("trace: snapshot event=%d pass=%d r%d %ls %s file=%ls\n", trace.event, trace.pass, index, phase,
        saved ? "saved" : "FAILED", name);
}

void TraceEndPass(ID3D11DeviceContext* context, const char* reason)
{
    if (!trace.active || inProbe || !trace.draws) return;
    Log("trace: end pass=%d draws=%ld geometry=%d reason=%s\n", trace.pass, trace.draws, trace.geometry, reason);
    if (!trace.geometry) {
        ID3D11RenderTargetView* views[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
        context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, views, nullptr);
        unsigned colourCount = 0;
        for (auto* view : views) if (view) ++colourCount;
        for (auto*& view : views) {
            // MRT geometry-buffer snapshots use up the budget before final
            // composition. Their final versions are still saved at Present.
            if (view && colourCount == 1) TraceSnapshot(context, TraceView(view), L"before-reuse");
            Release(view);
        }
    }
    trace.draws = 0;
    trace.geometry = false;
}

// E015 / D013: the engine's deferred-decal pass draws its list and then zeroes
// the list count, so the second eye render of the same frame finds it empty.
// Opt-in data-only repair: remember the count when the first pass starts, put
// it back after the engine zeroed it, let the second pass consume it, and zero
// it ourselves at Present if no second pass came. No game code is modified.
// All addresses are for the pinned executable and are verified against the
// live code bytes before the repair is armed.
struct DecalFix {
    bool wanted{}, armed{}, refused{}, pending{};
    std::uintptr_t base{};
    std::int32_t* count{};      // count field of the list seen this frame
    std::int32_t saved{};
    int passesThisFrame{};
    long framesRepaired{}, framesSingle{}, restores{};
    // E058: why a first-eye decal pass was not taken (list not resolvable: thread / recursion out of range; empty list;
    // count out of range; not the first pass of the frame)
    long skipThread{}, skipRecurse{}, skipEmpty{}, skipRange{}, skipNotFirst{}, passes{};
    long lastThread{-1}, lastRecurse{-1};
    DWORD lastReport{};
    const char* path{"census"};  // which hook table drives the repair (N3: "light" = CopyResource + OMSetRenderTargets* only)
    std::uintptr_t testBase{};   // offline test only: a synthetic image laid out like the pinned executable
} decalFix;

constexpr std::uintptr_t decalFunction = 0x107AF90, decalAfterCopy = 0x107B087, decalClear = 0x107B0DB;
constexpr std::uintptr_t decalThreadIndex = 0x1EFD220, decalRecurse = 0x1F1A3D8, decalLists = 0x1EFF580;

bool DecalFixVerify()
{
    static const unsigned char entry[] = {0x48, 0x83, 0xEC, 0x38, 0x83, 0x3D, 0x45, 0xEF, 0xE9, 0x00, 0x00, 0x0F, 0x84,
                                          0x94, 0x01, 0x00, 0x00, 0x8B, 0x0D, 0x79, 0x22, 0xE8, 0x00};
    static const unsigned char clear[] = {0xC7, 0x46, 0x08, 0x00, 0x00, 0x00, 0x00};
    __try {
        return !memcmp(reinterpret_cast<const void*>(decalFix.base + decalFunction), entry, sizeof entry) &&
               !memcmp(reinterpret_cast<const void*>(decalFix.base + decalClear), clear, sizeof clear);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Same arithmetic as the engine function: lists[(recurse[thread] - 1) + thread * 2], 16 bytes each, count at +8.
std::int32_t* DecalListCount()
{
    __try {
        const std::uint32_t thread = *reinterpret_cast<const std::uint32_t*>(decalFix.base + decalThreadIndex);
        decalFix.lastThread = static_cast<long>(thread);
        if (thread > 1) { ++decalFix.skipThread; return nullptr; }
        const std::int32_t recurse = reinterpret_cast<const std::int32_t*>(decalFix.base + decalRecurse)[thread];
        decalFix.lastRecurse = recurse;
        if (recurse < 1 || recurse > 2) { ++decalFix.skipRecurse; return nullptr; }
        return reinterpret_cast<std::int32_t*>(decalFix.base + decalLists + ((recurse - 1) + thread * 2) * 16 + 8);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

void DecalFixOnCopy()
{
    if (!decalFix.wanted || decalFix.refused) return;
    if (!decalFix.armed) {
        decalFix.base = decalFix.testBase ? decalFix.testBase : reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
        if (!DecalFixVerify()) {
            decalFix.refused = true;
            Log("decalfix: live code does not match the pinned executable; repair refused, nothing written\n");
            return;
        }
        decalFix.armed = true;
        Log("decalfix: code verified, armed (path=%s)\n", decalFix.path);
    }
    void* frames[6]{};
    const USHORT count = RtlCaptureStackBackTrace(1, 6, frames, nullptr);
    bool fromDecalPass = false;
    for (USHORT i = 0; i < count; ++i)
        if (reinterpret_cast<std::uintptr_t>(frames[i]) == decalFix.base + decalAfterCopy) fromDecalPass = true;
    if (!fromDecalPass) return;
    ++decalFix.passesThisFrame;
    ++decalFix.passes;
    if (decalFix.pending) {   // second pass of this frame: the engine consumes and zeroes the list itself
        decalFix.pending = false;
        ++decalFix.framesRepaired;
        return;
    }
    if (decalFix.passesThisFrame != 1) { ++decalFix.skipNotFirst; return; }
    std::int32_t* list = DecalListCount();
    if (!list) return;
    const std::int32_t value = *list;
    if (value < 1) { ++decalFix.skipEmpty; return; }
    if (value > 4096) { ++decalFix.skipRange; return; }
    decalFix.count = list;
    decalFix.saved = value;
    decalFix.pending = true;
}

inline void DecalFixTick()
{
    if (!decalFix.pending) return;
    if (*decalFix.count == 0) { *decalFix.count = decalFix.saved; ++decalFix.restores; }
}

void DecalFixAtPresent()
{
    if (!decalFix.armed) return;
    if (decalFix.pending) {   // no second pass this frame: finish what the engine intended
        *decalFix.count = 0;
        decalFix.pending = false;
        ++decalFix.framesSingle;
    }
    decalFix.passesThisFrame = 0;
    const DWORD now = GetTickCount();
    if (now - decalFix.lastReport >= 10000) {
        decalFix.lastReport = now;
        Log("decalfix: framesRepaired=%ld framesSingle=%ld restores=%ld lastCount=%d path=%s\n", decalFix.framesRepaired,
            decalFix.framesSingle, decalFix.restores, decalFix.saved, decalFix.path);
        Log("decalfix-skip: passes=%ld notFirst=%ld empty=%ld range=%ld thread=%ld recurse=%ld (last thread=%ld recurse=%ld)\n",
            decalFix.passes, decalFix.skipNotFirst, decalFix.skipEmpty, decalFix.skipRange, decalFix.skipThread, decalFix.skipRecurse,
            decalFix.lastThread, decalFix.lastRecurse);
    }
}

// E015: caller chain of the current D3D call, as RVAs inside the game executable.
// Read-only. "unwind" uses the registered unwind tables; "scan" is a heuristic
// over raw stack words (values inside the executable image that follow a CALL
// instruction) and can include stale entries from earlier calls.
bool StackScan(const std::uintptr_t* from, const std::uintptr_t* to, std::uintptr_t base, std::uintptr_t size,
               char* text, size_t capacity)
{
    __try {
        size_t used = 0;
        int found = 0;
        for (const std::uintptr_t* word = from; word < to && found < 48 && used + 12 < capacity; ++word) {
            const std::uintptr_t value = *word;
            if (value < base + 0x1000 + 8 || value >= base + size) continue;
            const auto* code = reinterpret_cast<const unsigned char*>(value);
            const bool call = code[-5] == 0xE8 || (code[-2] == 0xFF && (code[-1] & 0x38) == 0x10) ||
                              (code[-3] == 0xFF && (code[-2] & 0x38) == 0x10) ||
                              (code[-6] == 0xFF && (code[-5] & 0x38) == 0x10) ||
                              (code[-7] == 0xFF && (code[-6] & 0x38) == 0x10);
            if (!call) continue;
            used += sprintf_s(text + used, capacity - used, " %llX", static_cast<unsigned long long>(value - base));
            ++found;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void TraceStack(const char* what)
{
    if (!census.options.traceStacks) return;
    static std::uintptr_t base{}, size{};
    if (!base) {
        base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
        size = nt->OptionalHeader.SizeOfImage;
    }
    void* frames[40]{};
    const USHORT count = RtlCaptureStackBackTrace(1, 40, frames, nullptr);
    char text[1024]{};
    size_t used = 0;
    int inExe = 0;
    for (USHORT i = 0; i < count && used + 12 < sizeof text; ++i) {
        const auto value = reinterpret_cast<std::uintptr_t>(frames[i]);
        if (value < base || value >= base + size) continue;
        used += sprintf_s(text + used, sizeof text - used, " %llX", static_cast<unsigned long long>(value - base));
        ++inExe;
    }
    Log("trace: stack pass=%d %s unwind frames=%u exe=%d:%s\n", trace.pass, what, static_cast<unsigned>(count), inExe, text);
    if (inExe >= 6) return;
    const auto* teb = reinterpret_cast<const NT_TIB*>(NtCurrentTeb());
    const auto* from = reinterpret_cast<const std::uintptr_t*>(_AddressOfReturnAddress());
    const auto* to = reinterpret_cast<const std::uintptr_t*>(teb->StackBase);
    if (to > from + 8192) to = from + 8192;
    char scanned[1024]{};
    if (StackScan(from, to, base, size, scanned, sizeof scanned)) Log("trace: stack pass=%d %s scan:%s\n", trace.pass, what, scanned);
    else Log("trace: stack pass=%d %s scan refused by a read fault\n", trace.pass, what);
}

void TraceDraw(ID3D11DeviceContext* context, bool fullscreenCandidate)
{
    DecalFixTick();
    if (!trace.active || inProbe) return;
    if (trace.mainSampleArmed && !fullscreenCandidate && trace.mainSamples < 2) {
        D3D11_VIEWPORT viewport{};
        UINT count = 1;
        context->RSGetViewports(&count, &viewport);
        if (viewport.Width >= census.options.captureMinWidth && viewport.Height >= census.options.captureMinHeight) {
            ID3D11RenderTargetView* views[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
            context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, views, nullptr);
            unsigned colourCount = 0;
            for (auto*& view : views) { if (view) ++colourCount; Release(view); }
            if (colourCount >= 2) {
                trace.mainSampleArmed = false;
                wchar_t tag[32]{};
                swprintf_s(tag, L"main%d", ++trace.mainSamples);
                TraceConstants(context, tag);
            }
        }
    }
    if (!trace.draws) {
        ++trace.pass;
        if (trace.pass > 20000) { ++trace.omitted; return; }
        ID3D11PixelShader* shader{};
        context->PSGetShader(&shader, nullptr, nullptr);
        D3D11_VIEWPORT viewport{};
        UINT n = 1;
        context->RSGetViewports(&n, &viewport);
        Log("trace: begin pass=%d shader=%p vp=%.0f,%.0f,%.0f,%.0f\n", trace.pass,
            static_cast<void*>(shader), viewport.TopLeftX, viewport.TopLeftY, viewport.Width, viewport.Height);
        Release(shader);
        TraceStack("draw");
        ID3D11RenderTargetView* views[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
        context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, views, nullptr);
        for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
            if (views[i]) {
                D3D11_RENDER_TARGET_VIEW_DESC d{};
                views[i]->GetDesc(&d);
                Log("trace: output pass=%d slot=%u r%d viewDimension=%d format=%d\n", trace.pass, i,
                    TraceView(views[i]), static_cast<int>(d.ViewDimension), static_cast<int>(d.Format));
            }
            Release(views[i]);
        }
        ID3D11ShaderResourceView* inputs[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT]{};
        context->PSGetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, inputs);
        for (UINT i = 0; i < D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT; ++i) {
            if (inputs[i]) {
                D3D11_SHADER_RESOURCE_VIEW_DESC d{};
                inputs[i]->GetDesc(&d);
                Log("trace: input pass=%d slot=%u r%d viewDimension=%d format=%d\n", trace.pass, i,
                    TraceView(inputs[i]), static_cast<int>(d.ViewDimension), static_cast<int>(d.Format));
            }
            Release(inputs[i]);
        }
    }
    ++trace.draws;
    if (!fullscreenCandidate) trace.geometry = true;
}

// E015: save the bytes of the live functions that contain the given executable
// RVAs (function bounds from the registered unwind table). Read-only; the files
// are local diagnostic artifacts and must not be committed.
bool CopyGuarded(void* destination, const void* source, size_t bytes)
{
    __try { memcpy(destination, source, bytes); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

void DumpFunctions()
{
    static bool done = false;
    if (done || !census.options.dumpCount) return;
    done = true;
    const auto folder = CaptureFolder();
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    for (unsigned i = 0; i < census.options.dumpCount; ++i) {
        const DWORD64 rva = census.options.dumpRvas[i];
        DWORD64 imageBase = 0;
        const auto base = reinterpret_cast<DWORD64>(GetModuleHandleW(nullptr));
        const RUNTIME_FUNCTION* entry = RtlLookupFunctionEntry(base + rva, &imageBase, nullptr);
        if (!entry || imageBase != base || entry->EndAddress <= entry->BeginAddress ||
            entry->EndAddress - entry->BeginAddress > 0x20000) {
            Log("code: rva=%llX no usable function entry; nothing saved\n", rva);
            continue;
        }
        const size_t bytes = entry->EndAddress - entry->BeginAddress;
        std::vector<unsigned char> copy(bytes);
        if (!CopyGuarded(copy.data(), reinterpret_cast<const void*>(base + entry->BeginAddress), bytes)) {
            Log("code: rva=%llX read fault; nothing saved\n", rva);
            continue;
        }
        wchar_t name[96]{};
        swprintf_s(name, L"code-%lu-%08lX.bin", GetCurrentProcessId(), entry->BeginAddress);
        FILE* file{};
        if (_wfopen_s(&file, (folder / name).c_str(), L"wb") || !file) { Log("code: rva=%llX file refused\n", rva); continue; }
        fwrite(copy.data(), 1, bytes, file);
        fclose(file);
        Log("code: rva=%llX function begin=%lX end=%lX bytes=%zu saved file=%ls\n", rva, entry->BeginAddress, entry->EndAddress, bytes, name);
    }
    Log("code: dump complete\n");
}

void TraceAtPresent(ID3D11DeviceContext* context)
{
    if (trace.active) {
        TraceEndPass(context, "Present");
        for (int i = 0; i < trace.resources; ++i) TraceSnapshot(context, i, L"end-frame");
        Log("trace: FINISH event=%d presents=%ld passes=%d resources=%d snapshots=%d omitted=%d resourceDropped=%d snapshotsSkipped=%d\n", trace.event,
            presentCount.load(), trace.pass, trace.resources, trace.snapshots, trace.omitted, trace.resourceDropped, trace.snapshotsSkipped);
        for (auto*& texture : trace.textures) Release(texture);
        trace.active = false;
        DumpFunctions();
    }
    if (census.options.traceAfterMs && !trace.automaticDone &&
        GetTickCount() - trace.installedAt >= census.options.traceAfterMs) {
        traceRequested = true;
        trace.automaticDone = true;
    }
    if (census.options.traceMenuAfterMs && !trace.menuDone &&
        GetTickCount() - trace.installedAt >= census.options.traceMenuAfterMs) {
        traceRequested = true;
        trace.menuDone = true;
    }
    if (traceRequested.exchange(false)) {
        trace.active = true;
        ++trace.event;
        trace.pass = trace.resources = trace.snapshots = trace.omitted = 0;
        trace.resourceDropped = trace.snapshotsSkipped = 0;
        trace.draws = 0;
        trace.geometry = false;
        trace.mainSampleArmed = true;
        trace.mainSamples = 0;
        Log("trace: BEGIN event=%d nextPresent=%ld tick=%lu snapshotLimit=%u\n", trace.event,
            presentCount.load() + 1, GetTickCount(), census.options.traceMaxSnapshots);
    }
}

void TraceCopyBoundary(ID3D11DeviceContext* context, ID3D11Resource* destination, ID3D11Resource* source,
                       const D3D11_BOX* box)
{
    if (!trace.active || inProbe) return;
    const int src = TraceResource(source, true), dst = TraceResource(destination, true);
    if (src < 0 || dst < 0) return;
    D3D11_TEXTURE2D_DESC s{}, d{};
    trace.textures[src]->GetDesc(&s);
    trace.textures[dst]->GetDesc(&d);
    const UINT width = box ? box->right - box->left : s.Width;
    const UINT height = box ? box->bottom - box->top : s.Height;
    if (Typed(s.Format) != DXGI_FORMAT_R8G8B8A8_UNORM || Typed(d.Format) != DXGI_FORMAT_R8G8B8A8_UNORM ||
        width < census.options.captureMinWidth || height < census.options.captureMinHeight ||
        s.Width != d.Width || s.Height != d.Height) return;
    wchar_t tag[32]{};
    swprintf_s(tag, L"copy-dst%d", dst);
    Log("trace: fullsize-copy-boundary pass=%d src=r%d dst=r%d mainSamples=%d\n", trace.pass, src, dst, trace.mainSamples);
    TraceConstants(context, tag);
    for (int i = 0; i < trace.resources; ++i) if (i != dst) TraceSnapshot(context, i, tag);
    trace.mainSampleArmed = true;
}

void TraceCompute(ID3D11DeviceContext* context, UINT x, UINT y, UINT z)
{
    TraceEndPass(context, "Dispatch");
    if (!trace.active || inProbe) return;
    ++trace.pass;
    ID3D11ComputeShader* shader{};
    context->CSGetShader(&shader, nullptr, nullptr);
    Log("trace: begin pass=%d shader=%p vp=compute %ux%ux%u\n", trace.pass, static_cast<void*>(shader), x, y, z);
    Release(shader);
    ID3D11ShaderResourceView* inputs[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT]{};
    context->CSGetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, inputs);
    for (UINT i = 0; i < D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT; ++i) {
        if (inputs[i]) {
            D3D11_SHADER_RESOURCE_VIEW_DESC d{};
            inputs[i]->GetDesc(&d);
            Log("trace: input pass=%d slot=%u r%d viewDimension=%d format=%d\n", trace.pass, i,
                TraceView(inputs[i]), static_cast<int>(d.ViewDimension), static_cast<int>(d.Format));
        }
        Release(inputs[i]);
    }
    ID3D11UnorderedAccessView* outputs[D3D11_PS_CS_UAV_REGISTER_COUNT]{};
    context->CSGetUnorderedAccessViews(0, D3D11_PS_CS_UAV_REGISTER_COUNT, outputs);
    for (UINT i = 0; i < D3D11_PS_CS_UAV_REGISTER_COUNT; ++i) {
        if (outputs[i]) {
            D3D11_UNORDERED_ACCESS_VIEW_DESC d{};
            outputs[i]->GetDesc(&d);
            Log("trace: output pass=%d slot=%u r%d viewDimension=%d format=%d\n", trace.pass, i,
                TraceView(outputs[i]), static_cast<int>(d.ViewDimension), static_cast<int>(d.Format));
        }
        Release(outputs[i]);
    }
    Log("trace: end pass=%d draws=0 geometry=1 reason=Dispatch\n", trace.pass);
}

// Table index of the texture behind a view; adds it on first sight. -1 when the table is full.
int TargetIndex(ID3D11View* view, bool depth)
{
    if (!view) return -1;
    ID3D11Resource* resource{};
    view->GetResource(&resource);
    if (!resource) return -1;
    CensusFrame& frame = census.frame;
    const auto id = reinterpret_cast<std::uintptr_t>(resource);
    int index = -1;
    for (int i = 0; i < frame.targetCount; ++i)
        if (frame.targets[i].id == id) { index = i; break; }
    if (index < 0) {
        if (frame.targetCount >= censusMaxTargets) {
            ++frame.targetsDropped;
        } else {
            index = frame.targetCount++;
            CensusTarget& target = frame.targets[index];
            target = {};
            target.id = id;
            target.depth = depth;
            target.backBuffer = id == census.backBuffer;
            ID3D11Texture2D* texture{};
            if (SUCCEEDED(resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&texture))) && texture) {
                D3D11_TEXTURE2D_DESC description{};
                texture->GetDesc(&description);
                target.width = description.Width;
                target.height = description.Height;
                target.format = static_cast<int>(description.Format);
                target.samples = description.SampleDesc.Count;
                if (census.holding && !depth) census.held[index] = texture;   // released at the next Present
                else texture->Release();
            }
        }
    }
    resource->Release();
    return index;
}

void TrackTargets(UINT count, ID3D11RenderTargetView* const* views, ID3D11DepthStencilView* depth, bool countBind)
{
    census.boundCount = 0;
    for (UINT i = 0; i < count && i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
        if (!views || !views[i]) continue;
        const int index = TargetIndex(views[i], false);
        census.boundIndex[census.boundCount++] = index;
        if (index >= 0 && countBind) ++census.frame.targets[index].binds;
    }
    census.depthIndex = TargetIndex(depth, true);
    if (census.depthIndex >= 0 && countBind) ++census.frame.targets[census.depthIndex].binds;
}

// Reads the current binding back from the context (after command lists and at frame start).
void SeedTargets(ID3D11DeviceContext* context)
{
    ID3D11RenderTargetView* views[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
    ID3D11DepthStencilView* depth{};
    context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, views, &depth);
    TrackTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, views, depth, false);
    for (auto& view : views) Release(view);
    Release(depth);
}

// Only the immediate context of the game carries the shadow table, so `self` is always that context.
inline bool Counted(ID3D11DeviceContext*) { return !inProbe; }

inline void CountDraw()
{
    CensusFrame& frame = census.frame;
    ++frame.draws;
    frame.drawThread = GetCurrentThreadId();
    if (census.boundCount == 0) {
        if (census.depthIndex >= 0) ++frame.targets[census.depthIndex].draws;
        else ++frame.drawsNoTarget;
        return;
    }
    for (int i = 0; i < census.boundCount; ++i)
        if (census.boundIndex[i] >= 0) ++frame.targets[census.boundIndex[i]].draws;
}

void STDMETHODCALLTYPE HookDrawIndexed(ID3D11DeviceContext* self, UINT a, UINT b, INT c)
{
    TraceDraw(self, a <= 6);
    CountDraw();
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, INT)>(slotDrawIndexed)(self, a, b, c);
}
void STDMETHODCALLTYPE HookDraw(ID3D11DeviceContext* self, UINT a, UINT b)
{
    TraceDraw(self, a <= 6);
    CountDraw();
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT)>(slotDraw)(self, a, b);
}
void STDMETHODCALLTYPE HookDrawIndexedInstanced(ID3D11DeviceContext* self, UINT a, UINT b, UINT c, INT d, UINT e)
{
    TraceDraw(self, a <= 6 && b == 1);
    CountDraw();
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, INT, UINT)>(slotDrawIndexedInstanced)(self, a, b, c, d, e);
}
void STDMETHODCALLTYPE HookDrawInstanced(ID3D11DeviceContext* self, UINT a, UINT b, UINT c, UINT d)
{
    TraceDraw(self, a <= 6 && b == 1);
    CountDraw();
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, UINT)>(slotDrawInstanced)(self, a, b, c, d);
}
void STDMETHODCALLTYPE HookDrawAuto(ID3D11DeviceContext* self)
{
    TraceDraw(self, false);
    CountDraw();
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*)>(slotDrawAuto)(self);
}
void STDMETHODCALLTYPE HookDrawIndexedInstancedIndirect(ID3D11DeviceContext* self, ID3D11Buffer* buffer, UINT offset)
{
    TraceDraw(self, false);
    CountDraw();
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Buffer*, UINT)>(slotDrawIndexedInstancedIndirect)(self, buffer, offset);
}
void STDMETHODCALLTYPE HookDrawInstancedIndirect(ID3D11DeviceContext* self, ID3D11Buffer* buffer, UINT offset)
{
    TraceDraw(self, false);
    CountDraw();
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Buffer*, UINT)>(slotDrawInstancedIndirect)(self, buffer, offset);
}
void STDMETHODCALLTYPE HookDispatch(ID3D11DeviceContext* self, UINT a, UINT b, UINT c)
{
    TraceCompute(self, a, b, c);
    if (Counted(self)) ++census.frame.dispatches;
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT)>(slotDispatch)(self, a, b, c);
}
void STDMETHODCALLTYPE HookSetTargets(ID3D11DeviceContext* self, UINT count, ID3D11RenderTargetView* const* views,
                                      ID3D11DepthStencilView* depth)
{
    TraceEndPass(self, "OMSetRenderTargets");
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*)>(slotSetTargets)(
        self, count, views, depth);
    if (!Counted(self)) return;
    ++census.frame.setTargets;
    TrackTargets(count, views, depth, true);
}
void STDMETHODCALLTYPE HookSetTargetsAndUav(ID3D11DeviceContext* self, UINT count, ID3D11RenderTargetView* const* views,
                                            ID3D11DepthStencilView* depth, UINT uavStart, UINT uavCount,
                                            ID3D11UnorderedAccessView* const* uavs, const UINT* initialCounts)
{
    TraceEndPass(self, "OMSetRenderTargetsAndUAV");
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*, UINT, UINT,
                                  ID3D11UnorderedAccessView* const*, const UINT*)>(slotSetTargetsAndUav)(
        self, count, views, depth, uavStart, uavCount, uavs, initialCounts);
    if (!Counted(self)) return;
    ++census.frame.setTargets;
    if (count != D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL) TrackTargets(count, views, depth, true);
}
void STDMETHODCALLTYPE HookClearTarget(ID3D11DeviceContext* self, ID3D11RenderTargetView* view, const FLOAT colour[4])
{
    TraceEndPass(self, "ClearRenderTargetView");
    if (Counted(self)) {
        ++census.frame.clears;
        const int index = TargetIndex(view, false);
        if (index >= 0) ++census.frame.targets[index].clears;
    }
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11RenderTargetView*, const FLOAT[4])>(slotClearTarget)(self, view, colour);
}
inline void CountBackWrite(ID3D11Resource* destination, ID3D11Resource* source)
{
    if (!census.backBuffer || reinterpret_cast<std::uintptr_t>(destination) != census.backBuffer) return;
    ++census.frame.copiesToBack;
    census.frame.backCopySource = reinterpret_cast<std::uintptr_t>(source);
}
void STDMETHODCALLTYPE HookCopyRegion(ID3D11DeviceContext* self, ID3D11Resource* destination, UINT a, UINT b, UINT c, UINT d,
                                      ID3D11Resource* source, UINT e, const D3D11_BOX* box)
{
    TraceEndPass(self, "CopySubresourceRegion");
    if (trace.active && !inProbe) Log("trace: copy-region pass=%d r%d -> r%d srcSub=%u dstSub=%u\n", trace.pass,
        TraceResource(source, true), TraceResource(destination, true), e, a);
    if (trace.active && !inProbe) Log("trace: copy-box dstXYZ=%u,%u,%u box=%s %u,%u,%u -> %u,%u,%u\n", b, c, d,
        box ? "explicit" : "entire-source", box ? box->left : 0, box ? box->top : 0, box ? box->front : 0,
        box ? box->right : 0, box ? box->bottom : 0, box ? box->back : 0);
    TraceCopyBoundary(self, destination, source, box);
    if (Counted(self)) { ++census.frame.copies; CountBackWrite(destination, source); }
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT, UINT, UINT, UINT, ID3D11Resource*, UINT,
                                  const D3D11_BOX*)>(slotCopyRegion)(self, destination, a, b, c, d, source, e, box);
}
void STDMETHODCALLTYPE HookCopyResource(ID3D11DeviceContext* self, ID3D11Resource* destination, ID3D11Resource* source)
{
    TraceEndPass(self, "CopyResource");
    if (trace.active && !inProbe) Log("trace: copy pass=%d r%d -> r%d\n", trace.pass,
        TraceResource(source, true), TraceResource(destination, true));
    if (trace.active && !inProbe) TraceStack("copy");
    DecalFixOnCopy();
    if (Counted(self)) { ++census.frame.copies; CountBackWrite(destination, source); }
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, ID3D11Resource*)>(slotCopyResource)(self, destination, source);
}
void STDMETHODCALLTYPE HookResolve(ID3D11DeviceContext* self, ID3D11Resource* destination, UINT a, ID3D11Resource* source, UINT b,
                                   DXGI_FORMAT format)
{
    if (Counted(self)) { ++census.frame.resolves; CountBackWrite(destination, source); }
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT, ID3D11Resource*, UINT, DXGI_FORMAT)>(slotResolve)(
        self, destination, a, source, b, format);
}
void STDMETHODCALLTYPE HookExecuteList(ID3D11DeviceContext* self, ID3D11CommandList* list, BOOL restore)
{
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11CommandList*, BOOL)>(slotExecuteList)(self, list, restore);
    if (!Counted(self)) return;
    ++census.frame.executeLists;
    SeedTargets(self);
}
void STDMETHODCALLTYPE HookClearState(ID3D11DeviceContext* self)
{
    TraceEndPass(self, "ClearState");
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*)>(slotClearState)(self);
    if (!Counted(self)) return;
    ++census.frame.clearStates;
    census.boundCount = 0;
    census.depthIndex = -1;
}
template <class F> void* Erase(F function) { return reinterpret_cast<void*>(function); }
void STDMETHODCALLTYPE HookPSResources(ID3D11DeviceContext* self, UINT start, UINT count, ID3D11ShaderResourceView* const* views)
{
    TraceEndPass(self, "PSSetShaderResources");
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, ID3D11ShaderResourceView* const*)>(slotPSResources)(
        self, start, count, views);
}
void STDMETHODCALLTYPE HookPSShader(ID3D11DeviceContext* self, ID3D11PixelShader* shader,
                                   ID3D11ClassInstance* const* classes, UINT count)
{
    TraceEndPass(self, "PSSetShader");
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11PixelShader*, ID3D11ClassInstance* const*, UINT)>(slotPSShader)(
        self, shader, classes, count);
}
struct HookEntry { int slot; void* hook; };
const HookEntry hookEntries[] = {
    {slotPSResources, Erase(&HookPSResources)}, {slotPSShader, Erase(&HookPSShader)},
    {slotDrawIndexed, Erase(&HookDrawIndexed)}, {slotDraw, Erase(&HookDraw)},
    {slotDrawIndexedInstanced, Erase(&HookDrawIndexedInstanced)}, {slotDrawInstanced, Erase(&HookDrawInstanced)},
    {slotSetTargets, Erase(&HookSetTargets)}, {slotSetTargetsAndUav, Erase(&HookSetTargetsAndUav)},
    {slotDrawAuto, Erase(&HookDrawAuto)}, {slotDrawIndexedInstancedIndirect, Erase(&HookDrawIndexedInstancedIndirect)},
    {slotDrawInstancedIndirect, Erase(&HookDrawInstancedIndirect)}, {slotDispatch, Erase(&HookDispatch)},
    {slotCopyRegion, Erase(&HookCopyRegion)}, {slotCopyResource, Erase(&HookCopyResource)},
    {slotClearTarget, Erase(&HookClearTarget)}, {slotResolve, Erase(&HookResolve)},
    {slotExecuteList, Erase(&HookExecuteList)}, {slotClearState, Erase(&HookClearState)}};

// Fills shadowTable with pass-through thunks for the runtime table at `offset` inside the
// context object, then puts `entries` into their slots. Returns a refusal reason or nullptr.
// Writes nothing into the context object; the caller switches its vtable pointer.
const char* BuildShadowTable(ID3D11DeviceContext* context, const HookEntry* entries, size_t count, int& badSlot)
{
    void** table = *reinterpret_cast<void***>(context);
    const std::ptrdiff_t offset = reinterpret_cast<const char*>(table) - reinterpret_cast<const char*>(context);
    const char* refusal = nullptr;
    badSlot = -1;
    if (offset <= 0 || offset > 4096) refusal = "function table is not inside the context object";
    for (size_t i = 0; i < count && !refusal; ++i)
        if (!PointsInto(table[entries[i].slot], L"d3d11.dll")) { refusal = "a hooked slot does not point into d3d11.dll"; badSlot = entries[i].slot; }
    std::uint8_t* thunks{};
    if (!refusal) {
        thunks = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, shadowSlots * 8, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        if (!thunks) refusal = "thunk page allocation failed";
    }
    if (!refusal) {
        for (int slot = 0; slot < shadowSlots; ++slot) {
            std::uint8_t* code = thunks + slot * 8;
            const std::int32_t displacement = static_cast<std::int32_t>(offset + slot * 8);
            code[0] = 0xFF; code[1] = 0xA1;                 // jmp qword ptr [rcx + disp32]
            std::memcpy(code + 2, &displacement, 4);
            code[6] = code[7] = 0xCC;
            shadowTable[slot] = code;
        }
        DWORD old{};
        if (!VirtualProtect(thunks, shadowSlots * 8, PAGE_EXECUTE_READ, &old)) refusal = "thunk page protection failed";
        else FlushInstructionCache(GetCurrentProcess(), thunks, shadowSlots * 8);
    }
    if (refusal) return refusal;
    for (size_t i = 0; i < count; ++i) shadowTable[entries[i].slot] = entries[i].hook;
    innerTable = table;
    return nullptr;
}

void InstallCensus(ID3D11DeviceContext* context)
{
    void** table = *reinterpret_cast<void***>(context);
    const std::ptrdiff_t offset = reinterpret_cast<const char*>(table) - reinterpret_cast<const char*>(context);
    int badSlot = -1;
    if (const char* refusal = BuildShadowTable(context, hookEntries, sizeof hookEntries / sizeof hookEntries[0], badSlot)) {
        census.refused = true;
        Log("census: REFUSED, %s (slot %d, table offset %lld); nothing changed\n", refusal, badSlot, static_cast<long long>(offset));
        return;
    }
    census.immediate = context;
    *reinterpret_cast<void***>(context) = shadowTable;   // the only write into the context object
    census.hooked = true;
    census.lastReport = census.lastCapture = GetTickCount();
    census.lastReportPresent = presentCount.load();
    trace.installedAt = GetTickCount();
    Log("census: installed on immediate context %p (type=%d, thread=%lu): shadow table with %d counting slots, runtime table "
        "at +%lld verified in d3d11.dll; every=%u ms x%u frames, target capture every %u ms\n",
        static_cast<void*>(context), static_cast<int>(context->GetType()), GetCurrentThreadId(),
        static_cast<int>(sizeof hookEntries / sizeof hookEntries[0]), static_cast<long long>(offset), census.options.everyMs,
        census.options.frames, census.options.captureEveryMs);
}

// ---------------------------------------------------------------------------
// N3: light hook path for the decal repair (D013) without the census. Same shadow
// table technique, but only three slots are hooked:
//   CopyResource                       — detects the decal pass (caller chain contains exe+0x107B087);
//   OMSetRenderTargets / ...AndUAVs    — restores the count once the engine zeroed it.
// Draws are not hooked. The restore only has to land between the zeroing at exe+0x107B0DB
// (end of the first eye's decal pass) and the count check at the start of the second
// eye's call to exe+0x107AF90. The second eye's G-buffer fill binds its render targets
// in between, so the next OMSetRenderTargets* after the zeroing is always early enough,
// and it is about two orders of magnitude rarer than draw calls. Present resets.
// ---------------------------------------------------------------------------
LightClient lightClient;   // D027: foveation (or none)
DrawClient drawClient;     // E036: interaction prompt draws (or none)
bool ownPresent{};         // inside our Present work: our own draws never reach the draw client
struct DecalLight {
    bool enabled{}, hooked{}, stopped{};
    ID3D11DeviceContext* immediate{};
    IDXGISwapChain* chain{};             // identity only
    long hookLost{}, setTargetCalls{}, copyCalls{};
} decalLight;

void STDMETHODCALLTYPE LightCopyResource(ID3D11DeviceContext* self, ID3D11Resource* destination, ID3D11Resource* source)
{
    ++decalLight.copyCalls;
    gpuprof::CensusCount(gpuprof::OpCopy);
    DecalFixOnCopy();
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, ID3D11Resource*)>(slotCopyResource)(self, destination, source);
}
void STDMETHODCALLTYPE LightSetTargets(ID3D11DeviceContext* self, UINT count, ID3D11RenderTargetView* const* views,
                                       ID3D11DepthStencilView* depth)
{
    ++decalLight.setTargetCalls;
    DecalFixTick();
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*)>(slotSetTargets)(
        self, count, views, depth);
    if (lightClient.targets) lightClient.targets(self, count, views, depth);
    if (drawClient.targets && !ownPresent) drawClient.targets(self, count, views, depth);
}
void STDMETHODCALLTYPE LightSetTargetsAndUav(ID3D11DeviceContext* self, UINT count, ID3D11RenderTargetView* const* views,
                                             ID3D11DepthStencilView* depth, UINT uavStart, UINT uavCount,
                                             ID3D11UnorderedAccessView* const* uavs, const UINT* initialCounts)
{
    ++decalLight.setTargetCalls;
    DecalFixTick();
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*, UINT, UINT,
                                  ID3D11UnorderedAccessView* const*, const UINT*)>(slotSetTargetsAndUav)(
        self, count, views, depth, uavStart, uavCount, uavs, initialCounts);
    if (lightClient.targets && count != D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL) lightClient.targets(self, count, views, depth);
    if (drawClient.targets && !ownPresent && count != D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL) drawClient.targets(self, count, views, depth);
}
// E036: draw client hooks. Pass-through unless the client asks to skip the draw.
void STDMETHODCALLTYPE LightPSResources(ID3D11DeviceContext* self, UINT start, UINT count, ID3D11ShaderResourceView* const* views)
{
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, ID3D11ShaderResourceView* const*)>(slotPSResources)(self, start, count, views);
    if (drawClient.psResources && !ownPresent) drawClient.psResources(start, count, views);
}
void STDMETHODCALLTYPE LightPSShader(ID3D11DeviceContext* self, ID3D11PixelShader* shader, ID3D11ClassInstance* const* classes, UINT count)
{
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11PixelShader*, ID3D11ClassInstance* const*, UINT)>(slotPSShader)(self, shader, classes, count);
    if (drawClient.psShader && !ownPresent) drawClient.psShader(shader);
    gpuprof::CensusShader(shader);
}
inline bool ClientSkips(ID3D11DeviceContext* self, const DrawCall& call) { return drawClient.draw && !ownPresent && drawClient.draw(self, call); }
inline void ClientAfter(ID3D11DeviceContext* self, const DrawCall& call) { if (drawClient.after && !ownPresent) drawClient.after(self, call); }
void STDMETHODCALLTYPE LightDrawIndexed(ID3D11DeviceContext* self, UINT a, UINT b, INT c)
{
    const DrawCall call{0, a, 1, b, c};
    gpuprof::CensusCount(gpuprof::OpDraw);
    if (ClientSkips(self, call)) return;
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, INT)>(slotDrawIndexed)(self, a, b, c);
    ClientAfter(self, call);
}
void STDMETHODCALLTYPE LightDraw(ID3D11DeviceContext* self, UINT a, UINT b)
{
    const DrawCall call{1, a, 1, b, 0};
    gpuprof::CensusCount(gpuprof::OpDraw);
    if (ClientSkips(self, call)) return;
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT)>(slotDraw)(self, a, b);
    ClientAfter(self, call);
}
void STDMETHODCALLTYPE LightDrawIndexedInstanced(ID3D11DeviceContext* self, UINT a, UINT b, UINT c, INT d, UINT e)
{
    const DrawCall call{2, a, b, c, d};
    gpuprof::CensusCount(gpuprof::OpDraw);
    if (ClientSkips(self, call)) return;
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, INT, UINT)>(slotDrawIndexedInstanced)(self, a, b, c, d, e);
    ClientAfter(self, call);
}
void STDMETHODCALLTYPE LightDrawInstanced(ID3D11DeviceContext* self, UINT a, UINT b, UINT c, UINT d)
{
    const DrawCall call{3, a, b, c, 0};
    gpuprof::CensusCount(gpuprof::OpDraw);
    if (ClientSkips(self, call)) return;
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, UINT)>(slotDrawInstanced)(self, a, b, c, d);
    ClientAfter(self, call);
}
void STDMETHODCALLTYPE LightDrawAuto(ID3D11DeviceContext* self)
{
    const DrawCall call{4, 0, 1, 0, 0};
    gpuprof::CensusCount(gpuprof::OpDraw);
    if (ClientSkips(self, call)) return;
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*)>(slotDrawAuto)(self);
    ClientAfter(self, call);
}
void STDMETHODCALLTYPE LightDrawIndexedInstancedIndirect(ID3D11DeviceContext* self, ID3D11Buffer* buffer, UINT offset)
{
    const DrawCall call{5, 0, 0, offset, 0};
    gpuprof::CensusCount(gpuprof::OpDraw);
    if (ClientSkips(self, call)) return;
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Buffer*, UINT)>(slotDrawIndexedInstancedIndirect)(self, buffer, offset);
    ClientAfter(self, call);
}
void STDMETHODCALLTYPE LightDrawInstancedIndirect(ID3D11DeviceContext* self, ID3D11Buffer* buffer, UINT offset)
{
    const DrawCall call{6, 0, 0, offset, 0};
    gpuprof::CensusCount(gpuprof::OpDraw);
    if (ClientSkips(self, call)) return;
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Buffer*, UINT)>(slotDrawInstancedIndirect)(self, buffer, offset);
    ClientAfter(self, call);
}
// D027: viewport changes re-apply the client's per-viewport state (NVAPI shading rates).
constexpr int slotSetViewports = 44;
void STDMETHODCALLTYPE LightSetViewports(ID3D11DeviceContext* self, UINT count, const D3D11_VIEWPORT* viewports)
{
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, const D3D11_VIEWPORT*)>(slotSetViewports)(self, count, viewports);
    if (lightClient.viewports) lightClient.viewports(self, count, viewports);
}
// E021: which Map calls block the render thread, and for how long. Timing only;
// the call and its arguments are passed through unchanged.
constexpr int slotMapCall = 14;
struct SlowMap {
    ID3D11Resource* resource{};   // identity only
    long calls{};
    double totalMs{}, maxMs{};
    UINT mapType{}, mapFlags{};
};
// D017: opt-in non-blocking occlusion readback. The engine maps a small R32F staging
// texture for reading every eye render and waits for the GPU. With ReadbackNoWait the
// same Map is first tried with DO_NOT_WAIT; when the GPU has not finished, the caller
// gets the previous content of that same texture from a private copy instead of waiting,
// and the matching Unmap is swallowed. Only 256x128 R32F staging textures mapped for
// read are touched; everything else passes through unchanged.
constexpr int slotUnmapCall = 15;
struct ReadbackSlot {
    ID3D11Resource* resource{};   // identity only
    std::vector<unsigned char> copy;
    UINT rowPitch{}, depthPitch{};
    bool valid{}, served{};
    int staleStreak{};   // E054: consecutive frames served from the copy
    UINT rows{128};      // E056: 128 (occlusion depth) or 32 (small RGBA8 readback)
    int maxStale{2};     // E054: 2 for occlusion depth; E056: 8 for the small RGBA8 readback
    bool tiny{};
};
struct ReadbackState {
    bool enabled{}, tinyEnabled{};
    int tinyMaxStale{8};   // E059: ReadbackSmallMaxStale (forced 8-12 ms waits = frame spikes, L2 e59-c90-fix)
    ReadbackSlot slots[8];
    long fresh{}, stale{}, blocked{}, forced{};
    long tinyFresh{}, tinyStale{}, tinyForced{};
    // E056 ReadbackDepthMode: 0 = E054 (max 2 stale, then wait), 1 = never wait (D017 as first built), 2 = never wait and
    // hand the engine a constant depth (ReadbackDepthFar) = nothing occluded by this readback.
    int depthMode{};
    float farValue{1.f};
    float winMin{1e30f}, winMax{-1e30f};
    float top{}, bottom{};   // last fresh sample at the top row (sky outdoors) and the bottom row (ground)
} readback;

void NoteDepth(ReadbackSlot* slot)
{
    if (slot->tiny) return;
    const size_t floatsPerRow = slot->rowPitch / 4;
    for (UINT y = 0; y < slot->rows; ++y) {
        const float* row = reinterpret_cast<const float*>(slot->copy.data()) + y * floatsPerRow;
        for (UINT x = 0; x < 256; ++x) { const float v = row[x]; if (v < readback.winMin) readback.winMin = v; if (v > readback.winMax) readback.winMax = v; }
    }
    readback.top = reinterpret_cast<const float*>(slot->copy.data())[2 * floatsPerRow + 128];
    readback.bottom = reinterpret_cast<const float*>(slot->copy.data())[(slot->rows - 3) * floatsPerRow + 128];
    if (readback.depthMode == 2)
        for (UINT y = 0; y < slot->rows; ++y) {
            float* row = reinterpret_cast<float*>(slot->copy.data()) + y * floatsPerRow;
            for (UINT x = 0; x < 256; ++x) row[x] = readback.farValue;
        }
}

// 1 = the engine's 256x128 R32F occlusion depth readback; 2 = (E056, ReadbackNoWaitSmall) the two alternating 32x32
// RGBA8 staging textures (E022: unidentified, 6-10 ms blocking per map in L4 play6 at 2672x2728); 0 = other.
int ReadbackKind(ID3D11Resource* resource)
{
    D3D11_RESOURCE_DIMENSION dimension{};
    resource->GetType(&dimension);
    if (dimension != D3D11_RESOURCE_DIMENSION_TEXTURE2D) return 0;
    D3D11_TEXTURE2D_DESC d{};
    static_cast<ID3D11Texture2D*>(resource)->GetDesc(&d);
    if (d.Usage != D3D11_USAGE_STAGING || d.MipLevels != 1 || d.ArraySize != 1) return 0;
    if (d.Width == 256 && d.Height == 128 && d.Format == DXGI_FORMAT_R32_FLOAT) return 1;
    if (readback.tinyEnabled && d.Width == 32 && d.Height == 32 && d.Format == DXGI_FORMAT_R8G8B8A8_UNORM) return 2;
    return 0;
}

struct MapStats {
    long calls{}, slowCalls{};
    double totalMs{}, maxMs{};
    SlowMap slow[8];
    LARGE_INTEGER frequency{};
} mapStats;

HRESULT STDMETHODCALLTYPE LightMap(ID3D11DeviceContext* self, ID3D11Resource* resource, UINT subresource, D3D11_MAP type,
                                   UINT flags, D3D11_MAPPED_SUBRESOURCE* mapped)
{
    // The game maps dynamic buffers thousands of times per frame; only read maps can wait for the GPU,
    // so only those are timed or considered for the readback path.
    if (type != D3D11_MAP_READ && type != D3D11_MAP_READ_WRITE) {
        ++mapStats.calls;
        return Real<HRESULT(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT, D3D11_MAP, UINT,
                                                D3D11_MAPPED_SUBRESOURCE*)>(slotMapCall)(self, resource, subresource, type, flags, mapped);
    }
    if (!mapStats.frequency.QuadPart) QueryPerformanceFrequency(&mapStats.frequency);
    LARGE_INTEGER before{}, after{};
    QueryPerformanceCounter(&before);
    const auto real = Real<HRESULT(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT, D3D11_MAP, UINT,
                                                       D3D11_MAPPED_SUBRESOURCE*)>(slotMapCall);
    HRESULT result = E_FAIL;
    bool handled = false;
    if (readback.enabled && type == D3D11_MAP_READ && flags == 0 && subresource == 0 && resource && mapped) {
        ReadbackSlot* slot{};
        for (auto& entry : readback.slots) if (entry.resource == resource) { slot = &entry; break; }
        if (!slot)
            if (const int kind = ReadbackKind(resource))
                for (auto& entry : readback.slots)
                    if (!entry.resource) {
                        slot = &entry; slot->resource = resource;
                        slot->tiny = kind == 2; slot->rows = kind == 2 ? 32 : 128;
                slot->maxStale = kind == 2 ? readback.tinyMaxStale : readback.depthMode == 0 ? 2 : 1 << 30;
                        break;
                    }
        if (slot) {
            result = real(self, resource, subresource, type, D3D11_MAP_FLAG_DO_NOT_WAIT, mapped);
            if (SUCCEEDED(result) && mapped->pData) {
                const size_t bytes = static_cast<size_t>(mapped->RowPitch) * slot->rows;
                if (slot->copy.size() != bytes) slot->copy.resize(bytes);
                memcpy(slot->copy.data(), mapped->pData, bytes);
                slot->rowPitch = mapped->RowPitch;
                slot->depthPitch = mapped->DepthPitch;
                slot->valid = true;
                slot->staleStreak = 0;
                NoteDepth(slot);
                if (!slot->tiny && readback.depthMode == 2) { mapped->pData = slot->copy.data(); }   // the engine reads the constant
                ++(slot->tiny ? readback.tinyFresh : readback.fresh);
                handled = true;
            } else if (result == DXGI_ERROR_WAS_STILL_DRAWING && slot->valid && slot->staleStreak >= slot->maxStale) {
                // E054: at most two frames from the copy. L4 play5 (115 % resolution): 85 % of the maps were stale and objects
                // disappeared also in the centre (the occlusion test used depth many frames old). Wait for this one.
                result = real(self, resource, subresource, type, 0, mapped);
                if (SUCCEEDED(result) && mapped->pData) {
                    const size_t bytes = static_cast<size_t>(mapped->RowPitch) * slot->rows;
                    if (slot->copy.size() != bytes) slot->copy.resize(bytes);
                    memcpy(slot->copy.data(), mapped->pData, bytes);
                    slot->rowPitch = mapped->RowPitch; slot->depthPitch = mapped->DepthPitch;
                }
                slot->staleStreak = 0;
                ++(slot->tiny ? readback.tinyForced : readback.forced);
                handled = true;
            } else if (result == DXGI_ERROR_WAS_STILL_DRAWING && slot->valid) {
                mapped->pData = slot->copy.data();
                mapped->RowPitch = slot->rowPitch;
                mapped->DepthPitch = slot->depthPitch;
                slot->served = true;
                ++slot->staleStreak;
                ++(slot->tiny ? readback.tinyStale : readback.stale);
                result = S_OK;
                handled = true;
            } else {
                ++readback.blocked;   // nothing to serve yet: wait exactly as the game asked
            }
        }
    }
    if (!handled) result = real(self, resource, subresource, type, flags, mapped);
    QueryPerformanceCounter(&after);
    const double ms = (after.QuadPart - before.QuadPart) * 1000.0 / mapStats.frequency.QuadPart;
    ++mapStats.calls;
    mapStats.totalMs += ms;
    if (ms > mapStats.maxMs) mapStats.maxMs = ms;
    if (ms >= 0.3) {
        ++mapStats.slowCalls;
        SlowMap* slot{};
        for (auto& entry : mapStats.slow) if (entry.resource == resource) { slot = &entry; break; }
        if (!slot) for (auto& entry : mapStats.slow) if (!entry.resource) { slot = &entry; break; }
        if (slot) {
            slot->resource = resource;
            ++slot->calls;
            slot->totalMs += ms;
            if (ms > slot->maxMs) slot->maxMs = ms;
            slot->mapType = static_cast<UINT>(type);
            slot->mapFlags = flags;
        }
    }
    return result;
}

void STDMETHODCALLTYPE LightUnmap(ID3D11DeviceContext* self, ID3D11Resource* resource, UINT subresource)
{
    if (readback.enabled)
        for (auto& entry : readback.slots)
            if (entry.resource == resource && entry.served) { entry.served = false; return; }   // it was never really mapped
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT)>(slotUnmapCall)(self, resource, subresource);
}

// Runs at Present on the context owner. A resource identity may be stale by then, so the description is guarded.
bool DescribeMapped(ID3D11Resource* resource, char* text, size_t capacity)
{
    __try {
        D3D11_RESOURCE_DIMENSION dimension{};
        resource->GetType(&dimension);
        if (dimension == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
            D3D11_TEXTURE2D_DESC d{};
            static_cast<ID3D11Texture2D*>(resource)->GetDesc(&d);
            sprintf_s(text, capacity, "tex2d %ux%u fmt=%d mips=%u usage=%d bind=0x%X cpu=0x%X", d.Width, d.Height,
                      static_cast<int>(d.Format), d.MipLevels, static_cast<int>(d.Usage), d.BindFlags, d.CPUAccessFlags);
        } else if (dimension == D3D11_RESOURCE_DIMENSION_BUFFER) {
            D3D11_BUFFER_DESC d{};
            static_cast<ID3D11Buffer*>(resource)->GetDesc(&d);
            sprintf_s(text, capacity, "buffer bytes=%u usage=%d bind=0x%X cpu=0x%X", d.ByteWidth, static_cast<int>(d.Usage),
                      d.BindFlags, d.CPUAccessFlags);
        } else sprintf_s(text, capacity, "dimension=%d", static_cast<int>(dimension));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void MapStatsReport()
{
    if (!mapStats.calls) return;
    Log("map: calls=%ld totalMs=%.1f maxMs=%.2f slow(>=0.3ms)=%ld\n", mapStats.calls, mapStats.totalMs, mapStats.maxMs,
        mapStats.slowCalls);
    for (auto& entry : mapStats.slow) {
        if (!entry.resource) continue;
        char text[160] = "description unavailable";
        DescribeMapped(entry.resource, text, sizeof text);
        Log("map:   slow resource=%p calls=%ld totalMs=%.1f meanMs=%.2f maxMs=%.2f mapType=%u flags=0x%X %s\n",
            static_cast<void*>(entry.resource), entry.calls, entry.totalMs, entry.totalMs / entry.calls, entry.maxMs,
            entry.mapType, entry.mapFlags, text);
        entry = SlowMap{};
    }
    if (readback.enabled) {
        Log("readback: fresh=%ld stale=%ld blocked=%ld forced=%ld (no-wait occlusion readback, max 2 stale in a row)\n", readback.fresh, readback.stale, readback.blocked, readback.forced);
        if (readback.tinyEnabled)
            Log("readback-small: fresh=%ld stale=%ld forced=%ld (32x32 RGBA8 no-wait, max %d stale in a row, E056/E059)\n", readback.tinyFresh, readback.tinyStale, readback.tinyForced, readback.tinyMaxStale);
        if (readback.winMax >= readback.winMin)
            Log("readback-depth: mode=%d fresh min=%g max=%g top=%g bottom=%g (served far=%g in mode 2)\n", readback.depthMode, readback.winMin, readback.winMax, readback.top, readback.bottom, readback.farValue);
        readback.winMin = 1e30f; readback.winMax = -1e30f;
        readback.fresh = readback.stale = readback.blocked = readback.forced = 0;
        readback.tinyFresh = readback.tinyStale = readback.tinyForced = 0;
    }
    mapStats.calls = mapStats.slowCalls = 0;
    mapStats.totalMs = mapStats.maxMs = 0;
}

const HookEntry lightEntries[] = {
    {slotMapCall, Erase(&LightMap)},
    {slotUnmapCall, Erase(&LightUnmap)},
    {slotCopyResource, Erase(&LightCopyResource)},
    {slotSetTargets, Erase(&LightSetTargets)},
    {slotSetTargetsAndUav, Erase(&LightSetTargetsAndUav)},
    {slotSetViewports, Erase(&LightSetViewports)}};   // last: only with a light client (D027)
const HookEntry drawEntries[] = {   // E036: only with a draw client
    {slotPSResources, Erase(&LightPSResources)}, {slotPSShader, Erase(&LightPSShader)},
    {slotDrawIndexed, Erase(&LightDrawIndexed)}, {slotDraw, Erase(&LightDraw)},
    {slotDrawIndexedInstanced, Erase(&LightDrawIndexedInstanced)}, {slotDrawInstanced, Erase(&LightDrawInstanced)},
    {slotDrawAuto, Erase(&LightDrawAuto)}, {slotDrawIndexedInstancedIndirect, Erase(&LightDrawIndexedInstancedIndirect)},
    {slotDrawInstancedIndirect, Erase(&LightDrawInstancedIndirect)}};

// E061: census-only light hooks (GpuProfileCensus=1): counted, passed through unchanged.
void STDMETHODCALLTYPE LightDispatch(ID3D11DeviceContext* self, UINT a, UINT b, UINT c)
{
    gpuprof::CensusCount(gpuprof::OpDispatch);
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT)>(slotDispatch)(self, a, b, c);
}
void STDMETHODCALLTYPE LightCopyRegion(ID3D11DeviceContext* self, ID3D11Resource* destination, UINT a, UINT b, UINT c, UINT d,
                                       ID3D11Resource* source, UINT e, const D3D11_BOX* box)
{
    gpuprof::CensusCount(gpuprof::OpCopy);
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT, UINT, UINT, UINT, ID3D11Resource*, UINT, const D3D11_BOX*)>(
        slotCopyRegion)(self, destination, a, b, c, d, source, e, box);
}
void STDMETHODCALLTYPE LightResolve(ID3D11DeviceContext* self, ID3D11Resource* destination, UINT a, ID3D11Resource* source, UINT b,
                                    DXGI_FORMAT format)
{
    gpuprof::CensusCount(gpuprof::OpCopy);
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT, ID3D11Resource*, UINT, DXGI_FORMAT)>(slotResolve)(
        self, destination, a, source, b, format);
}
void STDMETHODCALLTYPE LightClearTarget(ID3D11DeviceContext* self, ID3D11RenderTargetView* view, const FLOAT colour[4])
{
    gpuprof::CensusCount(gpuprof::OpClear);
    Real<void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11RenderTargetView*, const FLOAT[4])>(slotClearTarget)(self, view, colour);
}
const HookEntry censusEntries[] = {
    {slotDispatch, Erase(&LightDispatch)}, {slotCopyRegion, Erase(&LightCopyRegion)},
    {slotResolve, Erase(&LightResolve)}, {slotClearTarget, Erase(&LightClearTarget)}};

// The engine intended the list to be empty after the frame; finish that if a pass is pending.
void DecalFixAbandon()
{
    if (decalFix.pending && decalFix.count) *decalFix.count = 0;
    decalFix.pending = false;
    decalFix.wanted = false;
}

// Runs inside Present, on the thread that owns the immediate context. Not used when the census runs.
void DecalLightAtPresent(IDXGISwapChain* chain)
{
    if (!decalLight.enabled || decalLight.stopped || census.enabled) return;
    if (decalLight.hooked && chain != decalLight.chain) {
        // A different swap chain may mean a new device; never touch a context we cannot vouch for.
        ID3D11Device* device{};
        ID3D11DeviceContext* context{};
        if (SUCCEEDED(chain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&device))) && device)
            device->GetImmediateContext(&context);
        const bool same = context == decalLight.immediate;
        Release(context);
        Release(device);
        if (!same) {
            decalLight.stopped = true;
            DecalFixAbandon();
            Log("decalfix: presenting chain %p uses another immediate context; light repair stopped\n", static_cast<void*>(chain));
            return;
        }
        decalLight.chain = chain;
    }
    if (decalLight.hooked) {
        // Per frame only a pointer compare; GetDevice/GetImmediateContext only when the chain changes.
        if (*reinterpret_cast<void***>(decalLight.immediate) != shadowTable) {
            ++decalLight.hookLost;
            Log("decalfix: light shadow table was replaced (%ld times so far); re-installed, this frame may be unrepaired\n",
                decalLight.hookLost);
            innerTable = *reinterpret_cast<void***>(decalLight.immediate);
            *reinterpret_cast<void***>(decalLight.immediate) = shadowTable;
        }
        DecalFixAtPresent();
        static DWORD lastCalls{};
        const DWORD now = GetTickCount();
        if (now - lastCalls >= 10000) {
            lastCalls = now;
            Log("decalfix: light hooked calls copy=%ld setTargets=%ld presents=%ld hookLost=%ld\n", decalLight.copyCalls,
                decalLight.setTargetCalls, presentCount.load(), decalLight.hookLost);
            MapStatsReport();
        }
        return;
    }
    ID3D11Device* device{};
    ID3D11DeviceContext* context{};
    if (SUCCEEDED(chain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&device))) && device) {
        device->GetImmediateContext(&context);
        if (context) {
            int badSlot = -1;
            std::vector<HookEntry> entries(lightEntries, lightEntries + sizeof lightEntries / sizeof lightEntries[0] - (lightClient.viewports ? 0 : 1));
            if (drawClient.draw) entries.insert(entries.end(), std::begin(drawEntries), std::end(drawEntries));
            if (gpuprof::CensusEnabled()) entries.insert(entries.end(), std::begin(censusEntries), std::end(censusEntries));
            if (const char* refusal = BuildShadowTable(context, entries.data(), entries.size(), badSlot)) {
                decalLight.stopped = true;
                DecalFixAbandon();
                Log("decalfix: light hooks REFUSED, %s (slot %d); nothing changed, repair off\n", refusal, badSlot);
            } else {
                decalFix.path = "light";
                decalLight.immediate = context;   // identity only; the game keeps the device alive
                decalLight.chain = chain;
                *reinterpret_cast<void***>(context) = shadowTable;   // the only write into the context object
                decalLight.hooked = true;
                if (lightClient.install) lightClient.install(device, context, chain);
                if (drawClient.install) drawClient.install(device, context);
                Log("decalfix: light hooks installed on immediate context %p (thread=%lu): CopyResource, OMSetRenderTargets, "
                    "OMSetRenderTargetsAndUnorderedAccessViews%s; no draw hooks, no census\n",
                    static_cast<void*>(context), GetCurrentThreadId(), lightClient.viewports ? ", RSSetViewports (foveation client)" : "");
                if (drawClient.draw) Log("decalfix: light path also hooks PSSetShaderResources, PSSetShader and Draw* (prompt draw client, E036)\n");
            }
        }
    }
    Release(context);
    Release(device);
}

void LogFrame(const CensusFrame& frame, const char* tag)
{
    Log("census: frame presents=%ld%s draws=%ld noTarget=%ld setTargets=%ld clears=%ld copies=%ld resolves=%ld toBack=%ld "
        "(src=%p) dispatch=%ld execLists=%ld%s clearStates=%ld hookLost=%ld | targets=%d dropped=%d "
        "drawThread=%lu presentThread=%lu\n",
        frame.presents, tag, frame.draws, frame.drawsNoTarget, frame.setTargets, frame.clears, frame.copies, frame.resolves,
        frame.copiesToBack, reinterpret_cast<void*>(frame.backCopySource), frame.dispatches, frame.executeLists,
        frame.executeLists ? "(UNDERCOUNT: draws inside command lists are not seen)" : "", frame.clearStates, frame.hookLost,
        frame.targetCount, frame.targetsDropped,
        frame.drawThread, frame.presentThread);
    int order[censusMaxTargets]{};
    for (int i = 0; i < frame.targetCount; ++i) {
        int j = i;
        while (j > 0 && frame.targets[order[j - 1]].draws < frame.targets[i].draws) { order[j] = order[j - 1]; --j; }
        order[j] = i;
    }
    constexpr int shown = 20;
    long restDraws = 0;
    for (int n = 0; n < frame.targetCount; ++n) {
        const CensusTarget& target = frame.targets[order[n]];
        if (n >= shown) { restDraws += target.draws; continue; }
        Log("census:   #%d tex=%p %ux%u fmt=%d samples=%u draws=%ld binds=%ld clears=%ld%s%s\n", n,
            reinterpret_cast<void*>(target.id), target.width, target.height, target.format, target.samples, target.draws,
            target.binds, target.clears, target.depth ? " DEPTH" : "", target.backBuffer ? " BACKBUFFER" : "");
    }
    if (frame.targetCount > shown) Log("census:   +%d more targets, %ld draws\n", frame.targetCount - shown, restDraws);
}

// Saves the busiest scene-sized colour targets of the frame that just ended.
void SaveHeldTargets(ID3D11Device* device, ID3D11DeviceContext* context)
{
    const CensusFrame& frame = census.frame;
    const int event = ++census.captureEvent;
    bool used[censusMaxTargets]{};
    for (int rank = 0; rank < 4; ++rank) {
        int best = -1;
        for (int i = 0; i < frame.targetCount; ++i) {
            const CensusTarget& target = frame.targets[i];
            if (used[i] || !census.held[i] || target.backBuffer || target.draws <= 0 ||
                target.width < census.options.captureMinWidth || target.height < census.options.captureMinHeight)
                continue;
            if (best < 0 || target.draws > frame.targets[best].draws) best = i;
        }
        if (best < 0) break;
        used[best] = true;
        const CensusTarget& target = frame.targets[best];
        wchar_t name[96]{};
        swprintf_s(name, L"target-%lu-%03d-r%d-%ux%u-f%d.bmp", GetCurrentProcessId(), event, rank, target.width, target.height,
                   target.format);
        const bool saved = SaveTexture(device, context, census.held[best], name);
        Log("census: target capture %d rank %d tex=%p draws=%ld %s %ls\n", event, rank, reinterpret_cast<void*>(target.id),
            target.draws, saved ? "saved" : "NOT saved", name);
    }
    for (auto& texture : census.held) Release(texture);
}

// Runs inside Present, on the thread that owns the immediate context.
void CensusAtPresent(IDXGISwapChain* chain)
{
    if (!census.enabled || census.refused) return;
    ID3D11Device* device{};
    ID3D11DeviceContext* context{};
    ID3D11Texture2D* back{};
    do {
        if (FAILED(chain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&device))) || !device) break;
        device->GetImmediateContext(&context);
        if (!context) break;
        if (!census.hooked) {
            InstallCensus(context);
            if (!census.hooked) break;
        } else {
            if (context != census.immediate) {
                census.refused = true;
                Log("census: presenting device's immediate context changed %p -> %p; census stopped\n",
                    static_cast<void*>(census.immediate), static_cast<void*>(context));
                break;
            }
            if (*reinterpret_cast<void***>(context) != shadowTable) {   // would mean missed calls: say so, restore
                ++census.hookLost;
                Log("census: shadow table was replaced (%ld times so far); counts of this frame are incomplete\n", census.hookLost);
                innerTable = *reinterpret_cast<void***>(context);
                *reinterpret_cast<void***>(context) = shadowTable;
            }
            DecalFixAtPresent();
            TraceAtPresent(context);
            CensusFrame& frame = census.frame;
            frame.presents = presentCount.load();
            frame.presentThread = GetCurrentThreadId();
            frame.hookLost = census.hookLost;
            const DWORD now = GetTickCount();
            const bool complete = ++census.framesSinceHook >= 2;   // the first frame after patching is partial
            if (complete) {
                AcquireSRWLockExclusive(&lastLock);
                lastFrame = frame;
                ReleaseSRWLockExclusive(&lastLock);
                haveLast = true;
                if (census.options.everyMs && now - census.lastReport >= census.options.everyMs) {
                    const DWORD elapsed = now - census.lastReport;
                    const long frames = frame.presents - census.lastReportPresent;
                    Log("perf: tick=%lu elapsedMs=%lu presents=%ld frames=%ld presentFps=%.3f (includes diagnostic overhead)\n",
                        now, elapsed, frame.presents, frames, frames * 1000.0 / elapsed);
                    census.lastReportPresent = frame.presents;
                    census.lastReport = now;
                    census.reportLeft = static_cast<int>(census.options.frames);
                }
                const int asked = requestedFrames.exchange(0);
                if (asked > census.reportLeft) census.reportLeft = asked;
                if (census.holding) LogFrame(frame, " CAPTURED");
                else if (census.reportLeft > 0) { LogFrame(frame, ""); --census.reportLeft; }
            }
            if (census.holding) {
                SaveHeldTargets(device, context);
                census.holding = false;
            }
            if (census.options.captureEveryMs && now - census.lastCapture >= census.options.captureEveryMs) {
                census.lastCapture = now;
                requestedCapture = true;
            }
            if (complete && requestedCapture.exchange(false)) census.holding = true;
        }
        census.frame = {};
        census.backBuffer = 0;
        if (SUCCEEDED(chain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back))) && back)
            census.backBuffer = reinterpret_cast<std::uintptr_t>(static_cast<ID3D11Resource*>(back));
        SeedTargets(context);
    } while (false);
    Release(back);
    Release(context);
    Release(device);
}

void DescribeAtPresent(IDXGISwapChain* chain, UINT syncInterval, UINT flags)
{
    const DWORD now = GetTickCount();
    if (!describeMs || (lastDescription && now - lastDescription < describeMs)) return;
    lastDescription = now;
    ID3D11Device* device{};
    ID3D11DeviceContext* context{};
    if (FAILED(chain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&device)))) return;
    device->GetImmediateContext(&context);
    Log("describe: tick=%lu present=%ld sync=%u flags=0x%x device=%p\n", now, presentCount.load(),
        syncInterval, flags, static_cast<void*>(device));
    auto describe = [](ID3D11Resource* resource, const char* role, int slot) {
        ID3D11Texture2D* texture{};
        if (resource && SUCCEEDED(resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&texture)))) {
            D3D11_TEXTURE2D_DESC d{}; texture->GetDesc(&d);
            Log("describe: %s slot=%d tex=%p %ux%u fmt=%d samples=%u mips=%u array=%u bind=0x%x\n",
                role, slot, static_cast<void*>(texture), d.Width, d.Height, static_cast<int>(d.Format),
                d.SampleDesc.Count, d.MipLevels, d.ArraySize, d.BindFlags);
        }
        Release(texture);
    };
    ID3D11Texture2D* back{};
    if (SUCCEEDED(chain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back)))) describe(back, "back", 0);
    Release(back);
    ID3D11ShaderResourceView* inputs[2]{};
    context->PSGetShaderResources(0, 2, inputs);
    for (int i = 0; i < 2; ++i) {
        ID3D11Resource* resource{};
        if (inputs[i]) inputs[i]->GetResource(&resource);
        describe(resource, "ps-input", i);
        Release(resource); Release(inputs[i]);
    }
    Release(context); Release(device);
}

HRESULT STDMETHODCALLTYPE HookedPresent(IDXGISwapChain* chain, UINT syncInterval, UINT flags)
{
    LARGE_INTEGER enter{}, call{}, leave{};
    if (timingMs && !(flags & DXGI_PRESENT_TEST)) {
        if (timing.chain != chain || timing.thread != GetCurrentThreadId()) {
            timing = TimingState{};
            timing.chain = chain; timing.thread = GetCurrentThreadId();
        }
        QueryPerformanceCounter(&enter);
    }
    if (!(flags & DXGI_PRESENT_TEST)) {
        ++presentCount;
        presentThread.store(GetCurrentThreadId(), std::memory_order_relaxed);
        if (lightClient.present && decalLight.hooked && !decalLight.stopped) lightClient.present(chain);   // D027: rates off before our own draws
        if (drawClient.present && decalLight.hooked && !decalLight.stopped) drawClient.present(chain);     // E036: frame boundary
        ownPresent = true;
#ifdef RAPTURE_OPENXR
        xrdiag::Present(chain);
#endif
        DescribeAtPresent(chain, syncInterval, flags);
        // Present runs on the thread that owns the immediate context, so reading here is safe.
        CensusAtPresent(chain);
        DecalLightAtPresent(chain);
        if (captureRequested.exchange(false)) Capture(chain);
        ownPresent = false;
    }
    if (!timingMs || (flags & DXGI_PRESENT_TEST)) return realPresent(chain, syncInterval, flags);
    QueryPerformanceCounter(&call);
    const HRESULT result = realPresent(chain, syncInterval, flags);
    QueryPerformanceCounter(&leave);
    const ULONGLONG now = GetTickCount64();
    if (!timing.frequency.QuadPart) QueryPerformanceFrequency(&timing.frequency);
    if (timing.previousEnter.QuadPart) {
        const double frameMs = (enter.QuadPart - timing.previousEnter.QuadPart) * 1000.0 / timing.frequency.QuadPart;
        timing.intervalTotal += frameMs;
        if (timing.intervals.size() < 16384) timing.intervals.push_back(frameMs);
        else ++timing.unretained;
        const double presentMs = (leave.QuadPart - call.QuadPart) * 1000.0 / timing.frequency.QuadPart;
        timing.presentTotal += presentMs;
        timing.maxPresent = (std::max)(timing.maxPresent, presentMs);
        ++timing.frames;
        if (result != S_OK) ++timing.errors;
    }
    timing.previousEnter = enter;
    if (!timing.startTick) {
        timing.startTick = now; timing.threadCpu = CpuTime(true); timing.processCpu = CpuTime(false);
    } else if (now - timing.startTick >= timingMs && timing.frames) {
        const auto threadCpu = CpuTime(true), processCpu = CpuTime(false);
        std::sort(timing.intervals.begin(), timing.intervals.end());
        const auto quantile = [](double p) {
            return timing.intervals.empty() ? 0.0 : timing.intervals[static_cast<size_t>((timing.intervals.size() - 1) * p)];
        };
        Log("timing: startTick=%llu endTick=%llu frames=%ld fps=%.3f meanMs=%.3f p95Ms=%.3f p99Ms=%.3f "
            "presentMeanMs=%.3f presentMaxMs=%.3f threadCpuMsPerFrame=%.3f processCpuMsPerFrame=%.3f "
            "nonSOk=%ld unretained=%ld sync=%u flags=0x%x\n", timing.startTick, now, timing.frames,
            timing.frames * 1000.0 / timing.intervalTotal, timing.intervalTotal / timing.frames, quantile(.95), quantile(.99),
            timing.presentTotal / timing.frames, timing.maxPresent,
            (threadCpu - timing.threadCpu) / 10000.0 / timing.frames, (processCpu - timing.processCpu) / 10000.0 / timing.frames,
            timing.errors, timing.unretained, syncInterval, flags);
        timing.startTick = now; timing.threadCpu = threadCpu; timing.processCpu = processCpu;
        timing.frames = timing.errors = timing.unretained = 0;
        timing.intervalTotal = timing.presentTotal = timing.maxPresent = 0;
        timing.intervals.clear();
    }
    return result;
}
}

void DescribeEvery(unsigned milliseconds) { describeMs = milliseconds; }
void TimingEvery(unsigned milliseconds) { timingMs = milliseconds; }
unsigned long PresentThreadId() { return presentThread.load(std::memory_order_relaxed); }

bool InstallPresentProbe(FILE* log, const std::filesystem::path& logPath)
{
    logFile = logPath;
    const HWND window = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPED, 0, 0, 8, 8, nullptr, nullptr, nullptr, nullptr);
    if (!window) { fprintf(log, "gfx: refused, helper window failed\n"); return false; }
    DXGI_SWAP_CHAIN_DESC description{};
    description.BufferCount = 1;
    description.BufferDesc.Width = 8;
    description.BufferDesc.Height = 8;
    description.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    description.OutputWindow = window;
    description.SampleDesc.Count = 1;
    description.Windowed = TRUE;
    IDXGISwapChain* chain{};
    ID3D11Device* device{};
    ID3D11DeviceContext* context{};
    const HRESULT created = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                                          D3D11_SDK_VERSION, &description, &chain, &device, nullptr, &context);
    bool installed = false;
    if (FAILED(created)) {
        fprintf(log, "gfx: refused, helper swap chain failed hr=0x%08lx\n", static_cast<unsigned long>(created));
    } else {
        void** table = *reinterpret_cast<void***>(chain);
        void* current = table[presentSlot];
        if (!PointsInto(current, L"dxgi.dll")) {
            fprintf(log, "gfx: refused, Present slot does not point into dxgi.dll (already hooked?)\n");
        } else {
            realPresent = reinterpret_cast<PresentFn>(current);
            DWORD old{};
            if (VirtualProtect(&table[presentSlot], sizeof(void*), PAGE_READWRITE, &old)) {
                table[presentSlot] = reinterpret_cast<void*>(&HookedPresent);
                VirtualProtect(&table[presentSlot], sizeof(void*), old, &old);
                installed = true;
            }
            fprintf(log, "gfx: Present probe %s (vtable slot %d)\n", installed ? "installed" : "FAILED to patch", presentSlot);
        }
    }
    Release(context);
    Release(device);
    Release(chain);
    DestroyWindow(window);
    return installed;
}

void RequestCapture() { captureRequested = true; }
void CaptureStereoPair(ID3D11DeviceContext* context, ID3D11Texture2D* left,
                       ID3D11Texture2D* right, ID3D11Texture2D* back)
{
    if (!context || !left || !right || !back || left == right) return;
    ID3D11Device* device{};
    context->GetDevice(&device);
    const ULONGLONG tick = GetTickCount64();
    ID3D11Texture2D* textures[]{left, right, back};
    const wchar_t* roles[]{L"left", L"right", L"desktop"};
    for (unsigned eye=0; eye<3; ++eye) {
        wchar_t name[128]{};
        swprintf_s(name, L"eyes-%lu-%llu-%ls.bmp", GetCurrentProcessId(), tick, roles[eye]);
        const bool saved=SaveTexture(device, context, textures[eye], name);
        Log("gfx: stereo diagnostic role=%ls texture=%p tick=%llu saved=%d file=%ls; readback invalidates timing\n",
            roles[eye], static_cast<void*>(textures[eye]), tick, saved, name);
    }
    Release(device);
}
// E066: one texture as a BMP under %LOCALAPPDATA%\RaptureVR\captures (synchronous readback; diagnostic runs only).
bool SaveTextureBmp(ID3D11DeviceContext* context, ID3D11Texture2D* texture, const wchar_t* name)
{
    if (!context || !texture || !name) return false;
    ID3D11Device* device{};
    context->GetDevice(&device);
    const bool saved = device && SaveTexture(device, context, texture, name);
    Release(device);
    return saved;
}
// E059: same-frame eye pair without a render-thread stall: GPU copy into two cached staging textures at Present, rows
// read back in chunks on later Presents with D3D11_MAP_FLAG_DO_NOT_WAIT (~1/8 eye per frame), then a worker thread
// converts to BGRA, halves the size (2x2 box; tools/stereo_missing.py --raw resamples in tangent space) and writes
// eyes-<pid>-<tick>-left/right.bmp. One pair in flight at a time.
namespace {
struct AsyncPair {
    ID3D11Texture2D* staging[2]{};
    UINT width{}, height{};
    DXGI_FORMAT format{};
    bool busy{};
    int eye{};
    UINT row{};
    unsigned waits{};
    ULONGLONG tick{}, startMs{};
    std::vector<std::uint8_t> raw[2];
    unsigned started{}, written{}, dropped{};
} asyncPair;
struct PairJob { std::vector<std::uint8_t> raw[2]; UINT width{}, height{}; DXGI_FORMAT format{}; ULONGLONG tick{}; };
DWORD WINAPI WritePair(LPVOID p)
{
    PairJob* job = static_cast<PairJob*>(p);
    const UINT w = job->width / 2, h = job->height / 2;
    const auto folder = CaptureFolder();
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    const wchar_t* roles[]{L"left", L"right"};
    std::vector<std::uint8_t> a(job->width * 4ull), b(job->width * 4ull), out(static_cast<std::size_t>(w) * h * 4);
    for (int eye = 0; eye < 2; ++eye) {
        for (UINT y = 0; y < h; ++y) {
            ConvertRow(job->format, job->raw[eye].data() + (2ull * y) * job->width * 4, a.data(), job->width);
            ConvertRow(job->format, job->raw[eye].data() + (2ull * y + 1) * job->width * 4, b.data(), job->width);
            std::uint8_t* o = out.data() + static_cast<std::size_t>(y) * w * 4;
            for (UINT x = 0; x < w; ++x)
                for (int c = 0; c < 4; ++c)
                    o[x * 4 + c] = static_cast<std::uint8_t>((a[x * 8 + c] + a[x * 8 + 4 + c] + b[x * 8 + c] + b[x * 8 + 4 + c] + 2) / 4);
        }
        wchar_t name[128]{};
        swprintf_s(name, L"eyes-%lu-%llu-%ls.bmp", GetCurrentProcessId(), job->tick, roles[eye]);
        FILE* file{};
        if (folder.empty() || _wfopen_s(&file, (folder / name).c_str(), L"wb") || !file) { Log("gfx: async pair cannot open %ls\n", name); continue; }
        BITMAPFILEHEADER fileHeader{};
        BITMAPINFOHEADER info{};
        info.biSize = sizeof info; info.biWidth = static_cast<LONG>(w); info.biHeight = -static_cast<LONG>(h);
        info.biPlanes = 1; info.biBitCount = 32; info.biCompression = BI_RGB;
        fileHeader.bfType = 0x4D42; fileHeader.bfOffBits = sizeof fileHeader + sizeof info;
        fileHeader.bfSize = fileHeader.bfOffBits + static_cast<DWORD>(out.size());
        fwrite(&fileHeader, sizeof fileHeader, 1, file); fwrite(&info, sizeof info, 1, file); fwrite(out.data(), 1, out.size(), file);
        fclose(file);
    }
    Log("gfx: async eye pair written tick=%llu %ux%u (half of %ux%u) file=eyes-%lu-%llu-left/right.bmp\n", job->tick, w, h,
        job->width, job->height, GetCurrentProcessId(), job->tick);
    delete job;
    return 0;
}
}

bool CaptureStereoPairAsync(ID3D11DeviceContext* context, ID3D11Texture2D* left, ID3D11Texture2D* right)
{
    auto& s = asyncPair;
    if (!context || !left || !right || left == right) return false;
    if (s.busy) { ++s.dropped; return false; }
    D3D11_TEXTURE2D_DESC d{};
    left->GetDesc(&d);
    const std::uint8_t zero[8]{};
    std::uint8_t unused[4]{};
    if (d.SampleDesc.Count != 1 || d.Width < 64 || d.Height < 64 || !ConvertRow(d.Format, zero, unused, 1)) return false;
    if (!s.staging[0] || s.width != d.Width || s.height != d.Height || s.format != d.Format) {
        Release(s.staging[0]); Release(s.staging[1]);
        ID3D11Device* device{};
        context->GetDevice(&device);
        D3D11_TEXTURE2D_DESC sd = d;
        sd.MipLevels = 1; sd.ArraySize = 1; sd.MiscFlags = 0; sd.Usage = D3D11_USAGE_STAGING; sd.BindFlags = 0;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        const bool ok = device && SUCCEEDED(device->CreateTexture2D(&sd, nullptr, &s.staging[0])) &&
                        SUCCEEDED(device->CreateTexture2D(&sd, nullptr, &s.staging[1]));
        Release(device);
        if (!ok) { Release(s.staging[0]); Release(s.staging[1]); Log("gfx: async pair staging failed\n"); return false; }
        s.width = d.Width; s.height = d.Height; s.format = d.Format;
    }
    context->CopyResource(s.staging[0], left);
    context->CopyResource(s.staging[1], right);
    for (auto& r : s.raw) r.resize(static_cast<std::size_t>(s.width) * s.height * 4);
    s.busy = true; s.eye = 0; s.row = 0; s.waits = 0; s.tick = GetTickCount64(); s.startMs = s.tick; ++s.started;
    return true;
}

void PollStereoCapture(ID3D11DeviceContext* context)
{
    auto& s = asyncPair;
    if (!s.busy || !context) return;
    D3D11_MAPPED_SUBRESOURCE m{};
    const HRESULT hr = context->Map(s.staging[s.eye], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) {
        if (++s.waits > 240) { s.busy = false; ++s.dropped; Log("gfx: async pair dropped (copy not finished after 240 frames)\n"); }
        return;
    }
    if (FAILED(hr)) { s.busy = false; ++s.dropped; Log("gfx: async pair map failed 0x%08lx\n", static_cast<unsigned long>(hr)); return; }
    const UINT chunk = (s.height + 7) / 8;
    const UINT end = (std::min)(s.height, s.row + chunk);
    for (UINT y = s.row; y < end; ++y)
        std::memcpy(s.raw[s.eye].data() + static_cast<std::size_t>(y) * s.width * 4, static_cast<const std::uint8_t*>(m.pData) + static_cast<std::size_t>(y) * m.RowPitch, s.width * 4ull);
    context->Unmap(s.staging[s.eye], 0);
    s.row = end;
    if (s.row < s.height) return;
    if (s.eye == 0) { s.eye = 1; s.row = 0; return; }
    auto* job = new PairJob;
    job->raw[0].swap(s.raw[0]); job->raw[1].swap(s.raw[1]);
    job->width = s.width; job->height = s.height; job->format = s.format; job->tick = s.tick;
    s.busy = false; ++s.written;
    if (HANDLE thread = CreateThread(nullptr, 0, WritePair, job, 0, nullptr)) CloseHandle(thread);
    else delete job;
}

void StereoCaptureCounts(unsigned& started, unsigned& written, unsigned& dropped)
{
    started = asyncPair.started; written = asyncPair.written; dropped = asyncPair.dropped;
}

void RequestTrace() { traceRequested = true; }
long PresentCount() { return presentCount.load(); }

void EnableCensus(const CensusOptions& options)
{
    decalFix.wanted = options.stereoDecalFix;
    census.options = options;
    if (!census.options.frames) census.options.frames = 1;
    census.enabled = true;
}

void EnableStereoDecalFix()
{
    if (census.enabled) return;   // the census path carries the repair itself
    decalFix.wanted = true;
    decalLight.enabled = true;
}

void EnableReadbackNoWait(bool tiny, int tinyMaxStale) { readback.enabled = true; readback.tinyEnabled = tiny; readback.tinyMaxStale = tinyMaxStale < 1 ? 1 : tinyMaxStale; }
void SetReadbackDepthMode(int mode, float farValue) { readback.depthMode = mode < 0 || mode > 2 ? 0 : mode; readback.farValue = farValue; }
void EnableDrawClient(const DrawClient& client)
{
    if (census.enabled) return;   // the census path has no client hooks
    drawClient = client;
    decalLight.enabled = true;
}
void EnableLightClient(const LightClient& client)
{
    if (census.enabled) return;   // the census path has no client hooks
    lightClient = client;
    decalLight.enabled = true;
}

bool DecalFixState(DecalFixStats& out)
{
    out.armed = decalFix.armed;
    out.refused = decalFix.refused;
    out.lightHooked = decalLight.hooked;
    out.lightStopped = decalLight.stopped;
    out.pending = decalFix.pending;
    out.framesRepaired = decalFix.framesRepaired;
    out.framesSingle = decalFix.framesSingle;
    out.restores = decalFix.restores;
    out.hookLost = decalLight.hookLost;
    out.setTargetCalls = decalLight.setTargetCalls;
    out.copyCalls = decalLight.copyCalls;
    return decalFix.wanted || decalFix.armed;
}

void DecalFixUseImageForTest(const void* base) { decalFix.testBase = reinterpret_cast<std::uintptr_t>(base); }

void RequestCensus(bool withCapture)
{
    requestedFrames = static_cast<int>(census.options.frames ? census.options.frames : 1);
    if (withCapture) requestedCapture = true;
}

bool LastCensus(CensusFrame& out)
{
    if (!haveLast) return false;
    AcquireSRWLockShared(&lastLock);
    out = lastFrame;
    ReleaseSRWLockShared(&lastLock);
    return true;
}
}
