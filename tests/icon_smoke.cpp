// L1: the embedded interaction icon (src/icon_data.h) is premultiplied, transparent at the border,
// visible in the middle, and the two states differ (E034).
#include <cstdio>
#include "icon_data.h"

static int Check(const std::uint8_t* px, const char* name)
{
    const int n = icondata::Size;
    long opaque = 0;
    for (int i = 0; i < n * n; ++i) {
        const std::uint8_t* p = px + 4 * i;
        if (p[0] > p[3] || p[1] > p[3] || p[2] > p[3]) { std::printf("%s: pixel %d not premultiplied\n", name, i); return 1; }
        if (p[3] > 200) ++opaque;
    }
    for (int x = 0; x < n; ++x)
        if (px[4 * x + 3] || px[4 * ((n - 1) * n + x) + 3]) { std::printf("%s: border not transparent\n", name); return 1; }
    if (opaque < n * n / 20) { std::printf("%s: only %ld opaque pixels\n", name, opaque); return 1; }
    std::printf("%s: ok (%ld opaque pixels)\n", name, opaque);
    return 0;
}

int main()
{
    int failed = Check(icondata::Idle, "idle") + Check(icondata::Active, "active");
    long diff = 0;
    for (int i = 0; i < icondata::Size * icondata::Size * 4; ++i) diff += icondata::Idle[i] != icondata::Active[i];
    if (diff < 1000) { std::printf("states nearly identical (%ld bytes differ)\n", diff); ++failed; }
    return failed;
}
