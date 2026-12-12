// L1 test (E086): Halton jitter sequence, preset parsing, VrAntiAliasing=3 persistence,
// and live D3D11 NVIDIA NGX DLAA evaluation on two stereo eyes (when RAPTURE_NGX=1 on an RTX GPU).
#include "xr_dlss.h"
#include "vr_settings.h"
#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {
int Check(bool ok, const char* msg)
{
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", msg); return 1; }
    return 0;
}
}

int main(int argc, char** argv)
{
    int fails = 0;
    bool bench = false;
    UINT benchW = 2672, benchH = 2728;
    const char* benchPreset = "K";
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--bench")) bench = true;
        else if (!std::strcmp(argv[i], "--preset") && i + 1 < argc) benchPreset = argv[++i];
        else if (!std::strcmp(argv[i], "--size") && i + 2 < argc) {
            benchW = static_cast<UINT>(std::atoi(argv[++i]));
            benchH = static_cast<UINT>(std::atoi(argv[++i]));
        }
    }

    // 1. Halton(2, 3) jitter properties: bounded in [-0.5, +0.5], zero mean over 16 phases, deterministic.
    double sx = 0.0, sy = 0.0;
    for (uint64_t f = 0; f < 16; ++f) {
        float jx = 0.0f, jy = 0.0f;
        xrdlss::JitterForFrame(f, 16u, jx, jy);
        fails += Check(jx >= -0.5f && jx <= 0.5f, "jitter x in [-0.5, 0.5]");
        fails += Check(jy >= -0.5f && jy <= 0.5f, "jitter y in [-0.5, 0.5]");
        sx += jx;
        sy += jy;
    }
    fails += Check(std::fabs(sx / 16.0) < 0.1, "jitter x near-zero mean");
    fails += Check(std::fabs(sy / 16.0) < 0.1, "jitter y near-zero mean");

    // 2. Preset parser.
    fails += Check(xrdlss::ParsePreset("K") == 'K', "preset K");
    fails += Check(xrdlss::ParsePreset("f") == 'F', "preset f -> F");
    fails += Check(xrdlss::ParsePreset("  m ") == 'M', "preset m -> M");
    fails += Check(xrdlss::ParsePreset("L") == 'L', "preset L");
    fails += Check(xrdlss::ParsePreset("auto") == 'A', "preset auto -> A");
    fails += Check(xrdlss::ParsePreset("invalid") == 'K', "invalid -> K default");
    fails += Check(xrdlss::ParsePreset(nullptr) == 'K', "null -> K default");

    // 3. vrsettings accepts VrAntiAliasing=3 (DLAA) and rejects 4.
    fails += Check(vrsettings::Valid("VrAntiAliasing", 3), "VrAntiAliasing=3 valid");
    fails += Check(!vrsettings::Valid("VrAntiAliasing", 4), "VrAntiAliasing=4 invalid");
    vrsettings::SetAntiAliasing(3);
    fails += Check(vrsettings::AntiAliasing() == 3, "SetAntiAliasing(3) sticks");

    // 4. Live D3D11 NGX DLAA evaluation test (two eyes, 512x512, 4 frames + reset + GPU timing).
    if (xrdlss::Compiled()) {
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> ctx;
        const D3D_FEATURE_LEVEL fls[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
        D3D_FEATURE_LEVEL fl{};
        if (SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, fls, 2, D3D11_SDK_VERSION, &device, &fl, &ctx))) {
            const auto tempDir = std::filesystem::temp_directory_path() / L"rapturevr_dlss_smoke";
            std::error_code ec;
            std::filesystem::create_directories(tempDir, ec);
            const auto tempLog = tempDir / L"RaptureVR.log";
            const auto tempIni = tempDir / L"RaptureVR.ini";
            std::filesystem::remove(tempLog, ec);
            {
                FILE* f{};
                if (!_wfopen_s(&f, tempIni.c_str(), L"w") && f) {
                    std::fprintf(f, "[RaptureVR]\nXrDlssPreset=%s\nXrDlssJitter=1\n", benchPreset);
                    std::fclose(f);
                }
            }
            xrdlss::Configure(tempLog);
            if (xrdlss::ProbeDevice(device.Get())) {
                const UINT kW = bench ? benchW : 512u;
                const UINT kH = bench ? benchH : 512u;
                const uint64_t frames = bench ? 24u : 4u;
                std::vector<uint32_t> colorPixels(kW * kH);
                std::vector<float> depthPixels(kW * kH, 0.25f);
                std::vector<uint16_t> mvPixels(kW * kH * 2, 0u);
                for (UINT y = 0; y < kH; ++y) {
                    for (UINT x = 0; x < kW; ++x) {
                        const uint8_t v = ((x / 8 + y / 8) & 1) ? 220u : 40u;
                        colorPixels[y * kW + x] = 0xFF000000u | (static_cast<uint32_t>(v) << 16) | (static_cast<uint32_t>(v) << 8) | v;
                    }
                }
                ComPtr<ID3D11Texture2D> color[2], depth[2], mv[2];
                for (int e = 0; e < 2; ++e) {
                    D3D11_TEXTURE2D_DESC cd{};
                    cd.Width = kW; cd.Height = kH; cd.MipLevels = 1; cd.ArraySize = 1;
                    cd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; cd.SampleDesc.Count = 1;
                    cd.Usage = D3D11_USAGE_DEFAULT; cd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                    if (!bench) for (UINT y=0;y<kH;++y) for (UINT x=0;x<kW;++x)
                        colorPixels[y*kW+x]=0xff000000u | ((x*220u/kW)<<8) | (e ? 0x00e00000u : 0xe0u);
                    D3D11_SUBRESOURCE_DATA csd{colorPixels.data(), kW * 4, 0};
                    fails += Check(SUCCEEDED(device->CreateTexture2D(&cd, &csd, &color[e])), "create color tex");

                    D3D11_TEXTURE2D_DESC dd = cd;
                    dd.Format = DXGI_FORMAT_R32_FLOAT;
                    D3D11_SUBRESOURCE_DATA dsd{depthPixels.data(), kW * 4, 0};
                    fails += Check(SUCCEEDED(device->CreateTexture2D(&dd, &dsd, &depth[e])), "create depth tex");

                    D3D11_TEXTURE2D_DESC md = cd;
                    md.Format = DXGI_FORMAT_R16G16_FLOAT;
                    D3D11_SUBRESOURCE_DATA msd{mvPixels.data(), kW * 4, 0};
                    fails += Check(SUCCEEDED(device->CreateTexture2D(&md, &msd, &mv[e])), "create mv tex");
                }

                for (uint64_t frame = 0; frame < frames; ++frame) {
                    xrdlss::EvalInput in{};
                    in.color[0] = color[0].Get(); in.color[1] = color[1].Get();
                    in.depth[0] = depth[0].Get(); in.depth[1] = depth[1].Get();
                    in.motion[0] = mv[0].Get();   in.motion[1] = mv[1].Get();
                    float jx = 0.0f, jy = 0.0f;
                    xrdlss::JitterForFrame(frame, 16u, jx, jy);
                    in.jitterX[0] = in.jitterX[1] = jx;
                    in.jitterY[0] = in.jitterY[1] = jy;
                    in.deltaMs = 11.111f;
                    in.reset = (frame == 0);
                    if (!bench) {
                        constexpr int areas[]{20,60,42,0};
                        in.area = areas[frame]; in.u[0] = .05f; in.u[1] = .95f;
                    }
                    const xrdlss::EvalOutput out = xrdlss::Evaluate(ctx.Get(), in);
                    fails += Check(out.ok && out.color[0] != nullptr && out.color[1] != nullptr, "NGX DLAA Evaluate ok");
                    const double area = 100. * out.windowWidth * out.windowHeight / kW / kH;
                    fails += Check(std::abs(area - in.area) < 1.4, "window size per eye");
                    if (!bench) std::printf("request %d actual %.2f%% (0 = full)\n",in.area,area);
                    if (!bench && out.ok) for (int e=0;e<2;++e) {
                        D3D11_TEXTURE2D_DESC desc{};
                        out.color[e]->GetDesc(&desc);
                        desc.BindFlags=desc.MiscFlags=0; desc.Usage=D3D11_USAGE_STAGING;
                        desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
                        ComPtr<ID3D11Texture2D> staging;
                        if (FAILED(device->CreateTexture2D(&desc,nullptr,&staging))) { ++fails; continue; }
                        ctx->CopyResource(staging.Get(),out.color[e]);
                        D3D11_MAPPED_SUBRESOURCE mapped{};
                        if (FAILED(ctx->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped))) { ++fails; continue; }
                        unsigned bad=0;
                        for (UINT y=1;y<kH;y+=11) for (UINT x=1;x<kW;x+=11) {
                            const auto* px=static_cast<const unsigned char*>(mapped.pData)+mapped.RowPitch*y+4*x;
                            if (px[e*2]<180 || px[2-e*2]>20 || std::abs(int(px[1])-int(x*220/kW))>20) ++bad;
                        }
                        ctx->Unmap(staging.Get(),0);
                        fails+=Check(!bad,"correct stereo tag and gradient inside and outside");
                    }
                    if (bench) {
                        // Drain GPU so each iteration reflects steady-state timestamp timing
                        ComPtr<ID3D11Query> ev;
                        D3D11_QUERY_DESC ed{D3D11_QUERY_EVENT, 0};
                        if (SUCCEEDED(device->CreateQuery(&ed, &ev))) {
                            ctx->End(ev.Get());
                            ctx->Flush();
                            BOOL done = FALSE;
                            while (ctx->GetData(ev.Get(), &done, sizeof done, 0) == S_FALSE) Sleep(0);
                        }
                    }
                }
                ctx->Flush();
                const auto st = xrdlss::ReadStats();
                fails += Check(st.evaluated == frames && st.errors == 0 && st.resets == 1, "NGX DLAA stats");
                std::printf("xr_dlss_smoke: LIVE NGX D3D11 DLAA PASSED (%ux%u x2, preset=%c, %llu pairs, lastGpuMs=%.2f ms, errors=%llu)\n",
                            kW, kH, st.preset, static_cast<unsigned long long>(frames), st.lastGpuMs, static_cast<unsigned long long>(st.errors));
                xrdlss::Report();
                xrdlss::ReleaseFeatures();
            } else {
                std::printf("xr_dlss_smoke: NGX unavailable on this adapter (skipped live GPU eval)\n");
            }
        }
    } else {
        std::printf("xr_dlss_smoke: built without RAPTURE_NGX (pure helpers verified)\n");
    }

    if (fails) {
        std::fprintf(stderr, "xr_dlss_smoke: %d failure(s)\n", fails);
        return 1;
    }
    return 0;
}
