// See vr_panel.h.
#include "vr_panel.h"
#include "vr_panel_layout.h"
#include "vr_settings.h"
#include <Windows.h>
#include <cstdio>
#include <cstring>

namespace vrpanel {
namespace {
constexpr COLORREF kKey = RGB(255, 0, 255);   // transparent

bool Inside(const RECT& r, int x, int y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }

void FillRound(HDC dc, const RECT& r, COLORREF fill, COLORREF edge, int radius)
{
    HBRUSH brush = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 3, edge);
    HGDIOBJ oldBrush = SelectObject(dc, brush), oldPen = SelectObject(dc, pen);
    RoundRect(dc, r.left + 1, r.top + 1, r.right - 1, r.bottom - 1, radius, radius);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(brush);
    DeleteObject(pen);
}

void Text(HDC dc, const wchar_t* text, RECT r, int size, bool bold, COLORREF colour, UINT format)
{
    HFONT font = CreateFontW(-size, 0, 0, 0, bold ? FW_BOLD : FW_NORMAL, 0, 0, 0, EASTEUROPE_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HGDIOBJ old = SelectObject(dc, font);
    SetTextColor(dc, colour);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, text, -1, &r, format | DT_NOPREFIX);
    SelectObject(dc, old);
    DeleteObject(font);
}

const COLORREF kPanel = RGB(24, 28, 34), kEdge = RGB(90, 170, 200), kHoverFill = RGB(46, 70, 84), kText = RGB(235, 235, 235);
const COLORREF kSelFill = RGB(40, 120, 150), kSelEdge = RGB(150, 225, 245), kIdle = RGB(34, 40, 48), kIdleEdge = RGB(70, 80, 92);
const COLORREF kDim = RGB(120, 126, 134), kInfo = RGB(150, 225, 245), kWarn = RGB(240, 190, 110);
constexpr UINT kLeft = DT_LEFT | DT_VCENTER | DT_SINGLELINE, kCentre = DT_CENTER | DT_VCENTER | DT_SINGLELINE;

void Button(HDC dc, const RECT& r, const wchar_t* name, bool selected, bool hovered, int size = 34)
{
    FillRound(dc, r, selected ? kSelFill : hovered ? kHoverFill : kIdle, selected || hovered ? kSelEdge : kIdleEdge, 22);
    Text(dc, name, r, size, selected, kText, kCentre);
}

// E044: the Controls button has its own style (warm accent), so it reads as a page switch, not a setting.
const COLORREF kAccentFill = RGB(92, 64, 30), kAccentHover = RGB(130, 90, 40), kAccentEdge = RGB(240, 190, 110);
void AccentButton(HDC dc, const RECT& r, const wchar_t* name, bool hovered)
{
    FillRound(dc, r, hovered ? kAccentHover : kAccentFill, kAccentEdge, 22);
    Text(dc, name, r, 34, true, RGB(255, 240, 215), kCentre);
}

// E044 controller layout page (bindings of src/xr_input.cpp; PSVR2 Sense names, Touch-style names in brackets).
void ControlsPage(HDC dc, const HandTexts& texts)
{
    Text(dc, L"Controls", RECT{40, 92, 1112, 140}, 38, true, kAccentEdge, kLeft);
    int y = 146;
    for (const ControlRow& row : texts.rows) {
        Text(dc, row.input, RECT{40, y, 470, y + 64}, 30, true, kText, kLeft | DT_END_ELLIPSIS);
        Text(dc, row.action, RECT{480, y, 1120, y + 64}, 30, false, kInfo, kLeft | DT_END_ELLIPSIS);
        y += 60;   // E073: was 64 (room for the upscaler row)
    }
}

// Slider of 10 % cells from 50 to 200 %, filled up to `value`; a mark at the game's own value (100 %).
void Slider(HDC dc, const RECT& bar, int value, int hover, int first)
{
    FillRound(dc, bar, kIdle, kIdleEdge, 22);
    const int chosen = value < 50 ? 0 : (value - 50) / 10;
    for (int i = 0; i < kSliderCells; ++i) {
        RECT c = Cell(bar, i);
        InflateRect(&c, -3, -9);
        const bool filled = i <= chosen, hovered = hover == first + i;
        HBRUSH brush = CreateSolidBrush(hovered ? kSelEdge : i == chosen ? RGB(120, 210, 235) : filled ? kSelFill : RGB(44, 50, 58));
        FillRect(dc, &c, brush);
        DeleteObject(brush);
    }
    RECT mark = Cell(bar, 5);   // 100 %
    mark.left = (mark.left + mark.right) / 2 - 2; mark.right = mark.left + 4; mark.top += 2; mark.bottom = mark.top + 8;
    HBRUSH markBrush = CreateSolidBrush(kWarn);
    FillRect(dc, &mark, markBrush);
    DeleteObject(markBrush);
}
}

HandTexts TextsFor(bool left, bool swap)
{
    HandTexts t{{
        {swap ? L"Right stick" : L"Left stick", L"Walk (direction: Walk direction setting)"},
        {swap ? L"Left stick" : L"Right stick", L"Turn (smooth, or steps when Snap turn is on)"},
        {left ? L"Square / left trigger" : L"Cross / right trigger", L"Interact"},
        {left ? (swap ? L"Right trigger (R2) + left stick" : L"Right trigger (R2) + right stick")
              : (swap ? L"Left trigger (L2) + left stick" : L"Left trigger (L2) + right stick"), L"Tilt (resonance)"},
        {swap ? L"R3 (press right stick)" : L"L3 (press left stick)", L"Sprint on / off"},
        {left ? L"Triangle  [Y]" : L"Circle  [B]", L"Back"},
        {left ? L"Circle  [B]" : L"Triangle  [Y]", L"Pause menu (this panel sits under it)"},
        {L"L3 + R3 (press both sticks)", L"Recentre the view"},
        {left ? L"Left controller in menus" : L"Right controller in menus",
         left ? L"Point the laser, left trigger clicks" : L"Point the laser, right trigger clicks"},
    }};
    t.walkLabel = swap ? L"Walk direction (right stick):" : L"Walk direction (left stick):";
    t.snapLabel = swap ? L"Snap turn (left stick):" : L"Snap turn (right stick):";
    t.tiltLabel = left ? L"Tilt (R2):" : L"Tilt (L2):";
    t.tiltStick = swap ? L"Left stick" : L"Right stick";
    t.tiltHand = left ? L"Right hand" : L"Left hand";
    t.tiltHint = left ? (swap ? L"R2 + left stick: tilt" : L"R2 + right stick: tilt") : (swap ? L"L2 + left stick: tilt" : L"L2 + right stick: tilt");
    return t;
}

int AimModeOf(int element)
{
    switch (element) {
    case OptHead: return 1;
    case OptController: return 2;
    case OptGame: return 0;
    default: return -1;
    }
}

int FoveaOf(int element)
{
    switch (element) {
    case FovOff: return 0;
    case FovFixed: return 1;
    case FovEye: return 2;
    default: return -1;
    }
}

int WalkSpeedOf(int element) { return element >= SpeedFirst && element <= SpeedLast ? 50 + 10 * (element - SpeedFirst) : -1; }
int TurnSpeedOf(int element) { return element >= TurnFirst && element <= TurnLast ? 50 + 10 * (element - TurnFirst) : -1; }
int ScreenOf(int element) { return element >= ScreenFirst && element <= ScreenLast ? vrsettings::ScreenChoices[element - ScreenFirst] : -1; }
int VignetteOf(int element) { return element >= VigOff && element <= VigHigh ? element - VigOff : -1; }
int SharpenOf(int element) { return element >= SharpFirst && element <= SharpLast ? vrsettings::SharpenChoices[element - SharpFirst] : -1; }

int SnapOf(int element)
{
    switch (element) {
    case SnapOff: return 0;
    case Snap30: return 30;
    case Snap45: return 45;
    case Snap60: return 60;
    default: return -1;
    }
}

namespace {
bool RectOf(int element, RECT& r)
{
    if (element == Header) { r = kHeader; return true; }
    for (const Box& b : kOptions) if (b.element == element) { r = b.r; return true; }
    for (const Box& b : kFovea) if (b.element == element) { r = b.r; return true; }
    for (const Box& b : kSnap) if (b.element == element) { r = b.r; return true; }
    for (const Box& b : kScreen) if (b.element == element) { r = b.r; return true; }
    for (const Box& b : kSharp) if (b.element == element) { r = b.r; return true; }
    for (const Box& b : kVig) if (b.element == element) { r = b.r; return true; }
    for (const Box& b : kCol) if (b.element == element) { r = b.r; return true; }
    for (const Box& b : kPos) if (b.element == element) { r = b.r; return true; }
    for (const Box& b : kDlss) if (b.element == element) { r = b.r; return true; }
    for (const Box& b : kArea) if (b.element == element) { r = b.r; return true; }
    for (const Box& b : kJit) if (b.element == element) { r = b.r; return true; }
    for (const Box& b : kRes) if (b.element == element) { r = b.r; return true; }
    for (const Box& b : kAa) if (b.element == element) { r = b.r; return true; }
    for (const Box& b : kFg) if (b.element == element) { r = b.r; return true; }
    for (const Box& b : kTilt) if (b.element == element) { r = b.r; return true; }
    for (const Box& b : kTrig) if (b.element == element) { r = b.r; return true; }
    for (const Box& b : kHap) if (b.element == element) { r = b.r; return true; }
    for (const Box& b : kUps) if (b.element == element) { r = b.r; return true; }
    for (const Box& b : kCant) if (b.element == element) { r = b.r; return true; }
    for (const Box& b : kHand) if (b.element == element) { r = b.r; return true; }
    for (const Box& b : kSwap) if (b.element == element) { r = b.r; return true; }
    if (element == Controls) { r = kControlsBox; return true; }
    if (element == Recentre) { r = kRecentreBox; return true; }
    if (element == Reset) { r = kResetBox; return true; }
    if (WalkSpeedOf(element) >= 0) { r = Cell(kSpeedBar, element - SpeedFirst); return true; }
    if (TurnSpeedOf(element) >= 0) { r = Cell(kTurnBar, element - TurnFirst); return true; }
    return false;
}
}

bool CentreOf(const Model& m, int element, float& u, float& v)
{
    RECT r{};
    if (!RectOf(element, r) || (!m.expanded && element != Header)) return false;
    u = (r.left + r.right) * 0.5f / Width;
    v = (r.top + r.bottom) * 0.5f / Height(m);
    return true;
}

int HitElement(const Model& m, float u, float v)
{
    if (u < 0 || u > 1 || v < 0 || v > 1) return None;
    const int x = static_cast<int>(u * Width), y = static_cast<int>(v * Height(m));
    if (Inside(kHeader, x, y)) return Header;
    if (!m.expanded) return None;
    if (Inside(kControlsBox, x, y)) return Controls;
    if (m.controls) {   // E044/E049/E064: header, tilt, triggers, haptics, "Back"
        for (const Box& b : kTilt) if (Inside(b.r, x, y)) return b.element;
        for (const Box& b : kTrig) if (Inside(b.r, x, y)) return b.element;
        for (const Box& b : kHap) if (Inside(b.r, x, y)) return b.element;
        if (m.framegenAvailable) for (const Box& b : kUps) if (Inside(b.r, x, y)) return b.element;
        for (const Box& b : kCant) if (Inside(b.r, x, y)) return b.element;   // E085
        for (const Box& b : kHand) if (Inside(b.r, x, y)) return b.element;   // D034
        for (const Box& b : kSwap) if (Inside(b.r, x, y)) return b.element;
        return None;
    }
    for (const Box& b : kOptions) if (Inside(b.r, x, y)) return b.element;
    if (m.foveaAvailable) for (const Box& b : kFovea) if (Inside(b.r, x, y)) return b.element;
    for (int i = 0; i < kSliderCells; ++i) if (Inside(Cell(kSpeedBar, i), x, y)) return SpeedFirst + i;
    for (int i = 0; i < kSliderCells; ++i) if (Inside(Cell(kTurnBar, i), x, y)) return TurnFirst + i;
    for (const Box& b : kSnap) if (Inside(b.r, x, y)) return b.element;
    for (const Box& b : kScreen) if (Inside(b.r, x, y)) return b.element;
    for (const Box& b : kSharp) if (Inside(b.r, x, y)) return b.element;
    for (const Box& b : kVig) if (Inside(b.r, x, y)) return b.element;
    for (const Box& b : kCol) if (Inside(b.r, x, y)) return b.element;
    for (const Box& b : kPos) if (Inside(b.r, x, y)) return b.element;
    if (m.dlaaAvailable) {
        for (const Box& b : kDlss) if (Inside(b.r, x, y)) return b.element;
        if (m.aa == 3 && m.dlaaAvailable) {
            if (Inside(kArea[0].r,x,y)) return DlaaToggle;
            if (m.dlaaWindow && m.dlaaArea > 20 && Inside(kArea[1].r,x,y)) return DlaaLess;
            if (m.dlaaWindow && m.dlaaArea < 60 && Inside(kArea[2].r,x,y)) return DlaaMore;
        }
        for (const Box& b : kJit) if (Inside(b.r, x, y)) return b.element;
    }
    for (const Box& b : kRes) if (Inside(b.r, x, y)) return b.element;
    for (const Box& b : kAa) if ((b.element != AaDlaa || m.dlaaAvailable) && Inside(b.r, x, y)) return b.element;
    if (m.framegenAvailable) for (const Box& b : kFg) if (Inside(b.r, x, y)) return b.element;
    if (Inside(kRecentreBox, x, y)) return Recentre;
    if (Inside(kResetBox, x, y)) return Reset;
    return None;
}

ClickResult Click(Model& m, int element)
{
    ClickResult r;
    if (element == Header) { m.expanded = !m.expanded; return r; }
    if (!m.expanded) return r;
    if (element == Controls) { m.controls = !m.controls; return r; }
    if (m.controls) {
        const int t = element == TiltStick ? 0 : element == TiltHand ? 1 : -1;
        if (t >= 0 && t != m.tilt) { m.tilt = t; r.tilt = t; }
        const int tr = element == TrigOff ? 0 : element == TrigOn ? 1 : -1;
        if (tr >= 0 && tr != m.triggers) { m.triggers = tr; r.triggers = tr; }
        const int hp = element >= HapFirst && element <= HapLast ? element - HapFirst : -1;
        if (hp >= 0 && hp != m.haptics) { m.haptics = hp; r.haptics = hp; }
        if ((element == UpsOff || element == UpsQuality || element == UpsPerf) && m.framegenAvailable) {   // E073 (Controls page)
            const int u = element == UpsQuality ? 67 : element == UpsPerf ? 50 : 0;
            if (u != m.upscale) { m.upscale = u; r.upscale = u; }
        }
        const int cant = element == CantOff ? 0 : element == CantOn ? 1 : -1;   // E085: applies at the next start
        if (cant >= 0 && cant != m.canted) { m.canted = cant; r.canted = cant; }
        const int hand = element == HandOff ? 0 : element == HandOn ? 1 : -1;   // D034
        if (hand >= 0 && hand != m.leftHanded) { m.leftHanded = hand; r.leftHanded = hand; }
        const int swap = element == SwapOff ? 0 : element == SwapOn ? 1 : -1;
        if (swap >= 0 && swap != m.swapSticks) { m.swapSticks = swap; r.swapSticks = swap; }
        return r;
    }
    const int aim = AimModeOf(element);
    if (aim >= 0 && aim != m.aimMode) { m.aimMode = aim; r.aim = aim; }
    const int fovea = FoveaOf(element);
    if (fovea >= 0 && m.foveaAvailable && fovea != m.foveaMode) { m.foveaMode = fovea; r.fovea = fovea; }
    const int speed = WalkSpeedOf(element);
    if (speed >= 0 && speed != m.walkSpeed) { m.walkSpeed = speed; r.walkSpeed = speed; }
    const int snapDeg = SnapOf(element);
    if (snapDeg >= 0 && snapDeg != m.snapDeg) { m.snapDeg = snapDeg; r.snap = snapDeg; }
    const int turn = TurnSpeedOf(element);
    if (turn >= 0 && turn != m.turnSpeed) { m.turnSpeed = turn; r.turnSpeed = turn; }
    const int screen = ScreenOf(element);
    if (screen >= 0 && screen != m.screenDeg) { m.screenDeg = screen; r.screen = screen; }
    const int sharp = SharpenOf(element);
    if (sharp >= 0 && sharp != m.sharpen) { m.sharpen = sharp; r.sharpen = sharp; }
    if (element >= ResFirst && element <= ResLast) {
        const int sc = vrsettings::RenderScaleChoices[element - ResFirst];
        if (sc != m.scale) { m.scale = sc; r.scale = sc; }
    }
    if (element == AaOff || element == AaFxaa || element == AaTaa || (element == AaDlaa && m.dlaaAvailable)) {
        const int a = element == AaDlaa ? 3 : element == AaTaa ? 2 : element == AaFxaa ? 1 : 0;
        if (a != m.aa) { m.aa = a; r.aa = a; }
    }
    if ((element == FgRepeat || element == FgSynth || element == FgExtrap || element == FgAuto) && m.framegenAvailable) {
        const int f = element == FgAuto ? 3 : element == FgExtrap ? 2 : element == FgSynth ? 1 : 0;
        if (f != m.framegen) { m.framegen = f; r.framegen = f; }
    }
    const int vig = VignetteOf(element);
    if (vig >= 0 && vig != m.vignette) { m.vignette = vig; r.vignette = vig; }
    const int col = element >= ColOff && element <= ColVivid ? element - ColOff : -1;   // E078
    if (col >= 0 && col != m.colour) { m.colour = col; r.colour = col; }
    const int pos = element == PosStand ? 0 : element == PosSeat ? 1 : -1;   // E079: a change also recentres (xr_laser)
    if (pos >= 0 && pos != m.seated) { m.seated = pos; r.seated = pos; }
    if (m.aa == 3 && m.dlaaAvailable && (element == DlaaToggle ||
        (m.dlaaWindow && ((element == DlaaLess && m.dlaaArea > 20) || (element == DlaaMore && m.dlaaArea < 60))))) {
        if (element == DlaaToggle) m.dlaaWindow = !m.dlaaWindow;
        else m.dlaaArea += element == DlaaMore ? 1 : -1;
        r.dlaaWindow = m.dlaaWindow; r.dlaaArea = m.dlaaArea;
    }
    if ((element == DlssLow || element == DlssHigh) && m.dlaaAvailable) {
        const int p = element == DlssHigh ? 1 : 0;
        if (p != m.dlssPreset) { m.dlssPreset = p; r.dlssPreset = p; }
    }
    if ((element == JitterOff || element == JitterOn) && m.dlaaAvailable) {
        const int j = element == JitterOn ? 1 : 0;
        if (j != m.dlssJitter) { m.dlssJitter = j; r.dlssJitter = j; }
    }
    r.recentre = element == Recentre;
    r.reset = element == Reset;
    return r;
}

bool Render(const Model& m, std::vector<std::uint8_t>& rgba)
{
    if (SkinLoaded() && RenderSkinned(m, rgba)) return true;   // E045: user art; plain look otherwise
    rgba.assign(static_cast<size_t>(Width) * ExpandedHeight * 4, 0);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = Width;
    info.bmiHeader.biHeight = -ExpandedHeight;   // top-down
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits{};
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return false;
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap || !bits) { DeleteDC(dc); return false; }
    HGDIOBJ old = SelectObject(dc, bitmap);
    HBRUSH key = CreateSolidBrush(kKey);
    RECT all{0, 0, Width, ExpandedHeight};
    FillRect(dc, &all, key);
    DeleteObject(key);

    FillRound(dc, kHeader, m.hover == Header ? kHoverFill : kPanel, m.hover == Header ? kSelEdge : kEdge, 28);
    Text(dc, m.expanded ? L"VR Settings   ▲" : L"VR Settings   ▼", kHeader, 40, true, kText, kCentre);
    const HandTexts texts = TextsFor(m.leftHanded != 0, m.swapSticks != 0);
    if (m.expanded && m.controls) {
        FillRound(dc, kBody, kPanel, kEdge, 28);
        ControlsPage(dc, texts);
        AccentButton(dc, kControlsBox, L"Back to settings", m.hover == Controls);
        Text(dc, texts.tiltLabel, kTiltLabel, 30, true, kText, kLeft);
        Button(dc, kTilt[0].r, texts.tiltStick, m.tilt == 0, m.hover == TiltStick, 30);
        Button(dc, kTilt[1].r, texts.tiltHand, m.tilt == 1, m.hover == TiltHand, 30);
        Text(dc, L"Adaptive triggers (PSVR2):", kTrigLabel, 30, true, kText, kLeft);
        Button(dc, kTrig[0].r, L"Off", m.triggers == 0, m.hover == TrigOff, 30);
        Button(dc, kTrig[1].r, L"On", m.triggers == 1, m.hover == TrigOn, 30);
        Text(dc, L"Haptics strength:", kHapLabel, 30, true, kText, kLeft);
        const wchar_t* hnames[4] = {L"Off", L"Light", L"Medium", L"Strong"};
        for (int i = 0; i < 4; ++i) Button(dc, kHap[i].r, hnames[i], m.haptics == i, m.hover == kHap[i].element, 28);
        Text(dc, m.upscale != m.upscaleActive ? L"Upscaler (next start):" : L"Upscaler:", kUpsLabel, 30, true, m.framegenAvailable ? kText : kDim, kLeft);
        Button(dc, kUps[0].r, L"Off", m.upscale == 0, m.hover == UpsOff, 28);
        Button(dc, kUps[1].r, L"0.67", m.upscale == 67, m.hover == UpsQuality, 28);
        Button(dc, kUps[2].r, L"0.5", m.upscale == 50, m.hover == UpsPerf, 28);
        Text(dc, CantLabel(m), kCantLabel, 22, false, kText, kLeft);   // E085
        Button(dc, kCant[0].r, L"Off", m.canted == 0, m.hover == CantOff, 28);
        Button(dc, kCant[1].r, L"On", m.canted == 1, m.hover == CantOn, 28);
        Text(dc, L"Left-handed mode:", kHandLabel, 30, true, kText, kLeft);   // D034
        Button(dc, kHand[0].r, L"Off", m.leftHanded == 0, m.hover == HandOff, 28);
        Button(dc, kHand[1].r, L"On", m.leftHanded == 1, m.hover == HandOn, 28);
        Text(dc, L"Swap sticks (walk right, turn left):", kSwapLabel, 28, true, kText, kLeft);
        Button(dc, kSwap[0].r, L"Off", m.swapSticks == 0, m.hover == SwapOff, 28);
        Button(dc, kSwap[1].r, L"On", m.swapSticks == 1, m.hover == SwapOn, 28);
    } else if (m.expanded) {
        FillRound(dc, kBody, kPanel, kEdge, 28);
        // ---- left column: locomotion ----
        Text(dc, texts.walkLabel, kAimLabel, 32, false, kText, kLeft);
        const wchar_t* names[2] = {L"Game", L"Head"};
        for (int i = 0; i < 2; ++i)
            Button(dc, kOptions[i].r, names[i], AimModeOf(kOptions[i].element) == m.aimMode, m.hover == kOptions[i].element, 36);
        const wchar_t* footer = m.active == m.aimMode ? L"Active now."
                                : m.active == 0 ? L"Not available yet – walking follows the game for now."
                                                : L"Switching…";
        Text(dc, footer, kFooter, 26, false, m.active == m.aimMode ? kInfo : kWarn, kLeft | DT_END_ELLIPSIS);

        wchar_t value[64];
        swprintf_s(value, L"Walk speed: %d %%%s", m.walkSpeed, m.walkSpeed == 100 ? L" (game)" : L"");
        Text(dc, value, kSpeedLabel, 32, false, kText, kLeft);
        Slider(dc, kSpeedBar, m.walkSpeed, m.hover, SpeedFirst);

        Text(dc, texts.snapLabel, kSnapLabel, 32, false, kText, kLeft);
        const wchar_t* snames[4] = {L"Off", L"30°", L"45°", L"60°"};
        for (int i = 0; i < 4; ++i) Button(dc, kSnap[i].r, snames[i], SnapOf(kSnap[i].element) == m.snapDeg, m.hover == kSnap[i].element);

        // Smooth turning is replaced by snap steps while snap is on: the label is dimmed then (the value is kept).
        swprintf_s(value, L"Smooth turn speed: %d %%%s", m.turnSpeed, m.turnSpeed == 100 ? L" (game)" : L"");
        Text(dc, value, kTurnLabel, 32, false, m.snapDeg ? kDim : kText, kLeft);
        Slider(dc, kTurnBar, m.turnSpeed, m.hover, TurnFirst);

        // ---- right column: view and settings file ----
        Text(dc, L"Foveated rendering:", kFoveaLabel, 32, false, m.foveaAvailable ? kText : kDim, kLeft);
        const wchar_t* fnames[3] = {L"Off", L"Fixed", L"Eye tracked"};
        for (int i = 0; i < 3; ++i) {
            const Box& b = kFovea[i];
            if (!m.foveaAvailable) {
                FillRound(dc, b.r, RGB(30, 33, 38), RGB(52, 56, 62), 22);
                Text(dc, fnames[i], b.r, 34, false, kDim, kCentre);
            } else
                Button(dc, b.r, fnames[i], FoveaOf(b.element) == m.foveaMode, m.hover == b.element);
        }
        Text(dc, m.foveaStatus && *m.foveaStatus ? m.foveaStatus : (m.foveaAvailable ? L"" : L"Unavailable"), kFoveaStatus, 26, false,
             m.foveaAvailable ? kInfo : kWarn, kLeft | DT_END_ELLIPSIS);

        swprintf_s(value, L"Cinema screen size: %d°", m.screenDeg);
        Text(dc, value, kScreenLabel, 32, false, kText, kLeft);
        for (int i = 0; i < 4; ++i) {
            swprintf_s(value, L"%d°", vrsettings::ScreenChoices[i]);
            Button(dc, kScreen[i].r, value, ScreenOf(kScreen[i].element) == m.screenDeg, m.hover == kScreen[i].element);
        }

        Text(dc, m.recentred ? L"View: recentred." : L"View (also L3 + R3):", kViewLabel, 32, false, m.recentred ? kInfo : kText, kLeft);
        Button(dc, kRecentreBox, L"Recentre view", false, m.hover == Recentre);
        Text(dc, m.saveStatus ? m.saveStatus : L"", kSaveStatus, 26, false, kInfo, kLeft | DT_END_ELLIPSIS);
        Button(dc, kResetBox, L"Reset to defaults", false, m.hover == Reset);

        // E043: engine sharpening (r_Sharpening), both eyes.
        // E071: Quality uses max(panel, VrSharpeningQuality)
        if (m.sharpen >= 0) ((vrsettings::RenderScalePercent() == vrsettings::RenderScaleQuality && vrsettings::SharpenQualityPercent() > m.sharpen && !vrsettings::EngineSharpen()) ? swprintf_s(value, L"Sharpening: %d %% (Quality %d %%)", m.sharpen, vrsettings::SharpenQualityPercent()) : swprintf_s(value, L"Sharpening: %d %%", m.sharpen));
        else swprintf_s(value, L"Sharpening: game value");
        Text(dc, value, kSharpLabel, 32, false, kText, kLeft);
        for (int i = 0; i < 5; ++i) {
            if (i == 0) swprintf_s(value, L"Off"); else swprintf_s(value, L"%d", vrsettings::SharpenChoices[i]);
            Button(dc, kSharp[i].r, value, SharpenOf(kSharp[i].element) == m.sharpen, m.hover == kSharp[i].element, 30);
        }
        // E044: comfort vignette while moving / turning.
        Text(dc, L"Comfort vignette (when moving):", kVigLabel, 32, false, kText, kLeft);
        const wchar_t* vnames[3] = {L"Off", L"Low", L"High"};
        for (int i = 0; i < 3; ++i) Button(dc, kVig[i].r, vnames[i], VignetteOf(kVig[i].element) == m.vignette, m.hover == kVig[i].element);
        Text(dc, L"Resolution (size next start):", kResLabel, 22, false, kText, kLeft);
        for (int i = 0; i < 6; ++i) { const int sc = vrsettings::RenderScaleChoices[i]; if (sc == 0) swprintf_s(value, L"Perform."); else if (sc == vrsettings::RenderScaleQuality) swprintf_s(value, L"Quality"); else swprintf_s(value, L"%d %%", sc); Button(dc, kRes[i].r, value, vrsettings::RenderScaleChoices[i] == m.scale, m.hover == kRes[i].element, 28); }
        Text(dc, L"Anti-aliasing:", kAaLabel, 32, false, kText, kLeft);
        Button(dc, kAa[0].r, L"Off", m.aa == 0, m.hover == AaOff, 26);
        Button(dc, kAa[1].r, L"FXAA", m.aa == 1, m.hover == AaFxaa, 26);
        Button(dc, kAa[2].r, L"TAA", m.aa == 2, m.hover == AaTaa, 26);
        Button(dc, kAa[3].r, L"DLAA", m.aa == 3 && m.dlaaAvailable, m.hover == AaDlaa, 26);
        Text(dc, L"Frame gen:", kFgLabel, 22, false, m.framegenAvailable ? kText : kDim, kLeft);
        Button(dc, kFg[0].r, L"Repeat", m.framegen == 0 && m.framegenAvailable, m.hover == FgRepeat, 18);
        Button(dc, kFg[1].r, L"Synth", m.framegen == 1 && m.framegenAvailable, m.hover == FgSynth, 18);
        Button(dc, kFg[2].r, L"Extrap", m.framegen == 2 && m.framegenAvailable, m.hover == FgExtrap, 18);
        Button(dc, kFg[3].r, L"Auto", m.framegen == 3 && m.framegenAvailable, m.hover == FgAuto, 20);
        Text(dc, m.colour && !m.aa ? L"Colour (needs AA):" : L"Colour boost:", kColLabel, 30, false, kText, kLeft);   // E078
        Button(dc, kCol[0].r, L"Off", m.colour == 0, m.hover == ColOff, 30);
        Button(dc, kCol[1].r, L"Soft", m.colour == 1, m.hover == ColSoft, 30);
        Button(dc, kCol[2].r, L"Vivid", m.colour == 2, m.hover == ColVivid, 30);
        Button(dc, kPos[0].r, L"Standing", m.seated == 0, m.hover == PosStand, 28);   // E079
        Button(dc, kPos[1].r, L"Seated", m.seated == 1, m.hover == PosSeat, 28);
        Text(dc, L"DLAA preset:", kDlssLabel, 30, false, m.dlaaAvailable ? kText : kDim, kLeft);   // E086
        Button(dc, kDlss[0].r, L"Low", m.dlssPreset == 0 && m.dlaaAvailable, m.hover == DlssLow, 28);
        Button(dc, kDlss[1].r, L"High", m.dlssPreset == 1 && m.dlaaAvailable, m.hover == DlssHigh, 28);
        Text(dc, L"Jitter:", kJitLabel, 30, false, m.dlaaAvailable ? kText : kDim, kLeft);
        Button(dc, kJit[0].r, L"Off", m.dlssJitter == 0 && m.dlaaAvailable, m.hover == JitterOff, 28);
        Button(dc, kJit[1].r, L"On", m.dlssJitter == 1 && m.dlaaAvailable, m.hover == JitterOn, 28);
        if (m.aa == 3 && m.dlaaAvailable) {
            Text(dc, L"DLAA Foveation", kAreaLabel, 30, false, kText, kLeft);
            Button(dc, kArea[0].r, m.dlaaWindow ? L"On" : L"Off", m.dlaaWindow != 0, m.hover == DlaaToggle, 28);
            if (m.dlaaWindow) {
                wchar_t pct[12]{}; swprintf_s(pct, L"%d%%", m.dlaaArea);
                Text(dc, pct, kPercent, 28, false, kText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                if (m.dlaaArea > 20) Button(dc, kArea[1].r, L"-", false, m.hover == DlaaLess, 28);
                if (m.dlaaArea < 60) Button(dc, kArea[2].r, L"+", false, m.hover == DlaaMore, 28);
            }
        }
        AccentButton(dc, kControlsBox, L"Controls", m.hover == Controls);
    }
    GdiFlush();
    const int rows = Height(m);
    const auto* src = static_cast<const std::uint8_t*>(bits);   // BGRX
    for (int y = 0; y < rows; ++y) {
        for (int x = 0; x < Width; ++x) {
            const size_t i = (static_cast<size_t>(y) * Width + x) * 4;
            const std::uint8_t b = src[i], g = src[i + 1], r = src[i + 2];
            if (r == 255 && g == 0 && b == 255) continue;   // key: fully transparent (premultiplied zero)
            rgba[i] = r; rgba[i + 1] = g; rgba[i + 2] = b; rgba[i + 3] = 235;
            // premultiply (the runtime treats layer images as premultiplied)
            for (int c = 0; c < 3; ++c) rgba[i + c] = static_cast<std::uint8_t>(rgba[i + c] * 235 / 255);
        }
    }
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    return true;
}

bool SaveBmp(const std::vector<std::uint8_t>& rgba, const wchar_t* path)
{
    if (rgba.size() != static_cast<size_t>(Width) * ExpandedHeight * 4) return false;
    FILE* file{};
    if (_wfopen_s(&file, path, L"wb") || !file) return false;
    BITMAPFILEHEADER header{};
    BITMAPINFOHEADER info{};
    info.biSize = sizeof info;
    info.biWidth = Width;
    info.biHeight = -ExpandedHeight;
    info.biPlanes = 1;
    info.biBitCount = 32;
    info.biCompression = BI_RGB;
    header.bfType = 0x4D42;
    header.bfOffBits = sizeof header + sizeof info;
    header.bfSize = header.bfOffBits + static_cast<DWORD>(rgba.size());
    fwrite(&header, sizeof header, 1, file);
    fwrite(&info, sizeof info, 1, file);
    std::vector<std::uint8_t> bgra(rgba.size());
    for (size_t i = 0; i < rgba.size(); i += 4) {
        // Show transparent pixels as dark grey so the picture reads in an image viewer.
        const bool clear = rgba[i + 3] == 0;
        bgra[i] = clear ? 60 : rgba[i + 2]; bgra[i + 1] = clear ? 60 : rgba[i + 1]; bgra[i + 2] = clear ? 60 : rgba[i]; bgra[i + 3] = 255;
    }
    fwrite(bgra.data(), 1, bgra.size(), file);
    fclose(file);
    return true;
}
}
