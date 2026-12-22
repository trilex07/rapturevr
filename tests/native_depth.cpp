// Phase 1, offline GPU comparison of the two complete depth/motion paths.
#include "eye_depth.h"
#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <vector>

using Microsoft::WRL::ComPtr;
#define REQUIRE(x) do { if (!(x)) { std::printf("failed line %d: %s\n", __LINE__, #x); return 1; } } while (0)

int main(int argc, char** argv) {
    const bool bench = argc > 1 && !std::strcmp(argv[1], "--bench");
    const UINT w = bench ? 2632 : 517, h = bench ? 2640 : 513;
    const auto root = std::filesystem::temp_directory_path() / ("rvr-depth-" + std::to_string(GetCurrentProcessId()));
    REQUIRE(std::filesystem::create_directory(root));
    const auto ini = root / "RaptureVR.ini", log = root / "depth.log";
    REQUIRE(WritePrivateProfileStringW(L"RaptureVR", L"XrDirectRightDepth", L"1", ini.c_str()));
    eyedepth::Configure(log);
    eyedepth::SetDlssConsumer(true);
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    REQUIRE(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                         D3D11_SDK_VERSION, &device, nullptr, &ctx)));
    D3D11_TEXTURE2D_DESC d{};
    d.Width=w; d.Height=h; d.ArraySize=d.MipLevels=1; d.Format=DXGI_FORMAT_R32_FLOAT;
    d.SampleDesc.Count=1; d.BindFlags=D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> scene[2], staging[2];
    ComPtr<ID3D11RenderTargetView> view[2];
    std::vector<float> depth(size_t(w)*h);
    for (int e=0; e<2; ++e) {
        for (UINT y=0;y<h;++y) for (UINT x=0;x<w;++x)
            depth[size_t(y)*w+x] = y<32 ? 1.f : (3.f+float(x%256)*.01f+float(y%256)*.003f+float(e))*.001f;
        D3D11_SUBRESOURCE_DATA data{depth.data(),w*4,0};
        REQUIRE(SUCCEEDED(device->CreateTexture2D(&d, &data, &scene[e])));
        REQUIRE(SUCCEEDED(device->CreateRenderTargetView(scene[e].Get(), nullptr, &view[e])));
    }
    d.Usage=D3D11_USAGE_STAGING; d.CPUAccessFlags=D3D11_CPU_ACCESS_READ; d.BindFlags=0;
    for (int i=0;i<2;++i) {
        d.Format=i ? DXGI_FORMAT_R32_FLOAT : DXGI_FORMAT_R16G16_FLOAT;
        REQUIRE(SUCCEEDED(device->CreateTexture2D(&d, nullptr, &staging[i])));
    }
    eyedepth::Camera cur[2]{}, prev[2]{};
    for (int e=0;e<2;++e) {
        cur[e].rot[0]=cur[e].rot[4]=cur[e].rot[8]=1;
        cur[e].tan[0]=cur[e].tan[3]=-1; cur[e].tan[1]=cur[e].tan[2]=1;
        prev[e]=cur[e]; prev[e].pos[0]=e ? .1f : -.1f;
    }
    auto capture = [&] {
        for (int e=0;e<2;++e) {
            eyedepth::OnEye(e);
            auto* target=view[e].Get();
            eyedepth::OnTargets(ctx.Get(), 1, &target, nullptr);
        }
    };
    // A right-eye target still bound for writing must use a snapshot and stay bound.
    auto* active=view[1].Get();
    ctx->OMSetRenderTargets(1, &active, nullptr);
    capture();
    REQUIRE(eyedepth::TakeFrame(ctx.Get(), w, h, true) && eyedepth::Depth(1)!=scene[1].Get());
    ComPtr<ID3D11RenderTargetView> check;
    ctx->OMGetRenderTargets(1, &check, nullptr);
    REQUIRE(check.Get()==active);
    ctx->OMSetRenderTargets(0,nullptr,nullptr);
    eyedepth::DiscardTiming(ctx.Get());
    // An early return during motion setup must retire the borrowed view and timing scope.
    capture();
    REQUIRE(eyedepth::TakeFrame(ctx.Get(),w,h,true));
    ID3D11Texture2D* failedDepth[]{eyedepth::Depth(0),eyedepth::Depth(1)};
    ID3D11Texture2D *unusedMv[2]{}, *unusedNear[2]{};
    REQUIRE(failedDepth[1]==scene[1].Get());
    REQUIRE(!eyedepth::Build(ctx.Get(),failedDepth,0,cur,prev,unusedMv,unusedNear));
    REQUIRE(!eyedepth::Depth(1));
    std::vector<UINT> expected[4];
    const int count=bench ? 96 : 2;
    for (int pass=-2;pass<(bench ? 12 : 2);++pass) {
        const bool direct=(pass&3)==1 || (pass&3)==2;
        ID3D11Texture2D *mv[2]{}, *nr[2]{};
        const auto start=std::chrono::steady_clock::now();
        for (int k=0;k<count;++k) {
            capture();
            REQUIRE(eyedepth::TakeFrame(ctx.Get(), w, h, direct));
            ID3D11Texture2D* dep[]{eyedepth::Depth(0),eyedepth::Depth(1)};
            REQUIRE(dep[0] && dep[1] && dep[0]!=scene[0].Get() && (dep[1]==scene[1].Get())==direct);
            REQUIRE(eyedepth::Build(ctx.Get(),dep,1000,cur,prev,mv,nr));
            REQUIRE(!direct || !eyedepth::Depth(1));
        }
        // Drain once per batch. No readback in the mod.
        ComPtr<ID3D11Query> done;
        const D3D11_QUERY_DESC query{D3D11_QUERY_EVENT,0};
        REQUIRE(SUCCEEDED(device->CreateQuery(&query,&done)));
        ctx->End(done.Get()); ctx->Flush();
        HRESULT hr=S_FALSE;
        while ((hr=ctx->GetData(done.Get(),nullptr,0,D3D11_ASYNC_GETDATA_DONOTFLUSH))==S_FALSE) {
            REQUIRE(std::chrono::steady_clock::now()-start < std::chrono::seconds(10));
            SwitchToThread();
        }
        REQUIRE(hr==S_OK);
        const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count()/count;
        for (int i=0;i<4;++i) {
            auto* st=staging[i%2].Get();
            ctx->CopyResource(st,(i%2 ? nr : mv)[i/2]);
            D3D11_MAPPED_SUBRESOURCE map{};
            REQUIRE(SUCCEEDED(ctx->Map(st,0,D3D11_MAP_READ,0,&map)));
            if (pass==-2) expected[i].resize(size_t(w)*h);
            for (UINT y=0;y<h;++y) {
                const auto* row=static_cast<const unsigned char*>(map.pData)+y*map.RowPitch;
                auto* ref=expected[i].data()+size_t(y)*w;
                if (pass==-2) std::memcpy(ref,row,4*w);
                else REQUIRE(!std::memcmp(ref,row,4*w));
            }
            ctx->Unmap(st,0);
        }
        REQUIRE(expected[0]!=expected[2] && expected[1]!=expected[3]);
        if (pass>=0) std::printf("direct=%d size=%ux%u n=%d batch_ms=%.6f mismatch=0\n",direct,w,h,count,ms);
    }
    REQUIRE(SUCCEEDED(device->GetDeviceRemovedReason()));
    std::filesystem::remove(ini);
    std::filesystem::remove(log);
    std::filesystem::remove(root);
    return 0;
}
