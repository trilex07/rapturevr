// Offline check of the present probe: installs it, presents a frame of a known
// colour from a private swap chain and verifies the saved capture pixel by pixel.
// Then the per-frame census: renders a known number of draws of every hooked kind
// into known targets and checks the census reports exactly that, and that the
// target capture saves the two targets with the colours drawn into them.
#include "../src/gfx_probe.h"

#include <Windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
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
    gfx::DescribeEvery(1);
    gfx::TimingEvery(1);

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

    // ---- census ----
    static const char shaderSource[] =
        "float4 vs(uint id : SV_VertexID) : SV_Position { return float4((id == 2) ? 3.0 : -1.0, (id == 1) ? 3.0 : -1.0, 0.5, 1.0); }\n"
        "float4 red() : SV_Target { return float4(1, 0, 0, 1); }\n"
        "float4 green() : SV_Target { return float4(0, 1, 0, 1); }\n";
    ID3DBlob *vsBlob{}, *redBlob{}, *greenBlob{};
    if (FAILED(D3DCompile(shaderSource, sizeof shaderSource - 1, nullptr, nullptr, nullptr, "vs", "vs_4_0", 0, 0, &vsBlob, nullptr)) ||
        FAILED(D3DCompile(shaderSource, sizeof shaderSource - 1, nullptr, nullptr, nullptr, "red", "ps_4_0", 0, 0, &redBlob, nullptr)) ||
        FAILED(D3DCompile(shaderSource, sizeof shaderSource - 1, nullptr, nullptr, nullptr, "green", "ps_4_0", 0, 0, &greenBlob, nullptr)))
        return Fail("shader compile");
    ID3D11VertexShader* vs{};
    ID3D11PixelShader *red{}, *green{};
    device->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &vs);
    device->CreatePixelShader(redBlob->GetBufferPointer(), redBlob->GetBufferSize(), nullptr, &red);
    device->CreatePixelShader(greenBlob->GetBufferPointer(), greenBlob->GetBufferSize(), nullptr, &green);
    if (!vs || !red || !green) return Fail("shader objects");

    const auto makeTexture = [&](UINT width, UINT height, DXGI_FORMAT format, UINT bindFlags, UINT samples) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = width; d.Height = height; d.MipLevels = 1; d.ArraySize = 1; d.Format = format;
        d.SampleDesc.Count = samples; d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = bindFlags;
        ID3D11Texture2D* texture{};
        device->CreateTexture2D(&d, nullptr, &texture);
        return texture;
    };
    ID3D11Texture2D* t1 = makeTexture(256, 128, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 1);
    ID3D11Texture2D* t2 = makeTexture(128, 128, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_BIND_RENDER_TARGET, 1);
    ID3D11Texture2D* t3 = makeTexture(96, 64, DXGI_FORMAT_R11G11B10_FLOAT, D3D11_BIND_RENDER_TARGET, 1);
    ID3D11Texture2D* depthTexture = makeTexture(256, 128, DXGI_FORMAT_D24_UNORM_S8_UINT, D3D11_BIND_DEPTH_STENCIL, 1);
    ID3D11Texture2D* copyTarget = makeTexture(256, 128, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_SHADER_RESOURCE, 1);
    ID3D11Texture2D* multisampled = makeTexture(256, 128, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET, 4);
    ID3D11Texture2D* backSized = makeTexture(64, 32, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_SHADER_RESOURCE, 1);
    if (!t1 || !t2 || !t3 || !depthTexture || !copyTarget || !multisampled || !backSized) return Fail("census textures");
    ID3D11RenderTargetView *v1{}, *v2{}, *v3{};
    ID3D11DepthStencilView* depthView{};
    device->CreateRenderTargetView(t1, nullptr, &v1);
    device->CreateRenderTargetView(t2, nullptr, &v2);
    device->CreateRenderTargetView(t3, nullptr, &v3);
    device->CreateDepthStencilView(depthTexture, nullptr, &depthView);
    D3D11_BUFFER_DESC argsDescription{};
    argsDescription.ByteWidth = 32;
    argsDescription.Usage = D3D11_USAGE_DEFAULT;
    argsDescription.MiscFlags = D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
    const UINT zeros[8]{};
    const D3D11_SUBRESOURCE_DATA argsData{zeros, 0, 0};
    ID3D11Buffer* indirect{};
    device->CreateBuffer(&argsDescription, &argsData, &indirect);
    ID3D11DeviceContext* deferred{};
    device->CreateDeferredContext(0, &deferred);
    if (!v1 || !v2 || !v3 || !depthView || !indirect || !deferred) return Fail("census objects");

    const auto bind = [&](ID3D11PixelShader* pixel) {
        const D3D11_VIEWPORT viewport{0, 0, 256, 128, 0, 1};
        context->RSSetViewports(1, &viewport);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vs, nullptr, 0);
        context->PSSetShader(pixel, nullptr, 0);
    };

    gfx::CensusOptions options;
    options.traceStacks = true;   // E015: caller chain per traced group
    options.frames = 1;
    options.captureMinWidth = 100;   // excludes the 96x64 target from captures
    options.captureMinHeight = 100;
    gfx::EnableCensus(options);
    gfx::CensusFrame frame;
    chain->Present(0, 0);            // installs the shadow table
    if (gfx::LastCensus(frame)) return Fail("census reported before a complete frame");
    chain->Present(0, 0);            // ends the partial first frame
    if (gfx::LastCensus(frame)) return Fail("census reported a partial frame");

    // Frame A: known counts for every hooked call.
    const float black[4]{};
    bind(red);
    context->OMSetRenderTargets(1, &v1, depthView);
    context->ClearRenderTargetView(v1, black);
    for (int i = 0; i < 5; ++i) context->Draw(3, 0);
    context->OMSetRenderTargets(1, &v2, nullptr);
    for (int i = 0; i < 3; ++i) context->DrawInstanced(3, 1, 0, 0);
    context->OMSetRenderTargets(1, &v3, nullptr);
    context->DrawIndexed(0, 0, 0);
    context->DrawIndexedInstanced(0, 1, 0, 0, 0);
    context->DrawAuto();
    context->DrawInstancedIndirect(indirect, 0);
    context->DrawIndexedInstancedIndirect(indirect, 0);
    context->OMSetRenderTargets(0, nullptr, depthView);
    context->Draw(3, 0);
    context->Draw(3, 0);
    context->OMSetRenderTargetsAndUnorderedAccessViews(1, &view, nullptr, 1, 0, nullptr, nullptr);
    context->Draw(3, 0);
    context->Dispatch(0, 0, 0);
    context->CopyResource(copyTarget, t1);
    context->CopySubresourceRegion(back, 0, 0, 0, 0, backSized, 0, nullptr);
    context->ResolveSubresource(copyTarget, 0, multisampled, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
    deferred->Draw(3, 0);
    deferred->Draw(3, 0);
    ID3D11CommandList* list{};
    if (FAILED(deferred->FinishCommandList(FALSE, &list)) || !list) return Fail("command list");
    context->ExecuteCommandList(list, TRUE);
    list->Release();
    context->ClearState();
    chain->Present(0, 0);

    if (!gfx::LastCensus(frame)) return Fail("no census frame");
    const auto find = [&](ID3D11Texture2D* texture) -> const gfx::CensusTarget* {
        for (int i = 0; i < frame.targetCount; ++i)
            if (frame.targets[i].id == reinterpret_cast<std::uintptr_t>(static_cast<ID3D11Resource*>(texture))) return &frame.targets[i];
        return nullptr;
    };
    printf("census: draws=%ld setTargets=%ld clears=%ld copies=%ld toBack=%ld resolves=%ld dispatch=%ld exec=%ld clearStates=%ld "
           "hookLost=%ld targets=%d\n", frame.draws, frame.setTargets, frame.clears, frame.copies,
           frame.copiesToBack, frame.resolves, frame.dispatches, frame.executeLists, frame.clearStates, frame.hookLost,
           frame.targetCount);
    if (frame.draws != 16) return Fail("census draw count");
    if (frame.setTargets != 5) return Fail("census OMSetRenderTargets count");
    if (frame.clears != 1 || frame.copies != 2 || frame.copiesToBack != 1 || frame.resolves != 1) return Fail("census clear/copy counts");
    if (frame.backCopySource != reinterpret_cast<std::uintptr_t>(static_cast<ID3D11Resource*>(backSized))) return Fail("census back copy source");
    if (frame.dispatches != 1 || frame.executeLists != 1 || frame.clearStates != 1) return Fail("census dispatch/list counts");
    // The two draws recorded on the deferred context are not in `draws`; the executed command
    // list is what reports that (checked above), so the undercount is never silent.
    if (frame.hookLost != 0) return Fail("census shadow table was replaced");
    if (frame.drawsNoTarget != 0 || frame.targetsDropped != 0) return Fail("census stray counts");
    const gfx::CensusTarget *c1 = find(t1), *c2 = find(t2), *c3 = find(t3), *cd = find(depthTexture), *cb = find(back);
    if (!c1 || !c2 || !c3 || !cd || !cb || frame.targetCount != 5) return Fail("census target list");
    if (c1->draws != 5 || c1->binds != 1 || c1->clears != 1 || c1->width != 256 || c1->height != 128 ||
        c1->format != DXGI_FORMAT_R8G8B8A8_UNORM || c1->samples != 1 || c1->depth || c1->backBuffer) return Fail("census target 1");
    if (c2->draws != 3 || c2->width != 128 || c2->height != 128 || c2->format != DXGI_FORMAT_R16G16B16A16_FLOAT) return Fail("census target 2");
    if (c3->draws != 5 || c3->width != 96) return Fail("census target 3");
    if (cd->draws != 2 || !cd->depth || cd->binds != 2) return Fail("census depth target");
    if (cb->draws != 1 || !cb->backBuffer || cb->width != 64) return Fail("census back buffer");

    // An idle frame must report zero, not the previous frame.
    chain->Present(0, 0);
    gfx::LastCensus(frame);
    if (frame.draws != 0 || frame.setTargets != 0 || frame.executeLists != 0) return Fail("census idle frame not zero");

    // Frame B with target capture: red into the 256x128 target, green (HDR) into the 128x128 one.
    gfx::RequestCensus(true);
    chain->Present(0, 0);            // arms the capture for the next frame
    bind(red);
    context->OMSetRenderTargets(1, &v1, nullptr);
    context->Draw(3, 0);
    bind(green);
    context->OMSetRenderTargets(1, &v2, nullptr);
    context->Draw(3, 0);
    context->Draw(3, 0);
    context->OMSetRenderTargets(1, &v3, nullptr);
    for (int i = 0; i < 4; ++i) context->Draw(3, 0);   // busiest, but below the capture size limit
    chain->Present(0, 0);
    int targetFiles = 0;
    bool sawRed = false, sawGreen = false;
    for (const auto& entry : std::filesystem::directory_iterator(scratch / L"RaptureVR" / L"captures", error)) {
        const std::wstring name = entry.path().filename().wstring();
        if (name.rfind(L"target-", 0) != 0) continue;
        ++targetFiles;
        FILE* targetFile{};
        if (_wfopen_s(&targetFile, entry.path().c_str(), L"rb") || !targetFile) return Fail("open target capture");
        BITMAPFILEHEADER targetHeader{};
        BITMAPINFOHEADER targetInfo{};
        fread(&targetHeader, sizeof targetHeader, 1, targetFile);
        fread(&targetInfo, sizeof targetInfo, 1, targetFile);
        std::vector<std::uint8_t> data(static_cast<size_t>(targetInfo.biWidth) * static_cast<size_t>(-targetInfo.biHeight) * 4);
        const size_t got = fread(data.data(), 1, data.size(), targetFile);
        fclose(targetFile);
        if (got != data.size()) return Fail("target capture size");
        const bool isRed = name.find(L"-r1-256x128-f28") != std::wstring::npos;
        const bool isGreen = name.find(L"-r0-128x128-f10") != std::wstring::npos;
        if (!isRed && !isGreen) return Fail("unexpected target capture name");
        for (size_t i = 0; i < data.size(); i += 4) {
            const bool ok = isRed ? (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 255)
                                  : (data[i] == 0 && data[i + 1] == 255 && data[i + 2] == 0);
            if (!ok) return Fail("target capture colour");
        }
        (isRed ? sawRed : sawGreen) = true;
    }
    if (targetFiles != 2 || !sawRed || !sawGreen) return Fail("target captures missing");
    gfx::LastCensus(frame);
    if (frame.draws != 7 || frame.copies != 0) return Fail("census counted the probe's own capture copies");
    // The runtime rewrites its own Draw/Copy/Clear entries over time; a long run must stay exact.
    for (int round = 0; round < 50; ++round) {
        context->OMSetRenderTargets(1, &v1, nullptr);
        context->ClearRenderTargetView(v1, black);
        for (int i = 0; i < 200; ++i) context->Draw(3, 0);
        context->CopyResource(copyTarget, t1);
        context->Flush();
        chain->Present(0, 0);
        gfx::LastCensus(frame);
        if (frame.draws != 200 || frame.clears != 1 || frame.copies != 1 || frame.hookLost != 0) return Fail("census drifted over a long run");
    }
    printf("census: counts exact for every hooked call over 50 more frames, command list reported, 2 target captures match\n");

    // E011: preserve a red output BEFORE the game clears/reuses that texture,
    // and report the dependency when another pass samples it.
    ID3D11ShaderResourceView* input{};
    if (FAILED(device->CreateShaderResourceView(t1, nullptr, &input))) return Fail("trace input view");
    const char label[] = "host-left-candidate";
    t1->SetPrivateData(WKPDID_D3DDebugObjectName, sizeof label - 1, label);
    gfx::RequestTrace();
    chain->Present(0, 0);
    bind(red);
    context->OMSetRenderTargets(1, &v1, nullptr);
    context->Draw(3, 0);
    context->OMSetRenderTargets(1, &v2, nullptr);
    context->PSSetShaderResources(0, 1, &input);
    bind(green);
    context->Draw(3, 0);
    const float greenClear[4]{0, 1, 0, 1};
    context->ClearRenderTargetView(v1, greenClear);
    chain->Present(0, 0);
    gfx::LastCensus(frame);
    if (frame.draws != 2 || frame.copies != 0 || frame.clears != 1) return Fail("trace contaminated census");
    std::ifstream traceLog(logPath);
    const std::string traceText((std::istreambuf_iterator<char>(traceLog)), std::istreambuf_iterator<char>());
    traceLog.close();   // MSVC ifstream's sharing mode otherwise prevents later probe append opens
    if (traceText.find("describe: back slot=0") == std::string::npos ||
        traceText.find("timing: startTick=") == std::string::npos) return Fail("sparse description/timing missing");
    if (traceText.find("name=[host-left-candidate]") == std::string::npos ||
        traceText.find("trace: input pass=2 slot=0 r0") == std::string::npos ||
        traceText.find("trace: FINISH event=1") == std::string::npos) return Fail("trace dependency or finish missing");
    // The host test's own draw call sites live in this executable, so the chain must name at least one RVA.
    {
        const auto stack = traceText.find("trace: stack pass=1 draw unwind");
        if (stack == std::string::npos) return Fail("caller chain missing for the first traced group");
        const auto line = traceText.substr(stack, traceText.find('\n', stack) - stack);
        if (line.find(" exe=0:") != std::string::npos && traceText.find("trace: stack pass=1 draw scan: ") == std::string::npos)
            return Fail("caller chain names no address in the executable");
    }
    bool beforeRed = false, afterGreen = false;
    for (const auto& entry : std::filesystem::directory_iterator(scratch / L"RaptureVR" / L"captures", error)) {
        const auto name = entry.path().filename().wstring();
        if (name.rfind(L"trace-", 0) != 0 || name.find(L"-r0-") == std::wstring::npos) continue;
        std::ifstream image(entry.path(), std::ios::binary);
        image.seekg(sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER));
        unsigned char pixel[4]{};
        image.read(reinterpret_cast<char*>(pixel), sizeof pixel);
        if (name.find(L"before-reuse") != std::wstring::npos && pixel[1] == 0 && pixel[2] == 255) beforeRed = true;
        if (name.find(L"end-frame") != std::wstring::npos && pixel[1] == 255 && pixel[2] == 0) afterGreen = true;
    }
    if (!beforeRed || !afterGreen) return Fail("trace did not preserve content before resource reuse");
    input->Release();
    printf("trace: dependency, resource name and red-before-reuse/green-at-end snapshots verified\n");
    // Reproduce the first L3 trace's failure: hundreds of material maps must not
    // crowd working render targets out of the bounded resource registry.
    gfx::RequestTrace();
    chain->Present(0, 0);
    bind(red);
    context->OMSetRenderTargets(1, &v1, nullptr);
    for (int i = 0; i < 300; ++i) {
        ID3D11Texture2D* material = makeTexture(1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_SHADER_RESOURCE, 1);
        ID3D11ShaderResourceView* materialView{};
        if (!material || FAILED(device->CreateShaderResourceView(material, nullptr, &materialView))) return Fail("trace material");
        context->PSSetShaderResources(0, 1, &materialView);
        context->Draw(3, 0);
        materialView->Release();
        material->Release();
    }
    const float constants[4]{1.25f, 2.5f, 3.75f, 5.0f};
    D3D11_BUFFER_DESC constantDesc{};
    constantDesc.ByteWidth = sizeof constants;
    constantDesc.Usage = D3D11_USAGE_DEFAULT;
    constantDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    const D3D11_SUBRESOURCE_DATA constantData{constants, 0, 0};
    ID3D11Buffer* constantBuffer{};
    if (FAILED(device->CreateBuffer(&constantDesc, &constantData, &constantBuffer))) return Fail("trace constant buffer");
    context->VSSetConstantBuffers(0, 1, &constantBuffer);
    context->CopySubresourceRegion(copyTarget, 0, 0, 0, 0, t1, 0, nullptr);
    context->Dispatch(0, 0, 0);
    chain->Present(0, 0);
    std::ifstream stressLog(logPath);
    const std::string stressText((std::istreambuf_iterator<char>(stressLog)), std::istreambuf_iterator<char>());
    const auto finish = stressText.find("trace: FINISH event=2");
    if (finish == std::string::npos) return Fail("trace stress frame incomplete");
    const auto finishLine = stressText.substr(finish, stressText.find('\n', finish) - finish);
    if (finishLine.find("resources=2 ") == std::string::npos || finishLine.find("resourceDropped=0 ") == std::string::npos)
        return Fail("material textures exhausted working-resource registry");
    if (stressText.find("vp=compute 0x0x0") == std::string::npos) return Fail("compute dependency group missing");
    bool sawConstants = false;
    for (const auto& entry : std::filesystem::directory_iterator(scratch / L"RaptureVR" / L"captures", error)) {
        const auto name = entry.path().filename().wstring();
        if (name.rfind(L"constants-", 0) != 0 || name.find(L"-vs0-16.bin") == std::wstring::npos) continue;
        std::ifstream data(entry.path(), std::ios::binary);
        float actual[4]{};
        data.read(reinterpret_cast<char*>(actual), sizeof actual);
        if (data.gcount() != sizeof actual || std::memcmp(constants, actual, sizeof actual)) return Fail("constant buffer snapshot differs");
        sawConstants = true;
    }
    if (!sawConstants) return Fail("constant buffer snapshot missing");
    constantBuffer->Release();
    printf("trace: 300 material maps excluded without losing the SRV-only copy endpoint\n");
    return 0;
}
