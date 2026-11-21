// See vr_panel.h.
#include "vr_panel.h"
#include "vr_settings.h"
#include <Windows.h>
#include <cstdio>
#include <cstring>

namespace vrpanel {
namespace {
struct Box { int element; RECT r; };
// Two columns: left x 16..568 (locomotion), right x 584..1136 (view and settings file).
// Walking direction: only "Game" and "Head" (user after e31-hmd2; VrAimMode=2 stays reachable through the INI).
const Box kOptions[2] = {{OptGame, {16, 150, 284, 232}}, {OptHead, {300, 150, 568, 232}}};
const RECT kHeader{0, 0, Width, HeaderHeight};
const RECT kBody{0, HeaderHeight + 6, Width, ExpandedHeight};
const RECT kAimLabel{28, 96, 556, 144};
const RECT kFooter{28, 238, 556, 282};
const RECT kSpeedLabel{28, 292, 556, 340};
const RECT kSpeedBar{16, 346, 568, 416};
const RECT kSnapLabel{28, 426, 556, 474};
const Box kSnap[4] = {{SnapOff, {16, 480, 145, 554}}, {Snap30, {157, 480, 286, 554}}, {Snap45, {298, 480, 427, 554}}, {Snap60, {439, 480, 568, 554}}};
const RECT kTurnLabel{28, 564, 556, 612};
const RECT kTurnBar{16, 618, 568, 688};
const RECT kFoveaLabel{596, 96, 1124, 144};
const Box kFovea[3] = {{FovOff, {584, 150, 760, 232}}, {FovFixed, {772, 150, 948, 232}}, {FovEye, {960, 150, 1136, 232}}};
const RECT kFoveaStatus{596, 238, 1124, 282};
const RECT kScreenLabel{596, 292, 1124, 340};
const Box kScreen[4] = {{ScreenFirst, {584, 346, 713, 416}}, {ScreenFirst + 1, {725, 346, 854, 416}},
                        {ScreenFirst + 2, {866, 346, 995, 416}}, {ScreenLast, {1007, 346, 1136, 416}}};
const RECT kViewLabel{596, 426, 1124, 474};
const RECT kRecentreBox{584, 480, 1136, 554};
const RECT kSaveStatus{596, 564, 1124, 612};
const RECT kResetBox{584, 618, 1136, 688};
const RECT kSharpLabel{28, 698, 556, 746};
const Box kSharp[5] = {{SharpFirst, {16, 752, 120, 826}}, {SharpFirst + 1, {128, 752, 232, 826}}, {SharpFirst + 2, {240, 752, 344, 826}},
                       {SharpFirst + 3, {352, 752, 456, 826}}, {SharpLast, {464, 752, 568, 826}}};
const RECT kVigLabel{596, 698, 1124, 746};
const Box kVig[3] = {{VigOff, {584, 752, 762, 826}}, {VigLow, {774, 752, 952, 826}}, {VigHigh, {964, 752, 1136, 826}}};
const RECT kControlsBox{16, 838, 1136, 912};
constexpr int kSliderCells = SpeedLast - SpeedFirst + 1;   // 50..200 % in 10 % cells (walk and turn)
static_assert(TurnLast - TurnFirst + 1 == kSliderCells, "turn slider cells");
RECT Cell(const RECT& bar, int i)
{
    const int w = bar.right - bar.left;
    return {bar.left + w * i / kSliderCells, bar.top, bar.left + w * (i + 1) / kSliderCells, bar.bottom};
}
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
void ControlsPage(HDC dc)
{
    struct Row { const wchar_t* input; const wchar_t* action; };
    const Row rows[] = {
        {L"Left stick", L"Walk (direction: Walk direction setting)"},
        {L"Right stick", L"Turn (smooth, or steps when Snap turn is on)"},
        {L"Right / left trigger", L"Interact"},
        {L"Left trigger + right stick", L"Tilt (resonance)"},
        {L"Cross  [A]", L"Walk faster"},
        {L"Circle  [B]", L"Back"},
        {L"Triangle  [Y]", L"Pause menu (this panel sits under it)"},
        {L"L3 + R3 (press both sticks)", L"Recentre the view"},
        {L"Right controller in menus", L"Point the laser, right trigger clicks"},
    };
    Text(dc, L"Controls", RECT{40, 92, 1112, 140}, 38, true, kAccentEdge, kLeft);
    int y = 150;
    for (const Row& row : rows) {
        Text(dc, row.input, RECT{40, y, 470, y + 70}, 30, true, kText, kLeft | DT_END_ELLIPSIS);
        Text(dc, row.action, RECT{480, y, 1120, y + 70}, 30, false, kInfo, kLeft | DT_END_ELLIPSIS);
        y += 74;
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
    if (m.controls) return None;   // E044: the controls page has only the header and "Back"
    for (const Box& b : kOptions) if (Inside(b.r, x, y)) return b.element;
    if (m.foveaAvailable) for (const Box& b : kFovea) if (Inside(b.r, x, y)) return b.element;
    for (int i = 0; i < kSliderCells; ++i) if (Inside(Cell(kSpeedBar, i), x, y)) return SpeedFirst + i;
    for (int i = 0; i < kSliderCells; ++i) if (Inside(Cell(kTurnBar, i), x, y)) return TurnFirst + i;
    for (const Box& b : kSnap) if (Inside(b.r, x, y)) return b.element;
    for (const Box& b : kScreen) if (Inside(b.r, x, y)) return b.element;
    for (const Box& b : kSharp) if (Inside(b.r, x, y)) return b.element;
    for (const Box& b : kVig) if (Inside(b.r, x, y)) return b.element;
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
    if (m.controls) return r;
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
    const int vig = VignetteOf(element);
    if (vig >= 0 && vig != m.vignette) { m.vignette = vig; r.vignette = vig; }
    r.recentre = element == Recentre;
    r.reset = element == Reset;
    return r;
}

bool Render(const Model& m, std::vector<std::uint8_t>& rgba)
{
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
    if (m.expanded && m.controls) {
        FillRound(dc, kBody, kPanel, kEdge, 28);
        ControlsPage(dc);
        AccentButton(dc, kControlsBox, L"Back to settings", m.hover == Controls);
    } else if (m.expanded) {
        FillRound(dc, kBody, kPanel, kEdge, 28);
        // ---- left column: locomotion ----
        Text(dc, L"Walk direction (left stick):", kAimLabel, 32, false, kText, kLeft);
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

        Text(dc, L"Snap turn (right stick):", kSnapLabel, 32, false, kText, kLeft);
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
        if (m.sharpen >= 0) swprintf_s(value, L"Sharpening: %d %%", m.sharpen);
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
