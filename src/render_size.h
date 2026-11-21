// E040/D030: eye render size from the OpenXR runtime's recommendation (SteamVR resolution slider).
// Pure functions, no Windows or OpenXR dependency (L1 test: tests/vr_math_smoke.cpp).
#pragma once
#include <cmath>
#include <cwchar>

namespace rsize {
struct Size { int width{}, height{}; };

// The engine renders 16:9 eyes (D019: cinema-screen menus/videos and the ~112° culling camera need it), so the
// runtime's per-eye rectangle (near-square on PSVR2, 2676x2728 at SteamVR 100 %) is not used as is. Instead the
// same pixel count as the recommendation (SteamVR's slider is a pixel-count percentage), times scale^2 (scale is
// linear per axis), is laid out at 16:9. Rounded to multiples of 8, height clamped to 540..4608 (width <= 8192).
// E050: `aspect` (width / height) defaults to 16:9; the VR profile passes the aspect of the rendered (symmetric cover)
// FOV, so pixels are square in tangent space (16:9 over PSVR2's ~1.39 FOV aspect gave ~63 % of the recommended
// vertical density, L4 play3).
inline Size FromRecommended(unsigned recW, unsigned recH, double scale, double aspect = 16.0 / 9.0)
{
    if (!recW || !recH) return {};
    if (!(scale >= 0.25 && scale <= 2.0)) scale = 1.0;
    if (!(aspect >= 0.75 && aspect <= 2.4)) aspect = 16.0 / 9.0;
    const double pixels = static_cast<double>(recW) * static_cast<double>(recH) * scale * scale;
    double h = std::sqrt(pixels / aspect);
    if (h < 540.0) h = 540.0;
    if (h > 4608.0) h = 4608.0;
    int height = static_cast<int>(std::lround(h / 8.0)) * 8;
    int width = static_cast<int>(std::lround(height * aspect / 8.0)) * 8;
    if (width > 8192) width = 8192;
    return {width, height};
}

// INI text such as "1.0" / "0.75"; anything unparsable or outside 0.25..2.0 -> 1.0.
inline double ParseScale(const wchar_t* text)
{
    if (!text || !*text) return 1.0;
    wchar_t* end{};
    const double v = std::wcstod(text, &end);
    if (end == text || !(v >= 0.25 && v <= 2.0)) return 1.0;
    return v;
}
}
