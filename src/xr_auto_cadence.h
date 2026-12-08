#pragma once
#include <algorithm>
#include <cstdint>

namespace xrauto {
// The display clock defines the slots. A completed native image always wins.
// On a gap, extrapolate at most one recent native interval, with half a display
// slot of tolerance for irregular timing. Zero means reuse the last image.
inline float GapBlend(std::int64_t display, std::int64_t newest, std::int64_t nativeStep,
                      std::int64_t period, bool freshNative = false) noexcept {
    if (freshNative || newest <= 0 || display <= newest || period <= 0 || period > 100'000'000 ||
        nativeStep < period / 2 || nativeStep > 4 * period)
        return 0;
    const auto ahead = display - newest;
    if (ahead > nativeStep + period / 2) return 0;
    return 1.f + static_cast<float>(std::min(ahead, nativeStep)) / static_cast<float>(nativeStep);
}
}
