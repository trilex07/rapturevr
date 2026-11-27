// See prompt_draw.h.
#include "prompt_draw.h"
#include "gfx_probe.h"
#include "hud_place.h"
#include "xr_hud.h"
#include "video_wide.h"
#include "vr_camera.h"
#include "xr_icon.h"
#include "xr_screen.h"

#include <Windows.h>
#include <d3d11.h>

#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace promptdraw {
namespace {
std::filesystem::path logPath;
Options options;

void Log(const char* format, ...)
{
    FILE* file{};
    if (_wfopen_s(&file, logPath.c_str(), L"a") || !file) return;
    va_list arguments;
    va_start(arguments, format);
    vfprintf(file, format, arguments);
    va_end(arguments);
    fclose(file);
}

template <class T> void Release(T*& p) { if (p) { p->Release(); p = nullptr; } }

// The prompt area as fractions of the target: E033/E034 measured the bottom dot (x 1250–1304, y 1173–1229 of 2560x1440);
// e36-pd1 showed the whole four-dot diamond is about 1180–1372 x 1090–1290, so the box covers that with a margin.
double boxX0 = 0.440, boxX1 = 0.560, boxY0 = 0.700, boxY1 = 0.930;   // E065: PromptTraceBox overrides (lab)

// --- signature of the prompt draws (E036, e36-pd1): the four-dot prompt is drawn as Scaleform vector shapes,
// 5 DrawIndexed (triangle list) per eye straight into each eye texture just before the final compositor, with a
// 64x64 R32G32B32A32_FLOAT texture in PS slot 0. No other draw in the traced frames used such a texture (menus,
// loading, scene). Pointer identities are per process, so the texture is recognised by its description.
// --- state cached from the hooks (render thread only; identities, no references held) ---
void* curShader{};
ID3D11ShaderResourceView* curSrv[8]{};
constexpr unsigned minSceneDraws = 500;   // gameplay frames have >1300 draws; menu / loading frames 7–87 (e36-pd1)
std::unordered_map<ID3D11ShaderResourceView*, int> fillTextures;   // 0 none, 1 = 64x64 float fill, 2 = eye-sized 8-bit (E048)
std::unordered_map<ID3D11Resource*, bool> eyeSized;
std::unordered_map<ID3D11RenderTargetView*, ID3D11Resource*> eyeTargets;
bool slot0Fill{};
int slot0FillKind{};
ID3D11Resource* targetRes{};
long framePromptDraws{}, frameAllDraws{};
int missingFrames{1 << 20}, presentFrames{};
bool promptOn{};
long statFrames{}, statPromptFrames{}, statHidden{}, statShows{}, statDeskSkipped{}, statCrosshairFrames{};
DWORD statLast{};


// E065: eye images are not 16:9 since E055 (canted eyes 2672x2728, aspect 0.98); every "eye-sized" test below used
// aspect 1.70-1.86, so in XR the compositor pair was never learned (a 1920x1080 menu pair stayed) and the prompt was
// never seen at the canted size (user: no interaction icon later in the game). Eye-like = large, aspect 0.85-1.90.
bool EyeLike(unsigned w, unsigned h)
{
    const double aspect = h ? static_cast<double>(w) / h : 0;
    return w >= 1280 && h >= 720 && aspect > 0.85 && aspect < 1.90;
}
// E065 (L2 e65-sub2): at the canted size the scene also renders into same-size R8G8B8A8_TYPELESS targets with world
// draws, so "eye-sized" alone moved/hid world geometry (75 hidden draws per frame, a darkened slab in the eye image).
// Eye texture = exactly the learned compositor inputs' size and format; fill texture = that size, 8-bit RGBA.
UINT eyeW{}, eyeH{};
DXGI_FORMAT eyeFormat{};
bool IsEyeTexture(unsigned w, unsigned h, DXGI_FORMAT f) { return eyeW && w == eyeW && h == eyeH && f == eyeFormat; }

int FillTextureKind(ID3D11ShaderResourceView* view)
{
    if (!view) return 0;
    auto found = fillTextures.find(view);
    if (found != fillTextures.end()) return found->second;
    int match = 0;
    D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
    view->GetDesc(&vd);
    if (vd.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D) {
        ID3D11Resource* r{};
        view->GetResource(&r);
        ID3D11Texture2D* t{};
        if (r && SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t)))) {
            D3D11_TEXTURE2D_DESC d{};
            t->GetDesc(&d);
            match = d.Width == 64 && d.Height == 64 && d.Format == DXGI_FORMAT_R32G32B32A32_FLOAT && d.MipLevels == 1 && d.ArraySize == 1 ? 1 : 0;
            // E048 (L3 e48-door1/3, 2592x1456, sharpening on): the same five vector draws per eye now carry an eye-sized
            // 8-bit texture in slot 0 instead of the 64x64 fill. Text glyphs use small atlases, so they do not match.
            if (!match && eyeW && d.Width == eyeW && d.Height == eyeH && d.MipLevels == 1 && d.ArraySize == 1 &&
                (d.Format == DXGI_FORMAT_R8G8B8A8_UNORM || d.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || d.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS))
                match = 2;
        }
        Release(t);
        Release(r);
    }
    if (fillTextures.size() > 8192) fillTextures.clear();   // views get recycled; never let the cache grow without bound
    fillTextures[view] = match;
    return match;
}

// Resource behind a render-target view (identity only), cached per view.
ID3D11Resource* TargetResource(ID3D11RenderTargetView* view)
{
    if (!view) return nullptr;
    auto found = eyeTargets.find(view);
    if (found != eyeTargets.end()) return found->second;
    ID3D11Resource* r{};
    view->GetResource(&r);
    ID3D11Resource* id = r;
    Release(r);   // the game owns it; we keep the identity only
    if (eyeTargets.size() > 4096) eyeTargets.clear();
    eyeTargets[view] = id;
    return id;
}

// e36-pd3: the fill texture alone also matched other draws (up to ~70 per frame away from the prompt), so the prompt
// draw must also go straight into an eye texture, i.e. one of the two inputs of the game's final compositor:
// Draw(4) with PS slots 0 and 1 holding two different 16:9 textures of identical size and format (e36-pd1:
// 2560x1440 R8G8B8A8_UNORM_SRGB). Only the tonemap and the HUD write into those (e36-pd1 trace).
ID3D11Resource* eyeInputs[2]{};
// E043: at eye sizes above ~3200 px a post-process pass at 0.4 scale (1440x809 R16G16B16A16 at 3600x2024) also passes
// the size test and alternated with the real compositor every frame, so the eye inputs were wrong half the frame and no
// prompt was ever seen (L4 play1: promptFrames=0, 14k "compositor eye inputs" lines). Now the largest qualifying pair
// of the frame wins and is committed at Present; the pair in use during a frame is the previous frame's.
ID3D11Resource* frameBest[2]{};
D3D11_TEXTURE2D_DESC frameBestDesc{};
unsigned long long frameBestArea{};
ID3D11ShaderResourceView* candFrom[2]{};
bool candOk{};
ID3D11Resource* candRes[2]{};
D3D11_TEXTURE2D_DESC candDesc{};
void LearnCompositor()
{
    if (!curSrv[0] || !curSrv[1] || curSrv[0] == curSrv[1]) return;
    if (curSrv[0] != candFrom[0] || curSrv[1] != candFrom[1]) {
        ID3D11Resource* r[2]{};
        D3D11_TEXTURE2D_DESC d[2]{};
        bool ok = true;
        for (int i = 0; i < 2; ++i) {
            curSrv[i]->GetResource(&r[i]);
            ID3D11Texture2D* t{};
            if (r[i] && SUCCEEDED(r[i]->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t)))) t->GetDesc(&d[i]);
            else ok = false;
            Release(t);
        }
        ok = ok && r[0] != r[1] && d[0].Width == d[1].Width && d[0].Height == d[1].Height && d[0].Format == d[1].Format &&
             EyeLike(d[0].Width, d[0].Height) && d[0].SampleDesc.Count == 1 && d[0].MipLevels == 1;
        candFrom[0] = curSrv[0]; candFrom[1] = curSrv[1];
        candOk = ok; candRes[0] = r[0]; candRes[1] = r[1]; candDesc = d[0];
        Release(r[0]); Release(r[1]);   // identities only
    }
    if (!candOk) return;
    const unsigned long long area = static_cast<unsigned long long>(candDesc.Width) * candDesc.Height;
    // E048: the LAST of the largest wins (the final compositor runs last before Present). E043 kept the first, and the
    // engine sharpening pass (r_Sharpening, also E043) draws earlier with two eye-sized inputs -> wrong pair, no prompt
    // ever matched in L4 play2 although the four dots were on screen.
    if (area >= frameBestArea) {
        frameBestArea = area;
        frameBest[0] = candRes[0]; frameBest[1] = candRes[1];
        frameBestDesc = candDesc;
    }
}
void CommitCompositorAtPresent()
{
    if (frameBestArea && (frameBest[0] != eyeInputs[0] || frameBest[1] != eyeInputs[1])) {
        eyeInputs[0] = frameBest[0]; eyeInputs[1] = frameBest[1];
        eyeW = frameBestDesc.Width; eyeH = frameBestDesc.Height; eyeFormat = frameBestDesc.Format;
        fillTextures.clear(); eyeSized.clear();   // E065: both tests depend on the eye description
        Log("prompt-draw: compositor eye inputs %p / %p (%ux%u f%d)\n", static_cast<void*>(eyeInputs[0]), static_cast<void*>(eyeInputs[1]),
            frameBestDesc.Width, frameBestDesc.Height, static_cast<int>(frameBestDesc.Format));
    }
    frameBestArea = 0;
    frameBest[0] = frameBest[1] = nullptr;
    candFrom[0] = candFrom[1] = nullptr;   // views may be recycled between frames
}

unsigned BitsPerPixel(DXGI_FORMAT f)
{
    const int v = static_cast<int>(f);
    if (v >= 1 && v <= 4) return 128;
    if (v >= 5 && v <= 8) return 96;
    if (v >= 9 && v <= 22) return 64;
    if ((v >= 23 && v <= 47) || (v >= 67 && v <= 69) || (v >= 87 && v <= 93)) return 32;
    if ((v >= 48 && v <= 59) || v == 85 || v == 86) return 16;
    if (v >= 60 && v <= 65) return 8;
    return 0;
}


// --- diagnostic frame ---
struct Staging { DXGI_FORMAT format; UINT w, h; ID3D11Texture2D* texture; };
std::vector<Staging> stagings;
ID3D11Device* device{};
DWORD lastTrace{};
int traceEvent{};
bool tracing{};
long frameDraws{}, frameChecked{}, frameChanged{}, frameLogged{};
constexpr long maxChecked = 12000, maxLogged = 96;
struct Pending {
    bool valid{};
    ID3D11Texture2D* target{};   // reference held between draw and after
    UINT sub{}, x0{}, y0{}, w{}, h{}, bpp{};
    D3D11_TEXTURE2D_DESC desc{};
    std::vector<std::uint8_t> before;
} pending;
std::vector<std::uint8_t> afterBytes;

ID3D11Texture2D* StagingFor(DXGI_FORMAT format, UINT w, UINT h)
{
    for (auto& s : stagings) if (s.format == format && s.w == w && s.h == h) return s.texture;
    D3D11_TEXTURE2D_DESC d{};
    d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1; d.Format = format; d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_STAGING; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* t{};
    if (!device || FAILED(device->CreateTexture2D(&d, nullptr, &t))) return nullptr;
    stagings.push_back({format, w, h, t});
    return t;
}

bool ReadBox(ID3D11DeviceContext* context, std::vector<std::uint8_t>& out)
{
    ID3D11Texture2D* staging = StagingFor(pending.desc.Format, pending.w, pending.h);
    if (!staging) return false;
    D3D11_BOX box{pending.x0, pending.y0, 0, pending.x0 + pending.w, pending.y0 + pending.h, 1};
    context->CopySubresourceRegion(staging, 0, 0, 0, 0, pending.target, pending.sub, &box);
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(context->Map(staging, 0, D3D11_MAP_READ, 0, &m))) return false;
    const UINT row = pending.w * pending.bpp / 8;
    out.resize(static_cast<size_t>(row) * pending.h);
    for (UINT y = 0; y < pending.h; ++y)
        std::memcpy(out.data() + static_cast<size_t>(row) * y, static_cast<const std::uint8_t*>(m.pData) + static_cast<size_t>(m.RowPitch) * y, row);
    context->Unmap(staging, 0);
    return true;
}

void DescribeSrv(ID3D11ShaderResourceView* view, char* text, size_t size)
{
    if (!view) { snprintf(text, size, "-"); return; }
    ID3D11Resource* r{};
    view->GetResource(&r);
    ID3D11Texture2D* t{};
    if (r && SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t)))) {
        D3D11_TEXTURE2D_DESC d{};
        t->GetDesc(&d);
        snprintf(text, size, "%p(%ux%u f%d m%u a%u)", static_cast<void*>(t), d.Width, d.Height, static_cast<int>(d.Format), d.MipLevels, d.ArraySize);
    } else {
        snprintf(text, size, "%p(non-2D)", static_cast<void*>(r));
    }
    Release(t);
    Release(r);
}

void LogChanged(ID3D11DeviceContext* context, const gfx::DrawCall& call, long changed, UINT bx0, UINT by0, UINT bx1, UINT by1,
                const double mean[4])
{
    ID3D11VertexShader* vs{};
    context->VSGetShader(&vs, nullptr, nullptr);
    D3D11_VIEWPORT vp{}; UINT vpCount = 1;
    context->RSGetViewports(&vpCount, &vp);
    D3D11_RECT sc{}; UINT scCount = 1;
    context->RSGetScissorRects(&scCount, &sc);
    ID3D11BlendState* blend{}; float factor[4]{}; UINT mask{};
    context->OMGetBlendState(&blend, factor, &mask);
    D3D11_BLEND_DESC bd{};
    if (blend) blend->GetDesc(&bd);
    D3D11_PRIMITIVE_TOPOLOGY topo{};
    context->IAGetPrimitiveTopology(&topo);
    ID3D11Buffer* vb{}; UINT stride{}, offset{};
    context->IAGetVertexBuffers(0, 1, &vb, &stride, &offset);
    ID3D11Buffer* ib{}; DXGI_FORMAT ibFormat{}; UINT ibOffset{};
    context->IAGetIndexBuffer(&ib, &ibFormat, &ibOffset);
    ID3D11InputLayout* layout{};
    context->IAGetInputLayout(&layout);
    char s0[96], s1[96], s2[96], s3[96];
    DescribeSrv(curSrv[0], s0, sizeof s0); DescribeSrv(curSrv[1], s1, sizeof s1);
    DescribeSrv(curSrv[2], s2, sizeof s2); DescribeSrv(curSrv[3], s3, sizeof s3);
    Log("prompt-draw: e%d #%ld kind=%d count=%u inst=%u start=%u base=%d rt=%p %ux%u f%d changed=%ld box=%u,%u-%u,%u "
        "mean=%.0f,%.0f,%.0f,%.0f ps=%p vs=%p layout=%p srv0=%s srv1=%s srv2=%s srv3=%s vp=%.0f,%.0f,%.0f,%.0f sc=%ld,%ld,%ld,%ld(n%u) "
        "blend=%p en=%d src=%d dst=%d topo=%d vb=%p stride=%u off=%u ib=%p f%d off=%u\n",
        traceEvent, frameDraws, call.kind, call.count, call.instances, call.start, call.base, static_cast<void*>(pending.target),
        pending.desc.Width, pending.desc.Height, static_cast<int>(pending.desc.Format), changed, bx0, by0, bx1, by1,
        mean[0], mean[1], mean[2], mean[3], curShader, static_cast<void*>(vs), static_cast<void*>(layout), s0, s1, s2, s3,
        vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height, sc.left, sc.top, sc.right, sc.bottom, scCount,
        static_cast<void*>(blend), bd.RenderTarget[0].BlendEnable, bd.RenderTarget[0].SrcBlend, bd.RenderTarget[0].DestBlend,
        static_cast<int>(topo), static_cast<void*>(vb), stride, offset, static_cast<void*>(ib), static_cast<int>(ibFormat), ibOffset);
    Release(vs); Release(blend); Release(vb); Release(ib); Release(layout);
}

// --- hooks ---
void OnInstall(ID3D11Device* d, ID3D11DeviceContext*)
{
    device = d;   // identity; the game keeps it alive for the process lifetime
    Log("prompt-draw: draw client installed (trace every %u ms, signal=%d hide=%d)\n", options.traceEveryMs, options.signal, options.hide);
}
void OnPSResources(unsigned start, unsigned count, ID3D11ShaderResourceView* const* views)
{
    for (unsigned i = 0; i < count; ++i)
        if (start + i < 8) curSrv[start + i] = views ? views[i] : nullptr;
    if (options.signal && start == 0 && count) { slot0FillKind = FillTextureKind(views ? views[0] : nullptr); slot0Fill = slot0FillKind != 0; }
}
void OnTargets(ID3D11DeviceContext*, unsigned count, ID3D11RenderTargetView* const* views, ID3D11DepthStencilView*)
{
    if (options.signal || options.hudPlace || options.uiRects || options.wide2d) targetRes = count && views ? TargetResource(views[0]) : nullptr;
}
void OnPSShader(void* shader) { curShader = shader; }

// E048 HUD census: every draw that writes into an eye image (compositor input) in a scene frame, with its PS slot 0
// texture, pixel shader and scissor rectangle (Scaleform draws are scissored to their element), to tell the game's
// pad-picture prompts apart from the four-dot interaction prompt.
bool censusFrame{};
DWORD censusLast{};
int censusLogged{}, censusEvent{};
void TexDesc(ID3D11ShaderResourceView* v, unsigned& w, unsigned& h, int& fmt, ID3D11Resource** id = nullptr)
{
    w = h = 0; fmt = 0;
    if (!v) return;
    ID3D11Resource* r{}; v->GetResource(&r);
    if (id) *id = r;
    ID3D11Texture2D* t{};
    if (r && SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t)))) { D3D11_TEXTURE2D_DESC d{}; t->GetDesc(&d); w = d.Width; h = d.Height; fmt = static_cast<int>(d.Format); }
    Release(t); Release(r);
}
void TargetDesc(ID3D11DeviceContext* context, unsigned& w, unsigned& h, int& fmt)
{
    w = h = 0; fmt = 0;
    ID3D11RenderTargetView* rtv{}; context->OMGetRenderTargets(1, &rtv, nullptr);
    if (!rtv) return;
    ID3D11Resource* r{}; rtv->GetResource(&r); Release(rtv);
    ID3D11Texture2D* t{};
    if (r && SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t)))) { D3D11_TEXTURE2D_DESC d{}; t->GetDesc(&d); w = d.Width; h = d.Height; fmt = static_cast<int>(d.Format); }
    Release(t); Release(r);
}
// E065 census: the last draws of the frame into ANY eye-size target (any format), with the view format, blend and the
// PS slot 0 texture, kept in a ring and written at Present (the HUD is drawn at the end of the frame).
struct EyeDrawNote { long n; int kind; unsigned count; unsigned sw, sh; int sf; ID3D11Resource* rt; int rtFmt, viewFmt, blend; void* ps; long sc[4]; };
std::vector<EyeDrawNote> eyeNotes;
void NoteEyeDraw(ID3D11DeviceContext* context, const gfx::DrawCall& call)
{
    if (!censusFrame || !eyeW) return;
    ID3D11RenderTargetView* rtv{}; context->OMGetRenderTargets(1, &rtv, nullptr);
    if (!rtv) return;
    D3D11_RENDER_TARGET_VIEW_DESC vd{}; rtv->GetDesc(&vd);
    ID3D11Resource* r{}; rtv->GetResource(&r); Release(rtv);
    ID3D11Texture2D* t{}; D3D11_TEXTURE2D_DESC d{};
    if (r && SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t)))) t->GetDesc(&d);
    Release(t);
    ID3D11Resource* id = r; Release(r);
    if (d.Width != eyeW || d.Height != eyeH) return;
    EyeDrawNote e{frameAllDraws, call.kind, call.count, 0, 0, 0, id, static_cast<int>(d.Format), static_cast<int>(vd.Format), 0, curShader, {}};
    TexDesc(curSrv[0], e.sw, e.sh, e.sf);
    ID3D11BlendState* b{}; float f[4]; UINT m{}; context->OMGetBlendState(&b, f, &m);
    if (b) { D3D11_BLEND_DESC bd{}; b->GetDesc(&bd); e.blend = bd.RenderTarget[0].BlendEnable ? 1 : 0; Release(b); }
    D3D11_RECT sc{}; UINT n = 1; context->RSGetScissorRects(&n, &sc);
    e.sc[0] = sc.left; e.sc[1] = sc.top; e.sc[2] = sc.right; e.sc[3] = sc.bottom;
    eyeNotes.push_back(e);
    if (eyeNotes.size() > 400) eyeNotes.erase(eyeNotes.begin(), eyeNotes.begin() + 100);
}
void FlushEyeNotes()
{
    const size_t from = eyeNotes.size() > 160 ? eyeNotes.size() - 160 : 0;
    for (size_t i = from; i < eyeNotes.size(); ++i) {
        const EyeDrawNote& e = eyeNotes[i];
        Log("hud-eye: e%d #%ld kind=%d count=%u srv0=%ux%u f%d rt=%p f%d view f%d%s blend=%d ps=%p sc=%ld,%ld,%ld,%ld\n", censusEvent, e.n, e.kind, e.count,
            e.sw, e.sh, e.sf, static_cast<void*>(e.rt), e.rtFmt, e.viewFmt, e.rt == eyeInputs[0] ? " =eye0" : e.rt == eyeInputs[1] ? " =eye1" : "",
            e.blend, e.ps, e.sc[0], e.sc[1], e.sc[2], e.sc[3]);
    }
    eyeNotes.clear();
}

bool TextAtlas(ID3D11ShaderResourceView* view);
// E067 census: every text (A8/R8 glyph cache) or 64x64 vector-fill draw of the census frame, whatever its target, with the
// target's identity, size and format, blend, viewport and scissor (the 160-draw eye ring above is flooded by world draws).
int hudTextLogged{};
void NoteHudText(ID3D11DeviceContext* context, const gfx::DrawCall& call)
{
    if (!censusFrame || hudTextLogged >= 240) return;
    const bool text = TextAtlas(curSrv[0]);
    if (!text && slot0FillKind != 1) return;
    ++hudTextLogged;
    unsigned tw, th, sw, sh; int tf, sf; TargetDesc(context, tw, th, tf); TexDesc(curSrv[0], sw, sh, sf);
    D3D11_VIEWPORT vp{}; UINT nv = 1; context->RSGetViewports(&nv, &vp);
    D3D11_RECT sc{}; UINT n = 1; context->RSGetScissorRects(&n, &sc);
    ID3D11BlendState* b{}; float f[4]; UINT m{}; context->OMGetBlendState(&b, f, &m);
    int blend = -1; if (b) { D3D11_BLEND_DESC bd{}; b->GetDesc(&bd); blend = bd.RenderTarget[0].BlendEnable ? 1 : 0; Release(b); }
    Log("hud-text: e%d #%ld %s kind=%d count=%u srv0=%ux%u f%d -> rt=%p %ux%u f%d%s blend=%d ps=%p vp=%.0f,%.0f,%.0fx%.0f sc=%ld,%ld,%ld,%ld\n",
        censusEvent, frameAllDraws, text ? "TEXT" : "FILL", call.kind, call.count, sw, sh, sf, static_cast<void*>(targetRes), tw, th, tf,
        targetRes == eyeInputs[0] ? " =eye0" : targetRes == eyeInputs[1] ? " =eye1" : "", blend, curShader, vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height,
        sc.left, sc.top, sc.right, sc.bottom);
}

void Census(ID3D11DeviceContext* context, const gfx::DrawCall& call)
{
    NoteEyeDraw(context, call);
    NoteHudText(context, call);
    if (!censusFrame || censusLogged >= 120) return;
    // E048: every fill-texture (four-dot) draw whatever its target, and every Draw(4) with two inputs (compositor-like
    // passes), so the real final compositor and the target of the prompt draws can be read off one frame.
    if ((slot0Fill && call.kind == 0) || (call.kind == 1 && call.count == 4 && curSrv[0] && curSrv[1])) {
        ++censusLogged;
        unsigned w0, h0, w1, h1, tw, th; int f0, f1, tf;
        ID3D11Resource* r0{}; ID3D11Resource* r1{};
        TexDesc(curSrv[0], w0, h0, f0, &r0); TexDesc(curSrv[1], w1, h1, f1, &r1); TargetDesc(context, tw, th, tf);
        if (!(slot0Fill && call.kind == 0) && w0 < 1280) { --censusLogged; return; }
        Log("hud-census: e%d #%ld %s srv0=%p %ux%u f%d srv1=%p %ux%u f%d -> rt=%p %ux%u f%d ps=%p tracked=%p/%p\n", censusEvent, frameAllDraws,
            slot0Fill && call.kind == 0 ? "FILL" : "draw4", static_cast<void*>(r0), w0, h0, f0, static_cast<void*>(r1), w1, h1, f1, static_cast<void*>(targetRes),
            tw, th, tf, curShader, static_cast<void*>(eyeInputs[0]), static_cast<void*>(eyeInputs[1]));
        return;
    }
    // E048: UI-like draws: small or no PS slot 0 texture into an eye-sized 8-bit target (any target, not only the pair).
    {
        unsigned tw, th; int tf; TargetDesc(context, tw, th, tf);
        unsigned w0, h0; int f0; TexDesc(curSrv[0], w0, h0, f0);
        if (tw >= 1280 && (tf == 28 || tf == 29 || tf == 27) && w0 < 1024 && frameAllDraws >= minSceneDraws) {
            ++censusLogged;
            D3D11_RECT sc{}; UINT n = 1; context->RSGetScissorRects(&n, &sc);
            Log("hud-census: e%d #%ld UI kind=%d count=%u srv0=%ux%u f%d -> rt=%p %ux%u f%d ps=%p scissor=%ld,%ld,%ld,%ld fill=%d\n", censusEvent, frameAllDraws,
                call.kind, call.count, w0, h0, f0, static_cast<void*>(targetRes), tw, th, tf, curShader, sc.left, sc.top, sc.right, sc.bottom, slot0Fill ? 1 : 0);
            return;
        }
    }
    if (!targetRes || (targetRes != eyeInputs[0] && targetRes != eyeInputs[1]) || frameAllDraws < minSceneDraws) return;
    ++censusLogged;
    unsigned w = 0, h = 0; int fmt = 0;
    if (ID3D11ShaderResourceView* v = curSrv[0]) {
        ID3D11Resource* r{}; v->GetResource(&r);
        ID3D11Texture2D* t{};
        if (r && SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t)))) { D3D11_TEXTURE2D_DESC d{}; t->GetDesc(&d); w = d.Width; h = d.Height; fmt = static_cast<int>(d.Format); }
        Release(t); Release(r);
    }
    D3D11_RECT sc{}; UINT n = 1; context->RSGetScissorRects(&n, &sc);
    Log("hud-census: e%d #%ld eye=%d kind=%d count=%u srv0=%ux%u f%d ps=%p scissor=%ld,%ld,%ld,%ld(n%u)\n", censusEvent, frameAllDraws,
        targetRes == eyeInputs[0] ? 0 : 1, call.kind, call.count, w, h, fmt, curShader, sc.left, sc.top, sc.right, sc.bottom, n);
}

// E048: every other HUD draw into the eye images (not the four-dot prompt) is logged once per distinct look (slot-0
// texture size/format, draw kind), up to 64 lines per process, so the game's pad-picture tutorial prompts can be
// identified from an ordinary play session and replaced later.
// E069 lab (PromptSigDiag=1): every distinct signature of an indexed draw in a scene frame whose PS slot 0 is eye-sized or
// 64x64 (any format) and whose target is eye-sized (any format), up to 48 lines - finds the prompt fill variant with sharpening.
void PromptSigDiag(ID3D11DeviceContext* context, const gfx::DrawCall& call)
{
    static int lines{};
    static std::vector<unsigned long long> seen;
    if (!options.sigDiag || lines >= 48 || call.kind != 0 || !curSrv[0] || !eyeW || frameAllDraws < minSceneDraws) return;
    unsigned sw, sh, tw, th; int sf, tf; TexDesc(curSrv[0], sw, sh, sf);
    if (!((sw == eyeW && sh == eyeH) || (sw == 64 && sh == 64))) return;
    TargetDesc(context, tw, th, tf);
    if (tw != eyeW || th != eyeH) return;
    unsigned s1w = 0, s1h = 0; int s1f = 0; if (curSrv[1]) TexDesc(curSrv[1], s1w, s1h, s1f);
    const unsigned long long key = (static_cast<unsigned long long>(sw) << 48) ^ (static_cast<unsigned long long>(sf) << 40) ^ (static_cast<unsigned long long>(tf) << 32) ^
        (static_cast<unsigned long long>(s1f) << 24) ^ (targetRes == eyeInputs[0] || targetRes == eyeInputs[1] ? 1ull << 20 : 0) ^ reinterpret_cast<uintptr_t>(curShader);
    for (unsigned long long k : seen) if (k == key) return;
    seen.push_back(key); ++lines;
    Log("prompt-sig: count=%u srv0=%ux%u f%d srv1=%ux%u f%d -> rt %ux%u f%d%s ps=%p fillKind=%d frameDraw=%ld tick=%lu\n", call.count, sw, sh, sf, s1w, s1h, s1f, tw, th, tf,
        targetRes == eyeInputs[0] ? " =eye0" : targetRes == eyeInputs[1] ? " =eye1" : "", curShader, slot0FillKind, frameAllDraws, GetTickCount());
}

void NoteOtherHud(ID3D11DeviceContext* context, const gfx::DrawCall& call)
{
    static std::vector<unsigned long long> seen;
    if (seen.size() >= 64 || slot0Fill || !targetRes || (targetRes != eyeInputs[0] && targetRes != eyeInputs[1]) || frameAllDraws < minSceneDraws) return;
    if (call.kind == 1 && call.count == 4) return;   // full-screen passes (tonemap / compositor helpers)
    unsigned w = 0, h = 0; int f = 0;
    if (ID3D11ShaderResourceView* v = curSrv[0]) {
        ID3D11Resource* r{}; v->GetResource(&r);
        ID3D11Texture2D* t{};
        if (r && SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t)))) { D3D11_TEXTURE2D_DESC d{}; t->GetDesc(&d); w = d.Width; h = d.Height; f = static_cast<int>(d.Format); }
        Release(t); Release(r);
    }
    const unsigned long long key = (static_cast<unsigned long long>(w) << 40) | (static_cast<unsigned long long>(h) << 20) | (static_cast<unsigned long long>(f) << 4) | call.kind;
    for (auto k : seen) if (k == key) return;
    seen.push_back(key);
    D3D11_RECT sc{}; UINT n = 1; context->RSGetScissorRects(&n, &sc);
    Log("hud-other: kind=%d count=%u srv0=%ux%u f%d ps=%p scissor=%ld,%ld,%ld,%ld frameDraw=%ld tick=%lu\n", call.kind, call.count, w, h, f, curShader,
        sc.left, sc.top, sc.right, sc.bottom, frameAllDraws, GetTickCount());
}

// E049 (L4 play3 at 3056x1720): only 5 of the 10 prompt draws per frame went into the tracked pair, so the dots stayed in
// one eye. Any eye-sized 16:9 8-bit target now counts (cached per render-target resource).
bool EyeSizedTarget(ID3D11DeviceContext* context)
{
    if (!targetRes) return false;
    auto it = eyeSized.find(targetRes);
    if (it != eyeSized.end()) return it->second;
    bool ok = false;
    ID3D11RenderTargetView* rtv{}; context->OMGetRenderTargets(1, &rtv, nullptr);
    if (rtv) {
        ID3D11Resource* r{}; rtv->GetResource(&r); Release(rtv);
        ID3D11Texture2D* t{};
        if (r && SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t)))) {
            D3D11_TEXTURE2D_DESC d{}; t->GetDesc(&d);
            ok = IsEyeTexture(d.Width, d.Height, d.Format) && d.SampleDesc.Count == 1;
        }
        Release(t); Release(r);
    }
    if (eyeSized.size() > 4096) eyeSized.clear();
    eyeSized[targetRes] = ok;
    return ok;
}

// --- E065 HUD placement (subtitles) ---
// Per frame: the eye targets in draw order (identity) and the target pixel of the anchor per eye, computed lazily from the
// eye poses vr_camera matched for this frame. A moved draw keeps the game's viewport/scissor to put back in `after`.
struct HudFrame {
    bool computed{}, ok{};
    double tx[2]{}, ty[2]{};
    bool toned[2]{};
    bool textSeen{};   // E067: a text draw went into an eye texture this frame
    bool layer{}, canvasCleared{};   // E069: text went to the text layer's canvas this frame
    ID3D11Resource* textTarget[2]{};   // E067: eye textures in the order the text reached them (left first)
} hud;
long statTextDraws{};
struct HudRestore {
    bool active{};
    D3D11_VIEWPORT vp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
    UINT vpCount{};
    D3D11_RECT sc[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
    UINT scCount{};
    bool targets{};   // E069: render target / blend state replaced (text layer canvas)
    ID3D11RenderTargetView* rtv{}; ID3D11DepthStencilView* dsv{}; ID3D11BlendState* blend{};
    FLOAT blendFactor[4]{}; UINT sampleMask{0xffffffff};
} hudRestore;
long statHudMoved{}, statHudFrames{}, statHudRefused{}, statHudLayerSkipped{}, statFill2Relaxed{};
bool hudMovedThisFrame{};
int hudLogged{};

// E067: Scaleform text = glyph-cache texture in PS slot 0, single-channel 8-bit (A8 / R8), 128..4096 px (menu census:
// 1024x1024 A8_UNORM with the text pixel shader). Images (BC atlases), vector fills (64x64 float) and full-screen passes
// are not text.
std::unordered_map<ID3D11ShaderResourceView*, bool> textAtlasOk;
bool TextAtlas(ID3D11ShaderResourceView* view)
{
    if (!view) return false;
    auto it = textAtlasOk.find(view);
    if (it != textAtlasOk.end()) return it->second;
    unsigned w, h; int f; TexDesc(view, w, h, f);
    const bool ok = (f == DXGI_FORMAT_A8_UNORM || f == DXGI_FORMAT_R8_UNORM || f == DXGI_FORMAT_R8_TYPELESS) && w >= 128 && w <= 4096 && h >= 128 && h <= 4096;
    if (textAtlasOk.size() > 8192) textAtlasOk.clear();
    textAtlasOk[view] = ok;
    return ok;
}

bool HudTargets()
{
    if (hud.computed) return hud.ok;
    hud.computed = true;
    hud.ok = false;
    if (xrdiag::FrameClass() != 0 || vrcam::CutsceneActive()) return false;   // menus, cinema screen: the game's own layout
    XrPosef pose[2]; XrFovf fov[2];
    if (!vrcam::PeekRenderedViews(pose, fov)) { ++statHudRefused; return false; }
    hudplace::Quat q[2]; hudplace::Vec3 p[2]; hudplace::Fov f[2];
    for (int i = 0; i < 2; ++i) {
        q[i] = {pose[i].orientation.x, pose[i].orientation.y, pose[i].orientation.z, pose[i].orientation.w};
        p[i] = {pose[i].position.x, pose[i].position.y, pose[i].position.z};
        f[i] = {fov[i].angleLeft, fov[i].angleRight, fov[i].angleUp, fov[i].angleDown};
    }
    hudplace::Quat head; hudplace::Vec3 headPos;
    hudplace::HeadFrom(q, p, head, headPos);
    for (int i = 0; i < 2; ++i)
        if (!hudplace::ProjectHeadPoint(head, headPos, q[i], p[i], f[i], 0.0, options.hudPitchDeg, options.hudDistM, hud.tx[i], hud.ty[i])) {
            ++statHudRefused;
            return false;
        }
    hud.ok = true;
    return true;
}

bool UiAtlas(ID3D11ShaderResourceView* view);
long statImageDraws{};   // E083: HUD image / fill draws sent to the text layer
// E069: redirects the current draw into the text layer's canvas; the game's state comes back in HudRestoreAfter.
bool hudRestoreBindCanvas(ID3D11DeviceContext* context)
{
    hudRestore.vpCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    context->RSGetViewports(&hudRestore.vpCount, hudRestore.vp);
    hudRestore.scCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    context->RSGetScissorRects(&hudRestore.scCount, hudRestore.sc);
    if (!hudRestore.vpCount) return false;
    context->OMGetRenderTargets(1, &hudRestore.rtv, &hudRestore.dsv);
    context->OMGetBlendState(&hudRestore.blend, hudRestore.blendFactor, &hudRestore.sampleMask);
    if (!xrhud::BindCanvas(context, eyeW, eyeH, hudRestore.vp[0], hudRestore.scCount ? &hudRestore.sc[0] : nullptr, !hud.canvasCleared)) {
        context->OMSetRenderTargets(1, &hudRestore.rtv, hudRestore.dsv);
        Release(hudRestore.rtv); Release(hudRestore.dsv); Release(hudRestore.blend);
        ++statHudRefused; return false;
    }
    if (!hud.canvasCleared) { hud.canvasCleared = true; xrhud::NoteFrameText(); }
    hud.layer = true;
    ID3D11Device* dev{}; context->GetDevice(&dev);
    if (ID3D11BlendState* mine = xrhud::CanvasBlend(dev, hudRestore.blend)) context->OMSetBlendState(mine, hudRestore.blendFactor, hudRestore.sampleMask);
    Release(dev);
    hudRestore.targets = true; hudRestore.active = true;
    return true;
}

// E069: true = skip the game's draw (HudPlace=3: the right eye's text, which the text layer already shows).
bool HudMove(ID3D11DeviceContext* context, const gfx::DrawCall& call)
{
    if ((!options.hudPlace && !options.uiRects) || frameAllDraws < minSceneDraws || !targetRes) return false;
    const bool text = TextAtlas(curSrv[0]);
    int eye;
    if (options.hudPlace == 2) {
        eye = targetRes == eyeInputs[0] ? 0 : targetRes == eyeInputs[1] ? 1 : -1;
        if (eye < 0) return false;   // E065 (e65-sub2): only the compositor's own eye textures, never another same-size target
        if (call.kind == 1 && call.count <= 4) { hud.toned[eye] = true; return false; }   // tonemap / full-screen pass: the HUD follows it
        if (!hud.toned[eye]) return false;
    } else {
        // E067 (L2 e67-new7): the subtitles are 1 Draw(436) + ~23 DrawIndexed per eye with the 1024x1024 A8 glyph cache, into
        // the two eye textures (exact eye size/format), left eye first. The learned compositor pair had the wrong right
        // texture there, so the eye comes from the order of the text targets in this frame (first = 0, second = 1).
        // E083 (B006, tester 2026-11-26: chapter heading and the pad-picture icon too low): only glyph-cache text went to
        // the layer; images (BC atlases) and vector fills stayed in the eye image at the game's stage place, 30-45 deg below
        // the gaze in the 135 deg eye. HudLayerImages=1: such draws into the compositor's own eye textures after that eye's
        // tone map go to the layer too (left eye drawn, right eye skipped); e83b showed the 'after the tone map' gate never opens. The prompt dots are hidden before this point.
        const int imgEye = targetRes == eyeInputs[0] ? 0 : targetRes == eyeInputs[1] ? 1 : -1;
        if (!text && options.hudPlace == 3 && options.hudLayerImages && imgEye >= 0) {
            // No tone-map gate: in XR the tone map does not end in these textures (L2 e83b: layerImages=0); E036 - only the
            // tone map and the HUD write into the compositor's eye textures, so a block-compressed image there is HUD.
            if (call.kind == 1 && call.count <= 4) return false;
            if (!(UiAtlas(curSrv[0]) || slot0FillKind == 1)) return false;
            if (!(xrhud::Ready() && xrdiag::FrameClass() == 0 && !vrcam::CutsceneActive())) return false;
            ++statImageDraws;
            if (imgEye == 1) return true;
            if (!hudRestoreBindCanvas(context)) return false;
            return false;
        }
        if (!text || !(targetRes == eyeInputs[0] || targetRes == eyeInputs[1] || EyeSizedTarget(context))) return false;
        if (targetRes == hud.textTarget[0]) eye = 0;
        else if (targetRes == hud.textTarget[1]) eye = 1;
        else if (!hud.textTarget[0]) { hud.textTarget[0] = targetRes; eye = 0; }
        else if (!hud.textTarget[1]) { hud.textTarget[1] = targetRes; eye = 1; }
        else return false;
        if (targetRes == eyeInputs[1] && eye == 0 && !hud.textTarget[1]) eye = 1;   // right eye drawn first (never seen)
    }
    // E069: HudPlace=3 = text layer (xr_hud); falls back to the E067 per-eye move while the layer is not ready.
    const bool layer = options.hudPlace == 3 && text && xrhud::Ready() && xrdiag::FrameClass() == 0 && !vrcam::CutsceneActive();
    if (layer) {
        hud.layer = true; ++statTextDraws; ++statHudMoved; hudMovedThisFrame = true;
        if (eye == 1) { ++statHudLayerSkipped; return true; }   // the layer shows the left eye's canvas to both eyes
        if (!hudRestoreBindCanvas(context)) return false;
        if (hudLogged < 4) {
            ++hudLogged;
            D3D11_BLEND_DESC bd{}; if (hudRestore.blend) hudRestore.blend->GetDesc(&bd);
            const auto& b = bd.RenderTarget[0];
            Log("hud-layer: eye 0 text draw kind=%d count=%u -> canvas (eye %ux%u) blend en=%d src=%d dst=%d srcA=%d dstA=%d mask=0x%x\n", call.kind, call.count,
                eyeW, eyeH, b.BlendEnable, b.SrcBlend, b.DestBlend, b.SrcBlendAlpha, b.DestBlendAlpha, b.RenderTargetWriteMask);
        }
        return false;
    }
    if (text) { hud.textSeen = true; ++statTextDraws; }   // E067: frame-generation band rectangle (UiAtPresent)
    if (!options.hudPlace) return false;
    if ((options.hudPlace == 1 || options.hudPlace == 3) && !text) return false;   // E067: only the game's text (subtitles), not images/fades/the prompt
    if (!HudTargets()) return false;
    ID3D11RenderTargetView* rtv{};
    context->OMGetRenderTargets(1, &rtv, nullptr);
    if (!rtv) return false;
    ID3D11Resource* r{}; rtv->GetResource(&r); Release(rtv);
    ID3D11Texture2D* t{};
    D3D11_TEXTURE2D_DESC d{};
    if (r && SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t)))) t->GetDesc(&d);
    Release(t); Release(r);
    if (!d.Width || !d.Height) return false;
    hudRestore.vpCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    context->RSGetViewports(&hudRestore.vpCount, hudRestore.vp);
    hudRestore.scCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    context->RSGetScissorRects(&hudRestore.scCount, hudRestore.sc);
    if (!hudRestore.vpCount) return false;
    const double W = d.Width, H = d.Height, s = options.hudScale, ax = options.hudAnchorX, ay = options.hudAnchorY;
    const double tx = hud.tx[eye] * W, ty = hud.ty[eye] * H;
    D3D11_VIEWPORT vp = hudRestore.vp[0];
    const hudplace::Rect m = hudplace::Remap({vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height}, W, H, ax, ay, tx, ty, s);
    vp.TopLeftX = static_cast<float>(m.x); vp.TopLeftY = static_cast<float>(m.y);
    vp.Width = static_cast<float>(m.w); vp.Height = static_cast<float>(m.h);
    context->RSSetViewports(1, &vp);
    if (hudRestore.scCount) {
        D3D11_RECT sc = hudRestore.sc[0];
        auto clampL = [](double v, double hi) { return static_cast<LONG>(v < 0 ? 0 : v > hi ? hi : v); };
        sc.left = clampL(std::floor(hudplace::MapX(sc.left, W, ax, tx, s)), W);
        sc.right = clampL(std::ceil(hudplace::MapX(sc.right, W, ax, tx, s)), W);
        sc.top = clampL(std::floor(hudplace::MapY(sc.top, H, ay, ty, s)), H);
        sc.bottom = clampL(std::ceil(hudplace::MapY(sc.bottom, H, ay, ty, s)), H);
        context->RSSetScissorRects(1, &sc);
    }
    hudRestore.active = true;
    ++statHudMoved;
    hudMovedThisFrame = true;
    if (hudLogged < 4) {
        ++hudLogged;
        Log("hud-place: eye %d draw kind=%d count=%u target %ux%u anchor %.3f,%.3f -> px %.0f,%.0f scale %.2f (vp %.0f,%.0f %.0fx%.0f)\n", eye,
            call.kind, call.count, d.Width, d.Height, ax, ay, tx, ty, s, vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height);
    }
    return false;
}

void HudRestoreAfter(ID3D11DeviceContext* context)
{
    if (!hudRestore.active) return;
    hudRestore.active = false;
    if (hudRestore.targets) {   // E069 text layer: the game's target, depth and blend state back
        hudRestore.targets = false;
        context->OMSetRenderTargets(1, &hudRestore.rtv, hudRestore.dsv);
        context->OMSetBlendState(hudRestore.blend, hudRestore.blendFactor, hudRestore.sampleMask);
        Release(hudRestore.rtv); Release(hudRestore.dsv); Release(hudRestore.blend);
        hudRestore.rtv = nullptr; hudRestore.dsv = nullptr; hudRestore.blend = nullptr;
    }
    context->RSSetViewports(hudRestore.vpCount, hudRestore.vp);
    if (hudRestore.scCount) context->RSSetScissorRects(hudRestore.scCount, hudRestore.sc);
}

// --- B005 (tester report 2026-11-25): 2D content on the 16:9 cinema screen ---
// The game's Flash content (intro video, logo, fades) is laid out for 16:9 and fitted to the HEIGHT of the near-square eye
// image, so the video lost its left and right thirds. While a cutscene owns the view (vrcam::CutsceneWide: from the first
// scene frame of a level until the scripted camera hands over, which includes the intro video) or a video frame was seen,
// every 2D draw into an eye image gets its viewport squeezed horizontally about the centre by (eye aspect) / (16:9); the
// viewport does not clip in D3D11, so the parts beyond the eye image come back in. xr_screen shows such frames on a 16:9
// quad, which undoes the squeeze. Full-screen passes (Draw <= 4 vertices: tone map, copies) are left alone.
struct Wide2D {
    bool videoPrev{}, videoNow{};
    long prevDraws{};          // draws of the previous frame: < minSceneDraws = a frame without a 3D scene
    long squeezedNow{};
    bool toned[2]{};           // scene frames: the eye's tone map was drawn, the HUD follows it
    int logs{};
    long statSqueezed{}, statFrames{}, statVideoFrames{}, statVideoDraws{};
    bool own{};                // inside the own video pass (its Draw comes back through the hook)
    bool replaced{};           // this draw was replaced by the own video pass: the game's draw is skipped
} wide;
std::atomic<unsigned> wideSerial{0};

bool UiAtlas(ID3D11ShaderResourceView* view);
bool WideVideoTexture(ID3D11ShaderResourceView* view, unsigned ew, unsigned eh)
{
    if (!view) return false;
    unsigned w{}, h{}; int f{};
    TexDesc(view, w, h, f);
    if (w < 640 || w > 4096 || h < 360 || (w == ew && h == eh)) return false;   // e76-census1: an 8192x4096 texture is not a video
    if ((f >= 70 && f <= 84) || (f >= 94 && f <= 99)) return false;   // block-compressed = shipped art, not a decoded frame
    const double a = static_cast<double>(w) / h;
    return a > 1.70 && a < 1.82;   // the intro video frame is 1920x1080 f28, drawn with Draw(4) (e76-census1)
}

bool WideSqueeze(ID3D11DeviceContext* context, const gfx::DrawCall& call)
{
    wide.replaced = false;
    if (!options.wide2d || !targetRes || hudRestore.active) return false;
    unsigned ew = eyeW, eh = eyeH;
    if (!ew && !xrdiag::EyeImageSize(ew, eh)) return false;
    if (!ew || !eh) return false;
    const double s = (static_cast<double>(ew) / eh) / (16.0 / 9.0);
    if (!(s > 0.2 && s < 0.98)) return false;
    const bool cut = vrcam::CutsceneWide();
    const bool flat = wide.prevDraws < static_cast<long>(minSceneDraws);
    if (flat && !wide.videoNow && WideVideoTexture(curSrv[0], ew, eh)) {
        wide.videoNow = true;
        if (wide.logs < 6) {
            ++wide.logs;
            unsigned w{}, h{}; int f{}; TexDesc(curSrv[0], w, h, f);
            Log("wide2d: video frame (draw kind=%d count=%u, slot 0 %ux%u f%d), cutscene=%d\n", call.kind, call.count, w, h, f, cut ? 1 : 0);
        }
    }
    if (!cut && !(flat && (wide.videoPrev || wide.videoNow))) return false;
    const int eye = targetRes == eyeInputs[0] ? 0 : targetRes == eyeInputs[1] ? 1 : -1;
    const bool fullScreen = call.kind == 1 && call.count <= 4;
    if (!flat) {   // scene frame of a cutscene: only what follows the tone map in the compositor's own eye textures (E065 rule)
        if (eye < 0) return false;
        if (fullScreen) { wide.toned[eye] = true; return false; }
        // e76-video2: the loading logo over the first scene frames is not preceded by a Draw(<=4) tone map; the game's Flash
        // draws (block-compressed atlas / glyph cache / vector fill in slot 0) into the compositor's eye textures count too.
        if (!wide.toned[eye] && !(UiAtlas(curSrv[0]) || TextAtlas(curSrv[0]) || slot0FillKind == 1)) return false;
    } else {
        if (fullScreen && !WideVideoTexture(curSrv[0], ew, eh)) return false;   // copies stay; the video quad itself is a Draw(4)
        if (fullScreen) {
            // The video quad: the game crops it on the CPU (texture coordinates), so the frame is drawn here in full, at the
            // place the 16:9 stage gives it (e76-video2: top 90/1080, height 951/1080, centred), squeezed like the rest.
            unsigned uw{}, uh{}; int uf{}; unsigned yw{}, yh{}; int yf{};
            TexDesc(curSrv[0], yw, yh, yf);
            TexDesc(curSrv[1], uw, uh, uf);
            ID3D11BlendState* b{}; float bf[4]; UINT bm{}; context->OMGetBlendState(&b, bf, &bm);
            bool blend = false;
            if (b) { D3D11_BLEND_DESC bd{}; b->GetDesc(&bd); blend = bd.RenderTarget[0].BlendEnable != 0; Release(b); }
            const bool planes = (yf == 65 || yf == 61) && curSrv[1] && curSrv[2] && (uf == 65 || uf == 61) && uw * 2 == yw && uh * 2 == yh;
            if (!planes || !blend || call.count != 4) return false;   // a stale binding under another pass (the eye's clear) is not the video
            unsigned tw{}, th{}; int tf{};
            TargetDesc(context, tw, th, tf);
            if (tw != ew || th != eh) return false;
            const double hFrac = 951.0 / 1080.0, top = 90.0 / 1080.0;
            const D3D11_VIEWPORT rect{static_cast<float>(ew * (1.0 - hFrac) * 0.5), static_cast<float>(eh * top), static_cast<float>(ew * hFrac),
                                      static_cast<float>(eh * hFrac), 0.f, 1.f};
            ID3D11ShaderResourceView* keepSrv[8]; std::memcpy(keepSrv, curSrv, sizeof keepSrv);
            void* keepShader = curShader; ID3D11Resource* keepTarget = targetRes; const int keepFill = slot0FillKind; const bool keepFillOn = slot0Fill;
            wide.own = true;
            const bool drawn = videowide::Draw(context, keepSrv[0], keepSrv[1], keepSrv[2], rect);
            wide.own = false;
            std::memcpy(curSrv, keepSrv, sizeof keepSrv); curShader = keepShader; targetRes = keepTarget; slot0FillKind = keepFill; slot0Fill = keepFillOn;
            if (!drawn) return false;
            ++wide.squeezedNow; ++wide.statSqueezed; ++wide.statVideoDraws;
            wide.replaced = true;
            return true;
        }
        if (eye < 0) {
            unsigned tw{}, th{}; int tf{};
            TargetDesc(context, tw, th, tf);
            if (tw != ew || th != eh || !(tf == 27 || tf == 28 || tf == 29 || tf == 87 || tf == 90 || tf == 91)) return false;
        }
    }
    hudRestore.vpCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    context->RSGetViewports(&hudRestore.vpCount, hudRestore.vp);
    hudRestore.scCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    context->RSGetScissorRects(&hudRestore.scCount, hudRestore.sc);
    if (!hudRestore.vpCount) return false;
    const double cx = ew * 0.5;
    D3D11_VIEWPORT vp = hudRestore.vp[0];
    vp.TopLeftX = static_cast<float>(cx + (vp.TopLeftX - cx) * s);
    vp.Width = static_cast<float>(vp.Width * s);
    context->RSSetViewports(1, &vp);
    if (hudRestore.scCount) {
        D3D11_RECT sc = hudRestore.sc[0];
        if (!(sc.left <= 0 && sc.right >= static_cast<LONG>(ew))) {   // an element's own scissor moves with it; a full-view one stays open
            sc.left = static_cast<LONG>(std::floor(cx + (sc.left - cx) * s));
            sc.right = static_cast<LONG>(std::ceil(cx + (sc.right - cx) * s));
            context->RSSetScissorRects(1, &sc);
        }
    }
    hudRestore.targets = false; hudRestore.active = true;
    ++wide.squeezedNow; ++wide.statSqueezed;
    return true;
}

void WideAtPresent()
{
    if (!options.wide2d) return;
    if (wide.squeezedNow) { wideSerial.fetch_add(1); ++wide.statFrames; }
    if (wide.videoNow) ++wide.statVideoFrames;
    wide.videoPrev = wide.videoNow; wide.videoNow = false;
    wide.prevDraws = frameAllDraws;
    wide.squeezedNow = 0; wide.toned[0] = wide.toned[1] = false;
    static DWORD last{};
    const DWORD now = GetTickCount();
    if (!last) last = now;
    if (now - last >= 10000) {
        if (wide.statFrames || wide.statVideoFrames)
            Log("wide2d: squeezed frames=%ld draws=%ld videoFrames=%ld ownVideoDraws=%ld\n", wide.statFrames, wide.statSqueezed, wide.statVideoFrames, wide.statVideoDraws);
        wide.statFrames = wide.statSqueezed = wide.statVideoFrames = wide.statVideoDraws = 0; last = now;
    }
}

void HudAtPresent()
{
    if (hudMovedThisFrame) ++statHudFrames;
    hudMovedThisFrame = false;
    hud = HudFrame{};
}

// --- E066 HUD rectangles for frame generation ---
// E065 census (e65-sub4): at the canted eye size the game's Scaleform HUD (kind 0 / instanced quads, BC atlases 256-1024
// px, element scissors) is drawn into the eye-size HDR scene target (f10) and into eye-size TYPELESS targets, not into the
// compositor inputs after the tone map; either way it lands at the same eye-image pixels. A HUD draw here = a scissored
// draw into an eye-size target (8-bit, f10 or f26) whose PS slot 0 is a block-compressed atlas (32..2048 px) or the
// 64x64 prompt fill texture, with a scissor smaller than 35 % of the view (light volumes / world draws use full-view or no
// scissor and sample G-buffer or scene textures). The scissor, padded by uiPad px for the anti-aliasing blur, is merged
// into at most 8 rectangles. False positives only shrink the interpolated area; published at Present for xr_screen
// (which runs after the draw client's Present hook).
constexpr unsigned kUiMax = 8;
constexpr long uiPad = 4;
struct UiRect { long x0, y0, x1, y1; };
std::vector<UiRect> uiBuild;
UiRect uiReady[kUiMax]{};
unsigned uiReadyCount{};
bool uiUnboundedNow{}, uiReadyUnbounded{};
long statUiDraws{}, statUiUnbounded{}, statUiTooBig{}, statUiFrames{};
std::unordered_map<ID3D11Resource*, bool> uiTargetOk;
std::unordered_map<ID3D11ShaderResourceView*, bool> uiAtlasOk;
int uiLooksLogged{};
bool UiTarget(ID3D11DeviceContext* context)
{
    if (!targetRes) return false;
    auto it = uiTargetOk.find(targetRes);
    if (it != uiTargetOk.end()) return it->second;
    unsigned w, h; int f; TargetDesc(context, w, h, f);
    const bool ok = w == eyeW && h == eyeH && (f == DXGI_FORMAT_R8G8B8A8_TYPELESS || f == DXGI_FORMAT_R8G8B8A8_UNORM || f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
                                               f == DXGI_FORMAT_B8G8R8A8_TYPELESS || f == DXGI_FORMAT_B8G8R8A8_UNORM || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
                                               f == DXGI_FORMAT_R16G16B16A16_FLOAT || f == DXGI_FORMAT_R16G16B16A16_TYPELESS || f == DXGI_FORMAT_R11G11B10_FLOAT);
    if (uiTargetOk.size() > 4096) uiTargetOk.clear();
    uiTargetOk[targetRes] = ok;
    return ok;
}
bool UiAtlas(ID3D11ShaderResourceView* view)
{
    if (!view) return false;
    auto it = uiAtlasOk.find(view);
    if (it != uiAtlasOk.end()) return it->second;
    unsigned w, h; int f; TexDesc(view, w, h, f);
    const bool bc = f >= DXGI_FORMAT_BC1_TYPELESS && f <= DXGI_FORMAT_BC5_SNORM;
    const bool bc67 = f >= DXGI_FORMAT_BC6H_TYPELESS && f <= DXGI_FORMAT_BC7_UNORM_SRGB;
    const bool ok = ((bc || bc67) && w >= 32 && w <= 2048 && h >= 32 && h <= 2048) ||
                    (w == 64 && h == 64 && f == DXGI_FORMAT_R32G32B32A32_FLOAT);
    if (uiAtlasOk.size() > 8192) uiAtlasOk.clear();
    uiAtlasOk[view] = ok;
    return ok;
}
long UiArea(const UiRect& r) { return (r.x1 - r.x0) * (r.y1 - r.y0); }
UiRect UiUnion(const UiRect& a, const UiRect& b) { return {(std::min)(a.x0, b.x0), (std::min)(a.y0, b.y0), (std::max)(a.x1, b.x1), (std::max)(a.y1, b.y1)}; }
void UiAdd(UiRect r)
{
    // Merge with any rectangle it touches (8 px gap), repeatedly; then, above the limit, the pair whose union grows least.
    for (bool merged = true; merged;) {
        merged = false;
        for (size_t i = 0; i < uiBuild.size(); ++i) {
            const UiRect& o = uiBuild[i];
            if (r.x0 <= o.x1 + 8 && o.x0 <= r.x1 + 8 && r.y0 <= o.y1 + 8 && o.y0 <= r.y1 + 8) {
                r = UiUnion(r, o); uiBuild.erase(uiBuild.begin() + static_cast<long>(i)); merged = true; break;
            }
        }
    }
    uiBuild.push_back(r);
    while (uiBuild.size() > kUiMax) {
        size_t bi = 0, bj = 1; long best = -1;
        for (size_t i = 0; i < uiBuild.size(); ++i)
            for (size_t j = i + 1; j < uiBuild.size(); ++j) {
                const long grow = UiArea(UiUnion(uiBuild[i], uiBuild[j])) - UiArea(uiBuild[i]) - UiArea(uiBuild[j]);
                if (best < 0 || grow < best) { best = grow; bi = i; bj = j; }
            }
        const UiRect u = UiUnion(uiBuild[bi], uiBuild[bj]);
        uiBuild.erase(uiBuild.begin() + static_cast<long>(bj)); uiBuild.erase(uiBuild.begin() + static_cast<long>(bi));
        uiBuild.push_back(u);
    }
}
void CollectUi(ID3D11DeviceContext* context, const gfx::DrawCall& call)
{
    if (!options.uiRects || frameAllDraws < minSceneDraws || !eyeW || !targetRes) return;
    if (call.kind == 1 && call.count <= 4) return;   // full-screen passes
    if (!UiAtlas(curSrv[0]) || !UiTarget(context)) return;
    ID3D11RasterizerState* rs{}; context->RSGetState(&rs);
    D3D11_RASTERIZER_DESC rd{}; if (rs) rs->GetDesc(&rd);
    Release(rs);
    if (!rd.ScissorEnable) { ++statUiUnbounded; uiUnboundedNow = true; return; }
    D3D11_RECT sc{}; UINT n = 1; context->RSGetScissorRects(&n, &sc);
    if (!n) { ++statUiUnbounded; uiUnboundedNow = true; return; }
    const UiRect r{(std::max)(0L, static_cast<long>(sc.left) - uiPad), (std::max)(0L, static_cast<long>(sc.top) - uiPad),
                   (std::min)(static_cast<long>(eyeW), static_cast<long>(sc.right) + uiPad), (std::min)(static_cast<long>(eyeH), static_cast<long>(sc.bottom) + uiPad)};
    if (r.x1 <= r.x0 || r.y1 <= r.y0) return;
    if (UiArea(r) > static_cast<long>(0.35 * eyeW * eyeH)) { ++statUiTooBig; return; }   // not an element: scissor = the whole view
    ++statUiDraws;
    if (uiLooksLogged < 24) {   // what the accepted HUD draws look like (L3/L4 diagnosis)
        ++uiLooksLogged;
        unsigned tw, th, sw, sh; int tf, sf; TargetDesc(context, tw, th, tf); TexDesc(curSrv[0], sw, sh, sf);
        Log("prompt-draw: ui-rect draw kind=%d count=%u srv0=%ux%u f%d -> rt f%d%s ps=%p scissor=%ld,%ld,%ld,%ld frameDraw=%ld\n", call.kind, call.count, sw, sh, sf, tf,
            targetRes == eyeInputs[0] ? " =eye0" : targetRes == eyeInputs[1] ? " =eye1" : "", curShader, sc.left, sc.top, sc.right, sc.bottom, frameAllDraws);
    }
    UiAdd(r);
}
// E067: the HUD draws into the eye textures carry a full-view scissor (e67-walk2), so no element rectangle can be read.
// When text was drawn this frame, the subtitle band (canvas x 0.10-0.90, anchorY -0.12..+0.05) is published instead:
// at the game's own pixels, or - with HudPlace - where HudMove put it in each eye (union of both eyes).
void AddTextBand()
{
    if (!hud.textSeen || !eyeW) return;   // E069: with the text layer the text is not in the eye images (textSeen stays false)
    const double W = eyeW, H = eyeH, ax = options.hudAnchorX, ay = options.hudAnchorY;
    const double cx0 = 0.10 * W, cx1 = 0.90 * W, cy0 = (ay - 0.12) * H, cy1 = (std::min)(1.0, ay + 0.05) * H;   // two-line subtitles grow upward
    UiRect r{static_cast<long>(cx0), static_cast<long>(cy0), static_cast<long>(cx1), static_cast<long>(cy1)};
    if (options.hudPlace && hud.ok) {
        const double s = options.hudScale;
        long x0 = LONG_MAX, y0 = LONG_MAX, x1 = LONG_MIN, y1 = LONG_MIN;
        for (int e = 0; e < 2; ++e) {
            const double tx = hud.tx[e] * W, ty = hud.ty[e] * H;
            x0 = (std::min)(x0, static_cast<long>(std::floor(hudplace::MapX(cx0, W, ax, tx, s))));
            x1 = (std::max)(x1, static_cast<long>(std::ceil(hudplace::MapX(cx1, W, ax, tx, s))));
            y0 = (std::min)(y0, static_cast<long>(std::floor(hudplace::MapY(cy0, H, ay, ty, s))));
            y1 = (std::max)(y1, static_cast<long>(std::ceil(hudplace::MapY(cy1, H, ay, ty, s))));
        }
        r = {x0, y0, x1, y1};
    }
    r = {(std::max)(0L, r.x0 - uiPad), (std::max)(0L, r.y0 - uiPad), (std::min)(static_cast<long>(eyeW), r.x1 + uiPad), (std::min)(static_cast<long>(eyeH), r.y1 + uiPad)};
    if (r.x1 > r.x0 && r.y1 > r.y0) UiAdd(r);
}
void UiAtPresent()
{
    AddTextBand();
    uiReadyCount = 0;
    for (const UiRect& r : uiBuild) if (uiReadyCount < kUiMax) uiReady[uiReadyCount++] = r;
    uiReadyUnbounded = uiUnboundedNow;
    if (uiReadyCount) ++statUiFrames;
    uiBuild.clear(); uiUnboundedNow = false;
    static DWORD last{};
    const DWORD now = GetTickCount();
    if (!last) last = now;
    if (now - last >= 10000) {
        last = now;
        Log("prompt-draw: ui-rects frames=%ld draws=%ld textDraws=%ld unscissored=%ld fullView=%ld eye=%ux%u (E066 frame generation)\n", statUiFrames,
            statUiDraws, statTextDraws, statUiUnbounded, statUiTooBig, eyeW, eyeH);
        statUiFrames = statUiDraws = statUiUnbounded = statUiTooBig = statTextDraws = 0;
    }
}

bool OnDraw(ID3D11DeviceContext* context, const gfx::DrawCall& call)
{
    if (wide.own) return false;   // B005: the own video pass
    ++frameAllDraws;
    // E057: the engine's desktop compositor (full-screen 4-vertex draw with the learned compositor shader) is skipped
    // while the left-eye mirror replaces its picture; its inputs stay bound for xr_screen at Present.
    if (call.kind == 1 && call.count == 4 && curShader && curShader == xrdiag::DesktopCompositorToSkip()) {
        if (options.signal || options.hudPlace || options.uiRects) LearnCompositor();
        ++statDeskSkipped;
        return true;
    }
    if (options.signal) NoteOtherHud(context, call);
    PromptSigDiag(context, call);
    if (options.censusEveryMs) Census(context, call);
    if ((options.signal || options.hudPlace || options.uiRects) && call.kind == 1 && call.count == 4) LearnCompositor();
    CollectUi(context, call);
    if (options.signal) {
        // E067 (L2 e67-new2): an eye-sized 8-bit slot-0 texture also feeds a post pass at the canted size (srv1 = half-size f10,
        // into an eye-size f28 target) -> "prompt shown" with no prompt on screen. That E048 variant now needs the compositor's
        // own eye texture as target and nothing in slot 1; the 64x64 fill keeps every eye texture (E049).
        // E069 (L4 play7, r_Sharpening 0.25/1.0): with engine sharpening the HUD vector fills carry the eye-sized 8-bit
        // texture (E048) and go into an eye-sized target that is not the learned compositor pair -> zero prompt draws in
        // the whole session (not even the crosshair), game dots and the pad-picture tutorial stayed. Any exact eye-size
        // target is accepted again for that variant; nothing in slot 1 still keeps the E067 post pass out.
        const bool fill2Pair = slot0FillKind == 2 && !curSrv[1] && (targetRes == eyeInputs[0] || targetRes == eyeInputs[1]);
        const bool fill2Any = slot0FillKind == 2 && !curSrv[1] && !fill2Pair && options.fill2AnyEyeTarget && call.kind == 0 && targetRes && EyeSizedTarget(context);
        if (fill2Any && frameAllDraws >= minSceneDraws) ++statFill2Relaxed;
        const bool fillOk = slot0FillKind == 1 || fill2Pair || fill2Any;
        if (call.kind == 0 && fillOk && targetRes && (targetRes == eyeInputs[0] || targetRes == eyeInputs[1] || EyeSizedTarget(context)) &&
            frameAllDraws >= minSceneDraws) {
            ++framePromptDraws;
            if (tracing && frameLogged < maxLogged) {
                ++frameLogged;
                Log("prompt-draw: e%d sig #%ld count=%u start=%u base=%d rt=%p ps=%p%s\n", traceEvent, frameAllDraws, call.count, call.start,
                    call.base, static_cast<void*>(targetRes), curShader, options.hide ? " (skipped)" : "");
            }
            if (options.hide) { ++statHidden; return true; }
        }
    }
    if (HudMove(context, call)) return true;
    if (WideSqueeze(context, call) && wide.replaced) return true;   // B005 (true + replaced: the video frame was drawn by video_wide)
    if (!tracing) return false;
    ++frameDraws;
    if (options.traceHudOnly && !TextAtlas(curSrv[0]) && slot0FillKind != 1) return false;   // E067 lab: HUD draws only
    if (frameChecked >= maxChecked) return false;
    ID3D11RenderTargetView* rtv{};
    context->OMGetRenderTargets(1, &rtv, nullptr);
    if (!rtv) return false;
    D3D11_RENDER_TARGET_VIEW_DESC rd{};
    rtv->GetDesc(&rd);
    ID3D11Resource* r{};
    rtv->GetResource(&r);
    Release(rtv);
    ID3D11Texture2D* t{};
    if (!r || rd.ViewDimension != D3D11_RTV_DIMENSION_TEXTURE2D ||
        FAILED(r->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t)))) { Release(r); return false; }
    Release(r);
    D3D11_TEXTURE2D_DESC d{};
    t->GetDesc(&d);
    const UINT mip = rd.Texture2D.MipSlice;
    const UINT w = (std::max)(1u, d.Width >> mip), h = (std::max)(1u, d.Height >> mip);
    const double aspect = static_cast<double>(w) / h;
    const unsigned bpp = BitsPerPixel(d.Format);
    if (d.SampleDesc.Count != 1 || w < 640 || aspect < 0.85 || aspect > 1.90 || !bpp) { Release(t); return false; }
    pending.valid = true;
    pending.target = t;
    pending.sub = D3D11CalcSubresource(mip, 0, d.MipLevels);
    pending.desc = d; pending.desc.Width = w; pending.desc.Height = h;
    pending.bpp = bpp;
    pending.x0 = static_cast<UINT>(boxX0 * w); pending.y0 = static_cast<UINT>(boxY0 * h);
    pending.w = static_cast<UINT>(boxX1 * w) - pending.x0 + 1; pending.h = static_cast<UINT>(boxY1 * h) - pending.y0 + 1;
    ++frameChecked;
    if (!ReadBox(context, pending.before)) { pending.valid = false; Release(pending.target); }
    return false;
}

void OnAfter(ID3D11DeviceContext* context, const gfx::DrawCall& call)
{
    HudRestoreAfter(context);
    if (!pending.valid) return;
    pending.valid = false;
    if (ReadBox(context, afterBytes) && afterBytes.size() == pending.before.size() &&
        std::memcmp(afterBytes.data(), pending.before.data(), afterBytes.size())) {
        ++frameChanged;
        const UINT px = pending.bpp / 8;
        long changed = 0;
        UINT bx0 = ~0u, by0 = ~0u, bx1 = 0, by1 = 0;
        double mean[4]{};
        for (UINT y = 0; y < pending.h; ++y)
            for (UINT x = 0; x < pending.w; ++x) {
                const size_t at = (static_cast<size_t>(y) * pending.w + x) * px;
                if (!std::memcmp(afterBytes.data() + at, pending.before.data() + at, px)) continue;
                ++changed;
                bx0 = (std::min)(bx0, x); by0 = (std::min)(by0, y); bx1 = (std::max)(bx1, x); by1 = (std::max)(by1, y);
                if (px == 4) for (int c = 0; c < 4; ++c) mean[c] += afterBytes[at + c];
            }
        if (changed && px == 4) for (double& m : mean) m /= changed;
        if (frameLogged < maxLogged) {
            ++frameLogged;
            LogChanged(context, call, changed, pending.x0 + bx0, pending.y0 + by0, pending.x0 + bx1, pending.y0 + by1, mean);
        }
    }
    Release(pending.target);
}

void SignalAtPresent()
{
    ++statFrames;
    // E067: one fill draw per eye is the crosshair (g_crosshair 1, e67-walk2: 2 per frame, count 138), not the prompt.
    if (framePromptDraws && framePromptDraws < static_cast<long>(options.minPromptDraws)) { ++statCrosshairFrames; framePromptDraws = 0; }
    if (framePromptDraws) {
        ++statPromptFrames; missingFrames = 0; ++presentFrames;
        // E049: the four-dot prompt is 5 draws per eye; the pad-picture tutorial was 194 per frame (play3). E067 (L2
        // e67-new5): the mouse variant of the interaction prompt is 22 per frame (11 per eye) -> threshold 60.
        const int kind = framePromptDraws > 60 ? 2 : 1;
        static int lastKind{};
        if (kind != lastKind) { lastKind = kind; xricon::SetPromptKind(kind); Log("prompt-draw: kind %s (%ld draws this frame)\n", kind == 2 ? "tutorial" : "interaction", framePromptDraws); }
    }
    else { if (missingFrames < (1 << 20)) ++missingFrames; presentFrames = 0; }
    // Shown after 2 consecutive frames with the prompt (e36-pd4: one isolated matching frame at the scene start),
    // cleared after clearFrames frames without it.
    const bool on = promptOn ? missingFrames < static_cast<int>(options.clearFrames ? options.clearFrames : 1) : presentFrames >= 2;
    const DWORD now = GetTickCount();
    if (on != promptOn) {
        promptOn = on;
        if (on) ++statShows;
        xricon::SetPrompt(on);
        Log("prompt-draw: prompt %s tick=%lu (draws this frame=%ld, frame draws=%ld)\n", on ? "shown" : "cleared", now,
            framePromptDraws, frameAllDraws);
    }
    if (!statLast) statLast = now;
    if (now - statLast >= 10000) {
        Log("prompt-draw: frames=%ld promptFrames=%ld crosshairFrames=%ld shows=%ld hiddenDraws=%ld prompt=%d deskSkipped=%ld hudFrames=%ld hudMoved=%ld hudRefused=%ld hudLayerSkipped=%ld fill2Relaxed=%ld layerImages=%ld\n",
            statFrames, statPromptFrames, statCrosshairFrames, statShows, statHidden, promptOn ? 1 : 0, statDeskSkipped, statHudFrames, statHudMoved, statHudRefused, statHudLayerSkipped, statFill2Relaxed, statImageDraws);
        statFrames = statPromptFrames = statHidden = statShows = statDeskSkipped = statCrosshairFrames = 0;
        statHudFrames = statHudMoved = statHudRefused = statHudLayerSkipped = statFill2Relaxed = statImageDraws = 0;
        statLast = now;
    }
}

void OnPresent(IDXGISwapChain*)
{
    if (options.censusEveryMs) {
        if (censusFrame) { FlushEyeNotes(); Log("hud-census: e%d frame done draws=%ld logged=%d\n", censusEvent, frameAllDraws, censusLogged); censusFrame = false; }
        const DWORD now = GetTickCount();
        if (now - censusLast >= options.censusEveryMs) { censusLast = now; censusFrame = true; censusLogged = 0; hudTextLogged = 0; ++censusEvent; }
    }
    if (options.signal) SignalAtPresent();
    if (options.uiRects) UiAtPresent();
    if (options.signal || options.hudPlace || options.uiRects) CommitCompositorAtPresent();
    WideAtPresent();
    HudAtPresent();
    // B003 (tester L4 2026-11-26, E083): every per-view / per-resource description cache above is keyed by a D3D pointer.
    // The game frees and recreates views (level streaming, e.g. at the first red phone booth); a freed address reused for
    // the prompt's fill texture or an eye target kept its old "no" verdict, so the prompt was never seen again for the rest
    // of the session (log: promptFrames=0 for ~30 min from the booth on, no compositor or eye-size change). The caches are
    // rebuilt every 90 presents (~1 s); the refill is a few hundred GetDesc calls.
    static unsigned cacheAge{};
    if (++cacheAge >= 90) {
        cacheAge = 0;
        fillTextures.clear(); eyeSized.clear(); eyeTargets.clear(); textAtlasOk.clear(); uiTargetOk.clear(); uiAtlasOk.clear();
    }
    framePromptDraws = 0;
    frameAllDraws = 0;
    if (tracing) {
        Log("prompt-draw: e%d frame done draws=%ld checked=%ld changedInBox=%ld logged=%ld\n", traceEvent, frameDraws, frameChecked,
            frameChanged, frameLogged);
        tracing = false;
    }
    if (!options.traceEveryMs) return;
    const DWORD now = GetTickCount();
    if (!lastTrace) { lastTrace = now; return; }
    if (now - lastTrace < options.traceEveryMs) return;
    lastTrace = now;
    tracing = true;
    ++traceEvent;
    frameDraws = frameChecked = frameChanged = frameLogged = 0;
    Log("prompt-draw: e%d tracing next frame tick=%lu box=%.3f-%.3f x %.3f-%.3f\n", traceEvent, now, boxX0, boxX1, boxY0, boxY1);
}
}

bool TakeWideFrame() { static unsigned seen{}; const unsigned n = wideSerial.load(); const bool fresh = n != seen; seen = n; return fresh; }

unsigned TakeUiRects(unsigned short (*rects)[4], unsigned capacity, bool& unbounded)
{
    unbounded = uiReadyUnbounded;
    unsigned n = 0;
    for (unsigned i = 0; i < uiReadyCount && n < capacity; ++i, ++n) {
        rects[n][0] = static_cast<unsigned short>(uiReady[i].x0); rects[n][1] = static_cast<unsigned short>(uiReady[i].y0);
        rects[n][2] = static_cast<unsigned short>(uiReady[i].x1); rects[n][3] = static_cast<unsigned short>(uiReady[i].y1);
    }
    return n;
}

bool Arm(const std::filesystem::path& log, const Options& o)
{
    logPath = log;
    options = o;
    boxX0 = o.traceBox[0]; boxY0 = o.traceBox[1]; boxX1 = o.traceBox[2]; boxY1 = o.traceBox[3];
    if (!options.traceEveryMs && !options.signal && !options.censusEveryMs && !options.hudPlace && !options.uiRects && !options.wide2d) return false;
    gfx::DrawClient client;
    client.install = &OnInstall;
    client.psResources = &OnPSResources;
    client.psShader = &OnPSShader;
    client.targets = &OnTargets;
    client.draw = &OnDraw;
    client.after = &OnAfter;
    client.present = &OnPresent;
    gfx::EnableDrawClient(client);
    Log("prompt-draw: armed (trace every %u ms, signal=%d hide=%d clearFrames=%u); hooks install at the first Present\n",
        options.traceEveryMs, options.signal, options.hide, options.clearFrames);
    if (options.hudPlace)
        Log("hud-place: armed (HUD anchor %.3f,%.3f -> %.1f deg below the gaze at %.2f m, scale %.2f; head-tracked gameplay only)\n",
            options.hudAnchorX, options.hudAnchorY, -options.hudPitchDeg, options.hudDistM, options.hudScale);
    return true;
}
}
