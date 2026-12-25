// E045: skinned VR panel (user art in assets/ui, installed next to the game as Bin64\RaptureVR-ui\). Same layout,
// elements and hit boxes as the plain GDI panel in vr_panel.cpp; only the drawing differs. GDI+ draws everything
// into a premultiplied 32-bit bitmap (images with alpha, antialiased text). If the background cannot be loaded,
// vrpanel::Render keeps the plain look.
#include "vr_panel.h"
#include "vr_panel_layout.h"
#include "vr_settings.h"
#include <Windows.h>
#include <algorithm>
#include <cstdio>
#include <map>
#include <memory>
#include <mutex>
#include <tuple>
#include <string>
namespace Gdiplus { using std::min; using std::max; }
#include <objidl.h>
#pragma warning(push, 3)
#include <gdiplus.h>
#pragma warning(pop)

namespace vrpanel {
namespace {
using namespace Gdiplus;
struct Skin {
    bool ok{};
    ULONG_PTR token{};
    std::unique_ptr<Bitmap> bg, header, normal, hover, selected, accent, controllers;
    std::unique_ptr<Bitmap> icon[10];
};
Skin& skin = *new Skin;   // process lifetime (no GDI+ shutdown under the loader lock)
enum Icon { IWalk, ITurn, ISnap, IEye, IScreen, IRecentre, ISharpen, IVignette, IControls, IReset };
const wchar_t* const kIconNames[10] = {L"walk", L"turn", L"snap", L"eye", L"screen", L"recentre", L"sharpen", L"vignette", L"controls", L"reset"};

std::unique_ptr<Bitmap> LoadPng(const std::wstring& dir, const wchar_t* name)
{
    std::unique_ptr<Bitmap> b(Bitmap::FromFile((dir + L"\\" + name).c_str()));
    if (!b || b->GetLastStatus() != Ok || !b->GetWidth()) return nullptr;
    return b;
}

const Color kGold(255, 240, 205, 140), kTextC(255, 242, 234, 218), kInfoC(255, 232, 202, 145), kWarnC(255, 240, 168, 92);
const Color kDimC(255, 140, 134, 118), kShadow(170, 0, 0, 0);

RectF RF(const RECT& r) { return RectF(static_cast<REAL>(r.left), static_cast<REAL>(r.top), static_cast<REAL>(r.right - r.left), static_cast<REAL>(r.bottom - r.top)); }

// 9-slice: the corners keep their shape (scaled by `corner` / source corner), the edges and centre stretch.
// E047: L4 play2 showed ~0.5 s per panel render (endFrame max 530-566 ms on every hover change) because the large
// plates were bicubic-scaled on every draw. Each (image, size, corner, alpha) is now built once into a bitmap of the
// exact size and then blitted 1:1.
struct NineKey {
    Bitmap* b; int w, h, srcCorner, corner, alpha;
    bool operator<(const NineKey& o) const { return std::tie(b, w, h, srcCorner, corner, alpha) < std::tie(o.b, o.w, o.h, o.srcCorner, o.corner, o.alpha); }
};
std::map<NineKey, std::unique_ptr<Bitmap>>& NineCache() { static auto* c = new std::map<NineKey, std::unique_ptr<Bitmap>>; return *c; }

void NineInto(Graphics& g, Bitmap* b, float x0, float y0, float dw, float dh, float srcCorner, float corner, float alpha)
{
    const float sw = static_cast<float>(b->GetWidth()), sh = static_cast<float>(b->GetHeight());
    corner = std::min({corner, dw / 2, dh / 2});
    srcCorner = std::min({srcCorner, sw / 2, sh / 2});
    const float sx[4] = {0, srcCorner, sw - srcCorner, sw}, sy[4] = {0, srcCorner, sh - srcCorner, sh};
    const float dx[4] = {x0, x0 + corner, x0 + dw - corner, x0 + dw};
    const float dy[4] = {y0, y0 + corner, y0 + dh - corner, y0 + dh};
    ImageAttributes ia;
    ia.SetWrapMode(WrapModeTileFlipXY);
    if (alpha < 1.f) {
        ColorMatrix cm = {{{1, 0, 0, 0, 0}, {0, 1, 0, 0, 0}, {0, 0, 1, 0, 0}, {0, 0, 0, alpha, 0}, {0, 0, 0, 0, 1}}};
        ia.SetColorMatrix(&cm);
    }
    for (int j = 0; j < 3; ++j)
        for (int i = 0; i < 3; ++i) {
            if (dx[i + 1] <= dx[i] || dy[j + 1] <= dy[j]) continue;
            g.DrawImage(b, RectF(dx[i], dy[j], dx[i + 1] - dx[i], dy[j + 1] - dy[j]), sx[i], sy[j], sx[i + 1] - sx[i], sy[j + 1] - sy[j], UnitPixel, &ia);
        }
}

void Nine(Graphics& g, Bitmap* b, const RECT& r, float srcCorner, float corner, float alpha = 1.f)
{
    if (!b) return;
    const int w = r.right - r.left, h = r.bottom - r.top;
    if (w <= 0 || h <= 0) return;
    const NineKey key{b, w, h, static_cast<int>(srcCorner), static_cast<int>(corner), static_cast<int>(alpha * 100 + 0.5f)};
    auto& cache = NineCache();
    auto it = cache.find(key);
    if (it == cache.end()) {
        auto built = std::make_unique<Bitmap>(w, h, PixelFormat32bppPARGB);
        {
            Graphics bg(built.get());
            bg.Clear(Color(0, 0, 0, 0));
            bg.SetInterpolationMode(InterpolationModeHighQualityBicubic);
            bg.SetPixelOffsetMode(PixelOffsetModeHighQuality);
            NineInto(bg, b, 0, 0, static_cast<float>(w), static_cast<float>(h), srcCorner, corner, alpha);
        }
        it = cache.emplace(key, std::move(built)).first;
    }
    g.DrawImage(it->second.get(), static_cast<INT>(r.left), static_cast<INT>(r.top), w, h);
}

void Txt(Graphics& g, const wchar_t* text, const RectF& r, float size, bool bold, const Color& c, StringAlignment align, bool serif = false)
{
    FontFamily family(serif ? L"Georgia" : L"Segoe UI");
    Font font(&family, size, bold ? FontStyleBold : FontStyleRegular, UnitPixel);
    StringFormat f;
    f.SetAlignment(align);
    f.SetLineAlignment(StringAlignmentCenter);
    f.SetTrimming(StringTrimmingEllipsisCharacter);
    f.SetFormatFlags(StringFormatFlagsNoWrap);
    SolidBrush shadow(kShadow), brush(c);
    RectF s = r; s.Offset(2, 2);
    g.DrawString(text, -1, &font, s, &f, &shadow);
    g.DrawString(text, -1, &font, r, &f, &brush);
}

void IconAt(Graphics& g, int icon, float x, float y, float size, float alpha = 1.f)
{
    Bitmap* b = skin.icon[icon].get();
    if (!b) return;
    ImageAttributes ia;
    ColorMatrix cm = {{{1, 0, 0, 0, 0}, {0, 1, 0, 0, 0}, {0, 0, 1, 0, 0}, {0, 0, 0, alpha, 0}, {0, 0, 0, 0, 1}}};
    ia.SetColorMatrix(&cm);
    g.DrawImage(b, RectF(x, y, size, size), 0, 0, static_cast<REAL>(b->GetWidth()), static_cast<REAL>(b->GetHeight()), UnitPixel, &ia);
}

// Label with an icon in front (icon -1: none).
void Label(Graphics& g, const RECT& r, const wchar_t* text, int icon, const Color& c, float size = 30)
{
    float x = static_cast<float>(r.left);
    const float h = static_cast<float>(r.bottom - r.top);
    if (icon >= 0 && skin.icon[icon]) { IconAt(g, icon, x - 6, r.top + (h - 40) / 2, 40, c.GetValue() == kDimC.GetValue() ? 0.5f : 1.f); x += 42; }
    Txt(g, text, RectF(x, static_cast<REAL>(r.top), r.right - x, h), size, false, c, StringAlignmentNear);
}

void Btn(Graphics& g, const RECT& r, const wchar_t* name, bool selected, bool hovered, float size = 32, bool disabled = false)
{
    if (disabled) Nine(g, skin.normal.get(), r, 60, 16, 0.45f);
    else Nine(g, selected ? skin.selected.get() : hovered ? skin.hover.get() : skin.normal.get(), r, selected ? 70.f : hovered ? 90.f : 60.f, selected || hovered ? 20.f : 16.f);
    Txt(g, name, RF(r), size, selected, disabled ? kDimC : selected ? Color(255, 255, 238, 200) : kTextC, StringAlignmentCenter);
}

void Accent(Graphics& g, const RECT& r, const wchar_t* name, bool hovered)
{
    Nine(g, skin.accent.get(), r, 110, 26, hovered ? 1.f : 0.85f);
    Txt(g, name, RF(r), 34, true, Color(255, 255, 244, 220), StringAlignmentCenter, true);
}

void Slide(Graphics& g, const RECT& bar, int value, int hover, int first)
{
    Nine(g, skin.normal.get(), bar, 60, 16);
    const int chosen = value < 50 ? 0 : (value - 50) / 10;
    for (int i = 0; i < kSliderCells; ++i) {
        RECT c = Cell(bar, i);
        InflateRect(&c, -4, -14);
        const bool filled = i <= chosen, hovered = hover == first + i;
        SolidBrush b(hovered ? Color(255, 255, 236, 190) : i == chosen ? Color(255, 250, 210, 130) : filled ? Color(255, 176, 128, 60) : Color(200, 48, 44, 32));
        g.FillRectangle(&b, RF(c));
    }
    RECT mark = Cell(bar, 5);   // 100 %
    SolidBrush mb(Color(255, 255, 250, 235));
    g.FillRectangle(&mb, RectF((mark.left + mark.right) / 2.f - 2, mark.top + 4.f, 4, 8));
}

// E047: the body background (scaled once, with the 22 % readability dim baked in).
Bitmap* BodyBackground()
{
    static std::unique_ptr<Bitmap> cached;
    if (!cached) {
        const int w = kBody.right - kBody.left, h = kBody.bottom - kBody.top;
        cached = std::make_unique<Bitmap>(w, h, PixelFormat32bppPARGB);
        Graphics g(cached.get());
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        g.SetPixelOffsetMode(PixelOffsetModeHighQuality);
        g.DrawImage(skin.bg.get(), RectF(0, 0, static_cast<REAL>(w), static_cast<REAL>(h)));
        SolidBrush dim(Color(56, 0, 0, 0));
        g.FillRectangle(&dim, 0, 0, w, h);
    }
    return cached.get();
}

void ControlsPage(Graphics& g, const HandTexts& texts)
{
    Txt(g, L"Controls", RectF(72, 116, 1008, 48), 40, true, kGold, StringAlignmentNear, true);   // inside the frame (user)
    if (Bitmap* c = skin.controllers.get()) {
        static std::unique_ptr<Bitmap> scaled;   // E047: scaled once
        const int h = 220, w = static_cast<int>(h * c->GetWidth() / c->GetHeight());
        if (!scaled) {
            scaled = std::make_unique<Bitmap>(w, h, PixelFormat32bppPARGB);
            Graphics sg(scaled.get());
            sg.Clear(Color(0, 0, 0, 0));
            sg.SetInterpolationMode(InterpolationModeHighQualityBicubic);
            sg.SetPixelOffsetMode(PixelOffsetModeHighQuality);
            sg.DrawImage(c, RectF(0, 0, static_cast<REAL>(w), static_cast<REAL>(h)));
        }
        g.DrawImage(scaled.get(), (Width - w) / 2, 150, w, h);
    }
    for (int i = 0; i < 9; ++i) {
        const float x = i < 5 ? 48.f : 600.f, y = 384.f + (i % 5) * 62.f;   // E073: was 68 (room for the upscaler row)
        Txt(g, texts.rows[i].input, RectF(x, y, 520, 34), 26, true, kGold, StringAlignmentNear);
        Txt(g, texts.rows[i].action, RectF(x, y + 32, 520, 34), 24, false, kTextC, StringAlignmentNear);
    }
}
}

bool LoadSkin(const std::wstring& dir)
{
    if (!skin.token) {
        GdiplusStartupInput input;
        if (GdiplusStartup(&skin.token, &input, nullptr) != Ok) return false;
    }
    skin.bg = LoadPng(dir, L"panel_bg.png");
    skin.header = LoadPng(dir, L"header.png");
    skin.normal = LoadPng(dir, L"button_normal.png");
    skin.hover = LoadPng(dir, L"button_hover.png");
    skin.selected = LoadPng(dir, L"button_selected.png");
    skin.accent = LoadPng(dir, L"button_accent.png");
    skin.controllers = LoadPng(dir, L"controllers.png");
    for (int i = 0; i < 10; ++i) skin.icon[i] = LoadPng(dir, (std::wstring(L"icon_") + kIconNames[i] + L".png").c_str());
    skin.ok = skin.bg && skin.header && skin.normal && skin.hover && skin.selected && skin.accent;
    return skin.ok;
}

bool SkinLoaded() { return skin.ok; }

bool RenderSkinned(const Model& m, std::vector<std::uint8_t>& rgba)
{
    if (!skin.ok) return false;
    static std::mutex renderLock;   // GDI+ objects and caches are not for concurrent use (render worker + lab steps)
    std::lock_guard<std::mutex> guard(renderLock);
    Bitmap canvas(Width, ExpandedHeight, PixelFormat32bppPARGB);
    {
        Graphics g(&canvas);
        g.Clear(Color(0, 0, 0, 0));
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        g.SetPixelOffsetMode(PixelOffsetModeHighQuality);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);

        Nine(g, skin.header.get(), kHeader, 60, 26, m.hover == Header ? 1.f : 0.92f);
        Txt(g, m.expanded ? L"VR Settings   \x25B2" : L"VR Settings   \x25BC", RF(kHeader), 38, true, m.hover == Header ? Color(255, 255, 236, 190) : kGold,
            StringAlignmentCenter, true);
        if (m.expanded) {
            g.DrawImage(BodyBackground(), static_cast<INT>(kBody.left), static_cast<INT>(kBody.top), static_cast<INT>(kBody.right - kBody.left), static_cast<INT>(kBody.bottom - kBody.top));
            const HandTexts texts = TextsFor(m.leftHanded != 0, m.swapSticks != 0);
            if (m.controls) {
                ControlsPage(g, texts);
                Accent(g, kControlsBox, L"Back to settings", m.hover == Controls);
                Txt(g, texts.tiltLabel, RF(kTiltLabel), 30, true, kGold, StringAlignmentNear, true);
                Btn(g, kTilt[0].r, texts.tiltStick, m.tilt == 0, m.hover == TiltStick, 30);
                Btn(g, kTilt[1].r, texts.tiltHand, m.tilt == 1, m.hover == TiltHand, 30);
                Txt(g, L"Adaptive triggers (PSVR2):", RF(kTrigLabel), 30, true, kGold, StringAlignmentNear, true);
                Btn(g, kTrig[0].r, L"Off", m.triggers == 0, m.hover == TrigOff, 30);
                Btn(g, kTrig[1].r, L"On", m.triggers == 1, m.hover == TrigOn, 30);
                Txt(g, L"Haptics strength:", RF(kHapLabel), 30, true, kGold, StringAlignmentNear, true);
                const wchar_t* hnames[4] = {L"Off", L"Light", L"Medium", L"Strong"};
                for (int i = 0; i < 4; ++i) Btn(g, kHap[i].r, hnames[i], m.haptics == i, m.hover == kHap[i].element, 28);
                Txt(g, m.upscale != m.upscaleActive ? L"Upscaler (next start):" : L"Upscaler:", RF(kUpsLabel), 30, true, m.framegenAvailable ? kGold : kDimC, StringAlignmentNear, true);
                Btn(g, kUps[0].r, L"Off", m.upscale == 0, m.hover == UpsOff, 28);
                Btn(g, kUps[1].r, L"0.67", m.upscale == 67, m.hover == UpsQuality, 28);
                Btn(g, kUps[2].r, L"0.5", m.upscale == 50, m.hover == UpsPerf, 28);
                Txt(g, CantLabel(m), RF(kCantLabel), 25, true, kGold, StringAlignmentNear, true);   // E085
                Btn(g, kCant[0].r, L"Off", m.canted == 0, m.hover == CantOff, 28);
                Btn(g, kCant[1].r, L"On", m.canted == 1, m.hover == CantOn, 28);
                Txt(g, L"Left-handed mode:", RF(kHandLabel), 30, true, kGold, StringAlignmentNear, true);   // D034
                Btn(g, kHand[0].r, L"Off", m.leftHanded == 0, m.hover == HandOff, 28);
                Btn(g, kHand[1].r, L"On", m.leftHanded == 1, m.hover == HandOn, 28);
                Txt(g, L"Swap sticks (walk right, turn left):", RF(kSwapLabel), 26, true, kGold, StringAlignmentNear, true);
                Btn(g, kSwap[0].r, L"Off", m.swapSticks == 0, m.hover == SwapOff, 28);
                Btn(g, kSwap[1].r, L"On", m.swapSticks == 1, m.hover == SwapOn, 28);
            } else {
                wchar_t value[96];
                Label(g, kAimLabel, texts.walkLabel, IWalk, kTextC);
                const wchar_t* names[2] = {L"Game", L"Head"};
                for (int i = 0; i < 2; ++i) Btn(g, kOptions[i].r, names[i], AimModeOf(kOptions[i].element) == m.aimMode, m.hover == kOptions[i].element, 34);
                const wchar_t* footer = m.active == m.aimMode ? L"Active now." : m.active == 0 ? L"Not available yet \x2013 walking follows the game for now." : L"Switching\x2026";
                Txt(g, footer, RF(kFooter), 24, false, m.active == m.aimMode ? kInfoC : kWarnC, StringAlignmentNear);

                swprintf_s(value, L"Walk speed: %d %%%s", m.walkSpeed, m.walkSpeed == 100 ? L" (game)" : L"");
                Label(g, kSpeedLabel, value, IWalk, kTextC);
                Slide(g, kSpeedBar, m.walkSpeed, m.hover, SpeedFirst);

                Label(g, kSnapLabel, texts.snapLabel, ISnap, kTextC);
                const wchar_t* snames[4] = {L"Off", L"30\x00B0", L"45\x00B0", L"60\x00B0"};
                for (int i = 0; i < 4; ++i) Btn(g, kSnap[i].r, snames[i], SnapOf(kSnap[i].element) == m.snapDeg, m.hover == kSnap[i].element);

                swprintf_s(value, L"Smooth turn speed: %d %%%s", m.turnSpeed, m.turnSpeed == 100 ? L" (game)" : L"");
                Label(g, kTurnLabel, value, ITurn, m.snapDeg ? kDimC : kTextC);
                Slide(g, kTurnBar, m.turnSpeed, m.hover, TurnFirst);

                Label(g, kFoveaLabel, L"Foveated rendering:", IEye, m.foveaAvailable ? kTextC : kDimC);
                const wchar_t* fnames[3] = {L"Off", L"Fixed", L"Eye tracked"};
                for (int i = 0; i < 3; ++i)
                    Btn(g, kFovea[i].r, fnames[i], m.foveaAvailable && FoveaOf(kFovea[i].element) == m.foveaMode, m.foveaAvailable && m.hover == kFovea[i].element, 30,
                        !m.foveaAvailable);
                Txt(g, m.foveaStatus && *m.foveaStatus ? m.foveaStatus : (m.foveaAvailable ? L"" : L"Unavailable"), RF(kFoveaStatus), 24, false,
                    m.foveaAvailable ? kInfoC : kWarnC, StringAlignmentNear);

                swprintf_s(value, L"Cinema screen size: %d\x00B0", m.screenDeg);
                Label(g, kScreenLabel, value, IScreen, kTextC);
                for (int i = 0; i < 4; ++i) {
                    swprintf_s(value, L"%d\x00B0", vrsettings::ScreenChoices[i]);
                    Btn(g, kScreen[i].r, value, ScreenOf(kScreen[i].element) == m.screenDeg, m.hover == kScreen[i].element);
                }

                Label(g, kViewLabel, m.recentred ? L"View: recentred." : L"View (also L3 + R3):", IRecentre, m.recentred ? kInfoC : kTextC);
                Btn(g, kRecentreBox, L"Recentre view", false, m.hover == Recentre);
                Txt(g, m.saveStatus ? m.saveStatus : L"", RF(kSaveStatus), 24, false, kInfoC, StringAlignmentNear);
                RECT reset = kResetBox;
                Btn(g, reset, L"Reset to defaults", false, m.hover == Reset);
                if (skin.icon[IReset]) IconAt(g, IReset, reset.left + 24.f, reset.top + (reset.bottom - reset.top - 40) / 2.f, 40);

                // E071: Quality uses max(panel, VrSharpeningQuality)
                if (m.sharpen >= 0) ((vrsettings::RenderScalePercent() == vrsettings::RenderScaleQuality && vrsettings::SharpenQualityPercent() > m.sharpen && !vrsettings::EngineSharpen()) ? swprintf_s(value, L"Sharpening: %d %% (Quality %d %%)", m.sharpen, vrsettings::SharpenQualityPercent()) : swprintf_s(value, L"Sharpening: %d %%", m.sharpen)); else swprintf_s(value, L"Sharpening: game value");
                Label(g, kSharpLabel, value, ISharpen, kTextC);
                for (int i = 0; i < 5; ++i) {
                    if (i == 0) swprintf_s(value, L"Off"); else swprintf_s(value, L"%d", vrsettings::SharpenChoices[i]);
                    Btn(g, kSharp[i].r, value, SharpenOf(kSharp[i].element) == m.sharpen, m.hover == kSharp[i].element, 28);
                }
                Label(g, kVigLabel, L"Comfort vignette (when moving):", IVignette, kTextC);
                const wchar_t* vnames[3] = {L"Off", L"Low", L"High"};
                for (int i = 0; i < 3; ++i) Btn(g, kVig[i].r, vnames[i], VignetteOf(kVig[i].element) == m.vignette, m.hover == kVig[i].element);
                Label(g, kResLabel, L"Resolution\n(from next start)", IScreen, kTextC, 22);   // E060: the engine keeps the start size
                for (int i = 0; i < 6; ++i) { const int sc = vrsettings::RenderScaleChoices[i]; if (sc == 0) swprintf_s(value, L"Perform."); else if (sc == vrsettings::RenderScaleQuality) swprintf_s(value, L"Quality"); else swprintf_s(value, L"%d %%", sc); Btn(g, kRes[i].r, value, vrsettings::RenderScaleChoices[i] == m.scale, m.hover == kRes[i].element, 28); }
                Label(g, kAaLabel, L"Anti-aliasing:", ISharpen, kTextC);
                Btn(g, kAa[0].r, L"Off", m.aa == 0, m.hover == AaOff, 26);
                Btn(g, kAa[1].r, L"FXAA", m.aa == 1, m.hover == AaFxaa, 26);
                Btn(g, kAa[2].r, L"TAA", m.aa == 2, m.hover == AaTaa, 26);
                Btn(g, kAa[3].r, L"DLAA", m.aa == 3 && m.dlaaAvailable, m.hover == AaDlaa, 26);
                Txt(g, L"Frame gen", RF(kFgLabel), 22, false, m.framegenAvailable ? kTextC : kDimC, StringAlignmentNear, true);
                Btn(g, kFg[0].r, L"Repeat", m.framegen == 0 && m.framegenAvailable, m.hover == FgRepeat, 18);
                Btn(g, kFg[1].r, L"Synth", m.framegen == 1 && m.framegenAvailable, m.hover == FgSynth, 18);
                Btn(g, kFg[2].r, L"Extrap", m.framegen == 2 && m.framegenAvailable, m.hover == FgExtrap, 18);
                Btn(g, kFg[3].r, L"Auto", m.framegen == 3 && m.framegenAvailable, m.hover == FgAuto, 20);
                Label(g, kColLabel, L"Colour boost:", IEye, kTextC);   // E078
                Btn(g, kCol[0].r, L"Off", m.colour == 0, m.hover == ColOff);
                Btn(g, kCol[1].r, L"Soft", m.colour == 1, m.hover == ColSoft);
                Btn(g, kCol[2].r, L"Vivid", m.colour == 2, m.hover == ColVivid);
                Btn(g, kPos[0].r, L"Standing", m.seated == 0, m.hover == PosStand, 26);   // E079
                Btn(g, kPos[1].r, L"Seated", m.seated == 1, m.hover == PosSeat, 26);
                Label(g, kDlssLabel, L"DLAA preset:", ISharpen, m.dlaaAvailable ? kTextC : kDimC);   // E086
                Btn(g, kDlss[0].r, L"Low", m.dlssPreset == 0 && m.dlaaAvailable, m.hover == DlssLow, 28);
                Btn(g, kDlss[1].r, L"High", m.dlssPreset == 1 && m.dlaaAvailable, m.hover == DlssHigh, 28);
                Txt(g, L"Jitter:", RF(kJitLabel), 28, false, m.dlaaAvailable ? kTextC : kDimC, StringAlignmentNear, true);
                Btn(g, kJit[0].r, L"Off", m.dlssJitter == 0 && m.dlaaAvailable, m.hover == JitterOff, 28);
                Btn(g, kJit[1].r, L"On", m.dlssJitter == 1 && m.dlaaAvailable, m.hover == JitterOn, 28);
                if (m.aa == 3 && m.dlaaAvailable) {
                    Label(g, kAreaLabel, L"DLAA Foveation", ISharpen, kTextC);
                    Btn(g, kArea[0].r, m.dlaaWindow ? L"On" : L"Off", m.dlaaWindow != 0, m.hover == DlaaToggle, 28);
                    if (m.dlaaWindow) {
                        wchar_t pct[12]{}; swprintf_s(pct, L"%d%%", m.dlaaArea);
                        Txt(g, pct, RF(kPercent), 28, false, kTextC, StringAlignmentCenter, true);
                        if (m.dlaaArea > 20) Btn(g, kArea[1].r, L"-", false, m.hover == DlaaLess, 28);
                        if (m.dlaaArea < 60) Btn(g, kArea[2].r, L"+", false, m.hover == DlaaMore, 28);
                    }
                }
                Accent(g, kControlsBox, L"Controls", m.hover == Controls);
                if (skin.icon[IControls]) IconAt(g, IControls, kControlsBox.left + 360.f, kControlsBox.top + 13.f, 48);
            }
        }
    }
    // Premultiplied BGRA -> premultiplied RGBA; the panel keeps a little of the world visible (alpha 245 max).
    rgba.assign(static_cast<size_t>(Width) * ExpandedHeight * 4, 0);
    BitmapData data{};
    Rect all(0, 0, Width, ExpandedHeight);
    if (canvas.LockBits(&all, ImageLockModeRead, PixelFormat32bppPARGB, &data) != Ok) return false;
    const int rows = Height(m);
    for (int y = 0; y < rows; ++y) {
        const auto* src = static_cast<const std::uint8_t*>(data.Scan0) + static_cast<size_t>(y) * data.Stride;
        for (int x = 0; x < Width; ++x) {
            const size_t i = (static_cast<size_t>(y) * Width + x) * 4;
            const std::uint8_t* p = src + x * 4;
            rgba[i] = static_cast<std::uint8_t>(p[2] * 245 / 255);
            rgba[i + 1] = static_cast<std::uint8_t>(p[1] * 245 / 255);
            rgba[i + 2] = static_cast<std::uint8_t>(p[0] * 245 / 255);
            rgba[i + 3] = static_cast<std::uint8_t>(p[3] * 245 / 255);
        }
    }
    canvas.UnlockBits(&data);
    return true;
}

// E048: own button hints in the panel style, replacing the game's pad-picture prompts: a plaque with the user's PSVR2
// Sense controller picture, the button ringed in gold, and a short text. HintWidth x HintHeight, premultiplied RGBA.
bool RenderHint(int highlight, const wchar_t* text, std::vector<std::uint8_t>& rgba)
{
    if (!skin.ok || !skin.controllers) return false;
    static std::mutex hintLock;
    std::lock_guard<std::mutex> guard(hintLock);
    Bitmap canvas(HintWidth, HintHeight, PixelFormat32bppPARGB);
    {
        Graphics g(&canvas);
        g.Clear(Color(0, 0, 0, 0));
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        g.SetPixelOffsetMode(PixelOffsetModeHighQuality);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        Nine(g, skin.normal.get(), RECT{0, 0, HintWidth, HintHeight}, 60, 22);
        // Controller picture (processed controllers.png is 1200x529: left controller ~0..540, right ~640..1200).
        Bitmap* c = skin.controllers.get();
        const bool right = highlight == HintRightStick || highlight == HintCross || highlight == HintCircle || highlight == HintR2;
        const bool both = highlight == HintBothTriggers || highlight == HintL3R3;
        const float sw = static_cast<float>(c->GetWidth()), sh = static_cast<float>(c->GetHeight());
        const float srcX = both ? 0.f : right ? sw * 0.53f : 0.f, srcW = both ? sw : sw * 0.47f;
        const float dh = HintHeight - 24.f, dw = dh * srcW / sh;
        const float dx = 18.f, dy = 12.f;
        g.DrawImage(c, RectF(dx, dy, dw, dh), srcX, 0, srcW, sh, UnitPixel);
        // Button positions in the processed picture (px of 1200x529).
        struct P { float x, y; };
        P marks[2]{}; int n = 0;
        auto add = [&](float x, float y) { marks[n++] = {x, y}; };
        switch (highlight) {
        case HintLeftStick: add(335, 107); break;
        case HintRightStick: add(845, 107); break;
        case HintL2: add(272, 193); break;
        case HintR2: add(928, 193); break;
        case HintCross: add(775, 163); break;
        case HintCircle: add(769, 107); break;
        case HintTriangle: add(425, 100); break;
        case HintSquare: add(425, 157); break;
        case HintBothTriggers: add(272, 193); add(928, 193); break;
        case HintL3R3: add(335, 107); add(845, 107); break;
        default: break;
        }
        Pen ring(Color(255, 250, 205, 120), 5.f), glow(Color(110, 255, 220, 140), 11.f);
        const bool trigger = highlight == HintL2 || highlight == HintR2 || highlight == HintBothTriggers;
        for (int i = 0; i < n; ++i) {
            const float x = dx + (marks[i].x - srcX) * dw / srcW, y = dy + marks[i].y * dh / sh, r = 15.f;
            if (trigger) {
                // The triggers are behind the grip (not visible from the front): a gold "L2"/"R2" badge on the controller.
                const bool isRight = marks[i].x > 600;
                const float bx = dx + ((isRight ? 1060.f : 140.f) - srcX) * dw / srcW - 34, by = dy + 4;
                SolidBrush fill(Color(235, 120, 84, 30)); Pen edge(Color(255, 250, 205, 120), 3.f);
                g.FillRectangle(&fill, bx, by, 68.f, 40.f); g.DrawRectangle(&edge, bx, by, 68.f, 40.f);
                Txt(g, isRight ? L"R2" : L"L2", RectF(bx, by, 68, 40), 28, true, Color(255, 255, 240, 210), StringAlignmentCenter);
                continue;
            }
            g.DrawEllipse(&glow, x - r, y - r, 2 * r, 2 * r);
            g.DrawEllipse(&ring, x - r, y - r, 2 * r, 2 * r);
        }
        {   // up to two lines
            FontFamily family(L"Georgia");
            Font font(&family, 32, FontStyleBold, UnitPixel);
            StringFormat f; f.SetAlignment(StringAlignmentNear); f.SetLineAlignment(StringAlignmentCenter); f.SetTrimming(StringTrimmingEllipsisWord);
            const RectF box(dx + dw + 16, 10, HintWidth - dw - dx - 34, HintHeight - 20.f);
            SolidBrush shadow(kShadow), brush(kGold);
            RectF sbox = box; sbox.Offset(2, 2);
            g.DrawString(text, -1, &font, sbox, &f, &shadow);
            g.DrawString(text, -1, &font, box, &f, &brush);
        }
    }
    rgba.assign(static_cast<size_t>(HintWidth) * HintHeight * 4, 0);
    BitmapData data{};
    Rect all(0, 0, HintWidth, HintHeight);
    if (canvas.LockBits(&all, ImageLockModeRead, PixelFormat32bppPARGB, &data) != Ok) return false;
    for (int y = 0; y < HintHeight; ++y) {
        const auto* src = static_cast<const std::uint8_t*>(data.Scan0) + static_cast<size_t>(y) * data.Stride;
        for (int x = 0; x < HintWidth; ++x) {
            const size_t i = (static_cast<size_t>(y) * HintWidth + x) * 4;
            rgba[i] = src[x * 4 + 2]; rgba[i + 1] = src[x * 4 + 1]; rgba[i + 2] = src[x * 4]; rgba[i + 3] = src[x * 4 + 3];
        }
    }
    canvas.UnlockBits(&data);
    return true;
}
}
