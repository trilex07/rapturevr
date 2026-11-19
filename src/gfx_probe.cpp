#include "gfx_probe.h"

#include <Windows.h>
#include <d3d11.h>
#include <dxgi.h>

#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstring>
#include <vector>

namespace gfx {
namespace {
using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
constexpr int presentSlot = 8;   // IUnknown 3 + IDXGIObject 4 + IDXGIDeviceSubObject 1

PresentFn realPresent{};
std::atomic<long> presentCount{0};
std::atomic<bool> captureRequested{false};
std::atomic<int> captureIndex{0};
std::filesystem::path logFile;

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

// Converts one row of the mapped back buffer to BGRA8. Returns false for formats
// this probe does not understand; the caller logs and skips rather than guessing.
bool ConvertRow(DXGI_FORMAT format, const std::uint8_t* source, std::uint8_t* target, UINT width)
{
    switch (format) {
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8X8_UNORM:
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
    default:
        return false;
    }
}

void Capture(IDXGISwapChain* chain)
{
    ID3D11Texture2D* back{};
    ID3D11Texture2D* resolved{};
    ID3D11Texture2D* staging{};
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

        D3D11_TEXTURE2D_DESC plain = description;
        plain.MipLevels = 1;
        plain.ArraySize = 1;
        plain.SampleDesc = {1, 0};
        plain.MiscFlags = 0;
        ID3D11Texture2D* source = back;
        if (description.SampleDesc.Count > 1) {
            plain.Usage = D3D11_USAGE_DEFAULT;
            plain.BindFlags = 0;
            plain.CPUAccessFlags = 0;
            if (FAILED(device->CreateTexture2D(&plain, nullptr, &resolved))) { Log("gfx: resolve target failed\n"); break; }
            context->ResolveSubresource(resolved, 0, back, 0, description.Format);
            source = resolved;
        }
        plain.Usage = D3D11_USAGE_STAGING;
        plain.BindFlags = 0;
        plain.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(device->CreateTexture2D(&plain, nullptr, &staging))) { Log("gfx: staging texture failed\n"); break; }
        context->CopyResource(staging, source);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped))) { Log("gfx: map failed\n"); break; }

        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(description.Width) * description.Height * 4);
        bool converted = true;
        for (UINT y = 0; y < description.Height && converted; ++y) {
            converted = ConvertRow(description.Format,
                                   static_cast<const std::uint8_t*>(mapped.pData) + static_cast<std::size_t>(y) * mapped.RowPitch,
                                   pixels.data() + static_cast<std::size_t>(y) * description.Width * 4, description.Width);
        }
        context->Unmap(staging, 0);
        if (!converted) { Log("gfx: capture %d skipped, unsupported format %d\n", index, static_cast<int>(description.Format)); break; }

        const auto folder = CaptureFolder();
        std::error_code error;
        std::filesystem::create_directories(folder, error);
        wchar_t name[64]{};
        swprintf_s(name, L"capture-%lu-%03d.bmp", GetCurrentProcessId(), index);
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
        Log("gfx: capture %d saved %ls\n", index, name);
    } while (false);
    Release(staging);
    Release(resolved);
    Release(context);
    Release(device);
    Release(back);
}

HRESULT STDMETHODCALLTYPE HookedPresent(IDXGISwapChain* chain, UINT syncInterval, UINT flags)
{
    if (!(flags & DXGI_PRESENT_TEST)) {
        ++presentCount;
        // Present runs on the thread that owns the immediate context, so reading here is safe.
        if (captureRequested.exchange(false)) Capture(chain);
    }
    return realPresent(chain, syncInterval, flags);
}

bool PointsIntoDxgi(const void* address)
{
    HMODULE owner{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            static_cast<LPCWSTR>(address), &owner))
        return false;
    return owner == GetModuleHandleW(L"dxgi.dll");
}
}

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
        if (!PointsIntoDxgi(current)) {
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
long PresentCount() { return presentCount.load(); }
}
