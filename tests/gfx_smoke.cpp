// Offline check of the present probe: installs it, presents a frame of a known
// colour from a private swap chain and verifies the saved capture pixel by pixel.
#include "../src/gfx_probe.h"

#include <Windows.h>
#include <d3d11.h>

#include <cstdint>
#include <cstdio>
#include <vector>

int Fail(const char* message)
{
    fprintf(stderr, "FAIL: %s\n", message);
    return 1;
}

int wmain(int argc, wchar_t** argv)
{
    if (argc < 2) return Fail("usage: gfx_smoke <scratch directory>");
    const std::filesystem::path scratch = argv[1];
    std::error_code error;
    std::filesystem::remove_all(scratch, error);
    std::filesystem::create_directories(scratch);
    SetEnvironmentVariableW(L"LOCALAPPDATA", scratch.c_str());

    FILE* log{};
    const auto logPath = scratch / L"probe.log";
    if (_wfopen_s(&log, logPath.c_str(), L"a") || !log) return Fail("log");
    const bool installed = gfx::InstallPresentProbe(log, logPath);
    fclose(log);
    if (!installed) return Fail("probe not installed");

    const HWND window = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPED, 0, 0, 64, 32, nullptr, nullptr, nullptr, nullptr);
    DXGI_SWAP_CHAIN_DESC description{};
    description.BufferCount = 1;
    description.BufferDesc.Width = 64;
    description.BufferDesc.Height = 32;
    description.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    description.OutputWindow = window;
    description.SampleDesc.Count = 1;
    description.Windowed = TRUE;
    IDXGISwapChain* chain{};
    ID3D11Device* device{};
    ID3D11DeviceContext* context{};
    // WARP keeps the test independent of the GPU and driver.
    if (FAILED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                             &description, &chain, &device, nullptr, &context)))
        return Fail("swap chain");
    ID3D11Texture2D* back{};
    ID3D11RenderTargetView* view{};
    chain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back));
    device->CreateRenderTargetView(back, nullptr, &view);
    const float colour[4] = {1.0f, 0.5f, 0.0f, 1.0f};   // R=255 G=128 B=0
    context->ClearRenderTargetView(view, colour);

    const long before = gfx::PresentCount();
    chain->Present(0, 0);
    if (gfx::PresentCount() != before + 1) return Fail("present was not counted");
    if (std::filesystem::exists(scratch / L"RaptureVR" / L"captures")) return Fail("captured without a request");
    gfx::RequestCapture();
    context->ClearRenderTargetView(view, colour);
    chain->Present(0, 0);

    std::filesystem::path capture;
    for (const auto& entry : std::filesystem::directory_iterator(scratch / L"RaptureVR" / L"captures", error))
        capture = entry.path();
    if (capture.empty()) return Fail("no capture written");
    FILE* file{};
    if (_wfopen_s(&file, capture.c_str(), L"rb") || !file) return Fail("open capture");
    BITMAPFILEHEADER header{};
    BITMAPINFOHEADER info{};
    fread(&header, sizeof header, 1, file);
    fread(&info, sizeof info, 1, file);
    std::vector<std::uint8_t> pixels(64 * 32 * 4);
    const size_t read = fread(pixels.data(), 1, pixels.size(), file);
    fclose(file);
    if (info.biWidth != 64 || info.biHeight != -32 || read != pixels.size()) return Fail("capture dimensions");
    for (size_t i = 0; i < pixels.size(); i += 4) {
        const int blue = pixels[i], green = pixels[i + 1], red = pixels[i + 2];
        if (blue != 0 || red != 255 || green < 127 || green > 128) return Fail("capture colour");
    }
    printf("gfx probe: present counted, capture %ls matches the presented colour\n", capture.filename().c_str());
    return 0;
}
