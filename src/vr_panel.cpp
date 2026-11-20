// See vr_panel.h.
#include "vr_panel.h"
#include <Windows.h>
#include <cstdio>
#include <cstring>

namespace vrpanel {
namespace {
struct Box { int element; RECT r; };
// Option order follows the user's wording: head, controller ("pad"), game.
// User (after e31-hmd2): only "Game" and "Head"; the controller-relative option is removed from the panel
// (VrAimMode=2 stays reachable through the INI).
const Box kOptions[2] = {{OptGame, {16, 150, 376, 232}}, {OptHead, {392, 150, 752, 232}}};
const RECT kHeader{0, 0, Width, HeaderHeight};
const RECT kBody{0, HeaderHeight + 6, Width, ExpandedHeight};
const RECT kFooter{28, 238, Width - 28, 282};
const RECT kFoveaLabel{28, 292, Width - 28, 340};
const Box kFovea[3] = {{FovOff, {16, 346, 248, 428}}, {FovFixed, {264, 346, 504, 428}}, {FovEye, {520, 346, 752, 428}}};
const RECT kFoveaStatus{28, 434, Width - 28, 478};
// D028 locomotion rows.
const RECT kSpeedLabel{28, 488, Width - 28, 536};
const RECT kSpeedBar{16, 542, 752, 612};
constexpr int kSpeedCells = SpeedLast - SpeedFirst + 1;
const RECT kSnapLabel{28, 622, Width - 28, 670};
const Box kSnap[4] = {{SnapOff, {16, 676, 191, 750}}, {Snap30, {203, 676, 378, 750}}, {Snap45, {390, 676, 565, 750}}, {Snap60, {577, 676, 752, 750}}};
RECT SpeedCell(int i)
{
    const int w = kSpeedBar.right - kSpeedBar.left;
    return {kSpeedBar.left + w * i / kSpeedCells, kSpeedBar.top, kSpeedBar.left + w * (i + 1) / kSpeedCells, kSpeedBar.bottom};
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

int WalkSpeedOf(int element)
{
    return element >= SpeedFirst && element <= SpeedLast ? 50 + 10 * (element - SpeedFirst) : -1;
}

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

int HitElement(const Model& m, float u, float v)
{
    if (u < 0 || u > 1 || v < 0 || v > 1) return None;
    const int x = static_cast<int>(u * Width), y = static_cast<int>(v * Height(m));
    if (Inside(kHeader, x, y)) return Header;
    if (!m.expanded) return None;
    for (const Box& b : kOptions) if (Inside(b.r, x, y)) return b.element;
    if (m.foveaAvailable) for (const Box& b : kFovea) if (Inside(b.r, x, y)) return b.element;
    for (int i = 0; i < kSpeedCells; ++i) if (Inside(SpeedCell(i), x, y)) return SpeedFirst + i;
    for (const Box& b : kSnap) if (Inside(b.r, x, y)) return b.element;
    return None;
}

ClickResult Click(Model& m, int element)
{
    ClickResult r;
    if (element == Header) { m.expanded = !m.expanded; return r; }
    if (!m.expanded) return r;
    const int aim = AimModeOf(element);
    if (aim >= 0 && aim != m.aimMode) { m.aimMode = aim; r.aim = aim; }
    const int fovea = FoveaOf(element);
    if (fovea >= 0 && m.foveaAvailable && fovea != m.foveaMode) { m.foveaMode = fovea; r.fovea = fovea; }
    const int speed = WalkSpeedOf(element);
    if (speed >= 0 && speed != m.walkSpeed) { m.walkSpeed = speed; r.walkSpeed = speed; }
    const int snapDeg = SnapOf(element);
    if (snapDeg >= 0 && snapDeg != m.snapDeg) { m.snapDeg = snapDeg; r.snap = snapDeg; }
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

    const COLORREF panel = RGB(24, 28, 34), edge = RGB(90, 170, 200), hoverFill = RGB(46, 70, 84), text = RGB(235, 235, 235);
    const COLORREF selFill = RGB(40, 120, 150), selEdge = RGB(150, 225, 245);
    FillRound(dc, kHeader, m.hover == Header ? hoverFill : panel, m.hover == Header ? selEdge : edge, 28);
    Text(dc, m.expanded ? L"VR Settings   ▲" : L"VR Settings   ▼", kHeader, 40, true, text, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (m.expanded) {
        FillRound(dc, kBody, panel, edge, 28);
        RECT label{28, 96, Width - 28, 144};
        Text(dc, L"Walk direction (left stick):", label, 32, false, text, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        const wchar_t* names[2] = {L"Game", L"Head"};
        for (int i = 0; i < 2; ++i) {
            const Box& b = kOptions[i];
            const bool selected = AimModeOf(b.element) == m.aimMode, hovered = m.hover == b.element;
            FillRound(dc, b.r, selected ? selFill : hovered ? hoverFill : RGB(34, 40, 48), selected || hovered ? selEdge : RGB(70, 80, 92), 22);
            Text(dc, names[i], b.r, 36, selected, text, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        const wchar_t* footer = m.active == m.aimMode ? L"Active now."
                                : m.active == 0 ? L"Not available yet – walking follows the game for now."
                                                : L"Switching…";
        Text(dc, footer, kFooter, 26, false, m.active == m.aimMode ? RGB(150, 225, 245) : RGB(240, 190, 110), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        const COLORREF dim = RGB(120, 126, 134);
        Text(dc, L"Foveated rendering:", kFoveaLabel, 32, false, m.foveaAvailable ? text : dim, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        const wchar_t* fnames[3] = {L"Off", L"Fixed", L"Eye tracked"};
        for (int i = 0; i < 3; ++i) {
            const Box& b = kFovea[i];
            const bool selected = FoveaOf(b.element) == m.foveaMode, hovered = m.foveaAvailable && m.hover == b.element;
            if (!m.foveaAvailable)
                FillRound(dc, b.r, RGB(30, 33, 38), RGB(52, 56, 62), 22);
            else
                FillRound(dc, b.r, selected ? selFill : hovered ? hoverFill : RGB(34, 40, 48), selected || hovered ? selEdge : RGB(70, 80, 92), 22);
            Text(dc, fnames[i], b.r, 34, selected && m.foveaAvailable, m.foveaAvailable ? text : dim, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        Text(dc, m.foveaStatus && *m.foveaStatus ? m.foveaStatus : (m.foveaAvailable ? L"" : L"Unavailable"), kFoveaStatus, 26, false,
             m.foveaAvailable ? RGB(150, 225, 245) : RGB(240, 190, 110), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        // D028 walk speed: a bar of 10 % cells, filled up to the chosen value; a mark at the game's own speed (100 %).
        wchar_t speedText[64];
        swprintf_s(speedText, L"Walk speed: %d %%%s", m.walkSpeed, m.walkSpeed == 100 ? L" (game)" : L"");
        Text(dc, speedText, kSpeedLabel, 32, false, text, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        FillRound(dc, kSpeedBar, RGB(34, 40, 48), RGB(70, 80, 92), 22);
        const int chosen = m.walkSpeed < 50 ? 0 : (m.walkSpeed - 50) / 10;
        for (int i = 0; i < kSpeedCells; ++i) {
            RECT c = SpeedCell(i);
            InflateRect(&c, -3, -9);
            const bool filled = i <= chosen, hovered = m.hover == SpeedFirst + i;
            HBRUSH brush = CreateSolidBrush(hovered ? selEdge : i == chosen ? RGB(120, 210, 235) : filled ? selFill : RGB(44, 50, 58));
            FillRect(dc, &c, brush);
            DeleteObject(brush);
        }
        RECT mark = SpeedCell(5);   // 100 %
        mark.left = (mark.left + mark.right) / 2 - 2; mark.right = mark.left + 4; mark.top += 2; mark.bottom = mark.top + 8;
        HBRUSH markBrush = CreateSolidBrush(RGB(240, 190, 110));
        FillRect(dc, &mark, markBrush);
        DeleteObject(markBrush);

        // D028 snap turn: Off (smooth turning) / 30° / 45° / 60°.
        Text(dc, L"Snap turn (right stick):", kSnapLabel, 32, false, text, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        const wchar_t* snames[4] = {L"Off", L"30°", L"45°", L"60°"};
        for (int i = 0; i < 4; ++i) {
            const Box& b = kSnap[i];
            const bool selected = SnapOf(b.element) == m.snapDeg, hovered = m.hover == b.element;
            FillRound(dc, b.r, selected ? selFill : hovered ? hoverFill : RGB(34, 40, 48), selected || hovered ? selEdge : RGB(70, 80, 92), 22);
            Text(dc, snames[i], b.r, 34, selected, text, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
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
