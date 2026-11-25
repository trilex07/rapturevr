// B005 (tester report 2026-11-25): the intro video on the 16:9 cinema screen.
//
// The game's Flash player lays the video out for a 16:9 stage fitted to the HEIGHT of the near-square eye image and
// clips it on the CPU: the video quad is a Draw(4) that covers the eye image width with cropped texture coordinates
// (L2 e76-video2: squeezing its viewport only narrowed the same cropped picture). So the whole frame cannot be brought
// back by moving the game's draw; this module draws the frame itself: Y, U, V planes (1920x1080 + 2 x 960x540 A8,
// e76-census1) with a BT.601 pass into the rectangle the caller gives, in an own device-context state (nothing of the
// game's pipeline state is touched). prompt_draw skips the game's draw when this returns true.
#pragma once
#include <d3d11.h>
#include <filesystem>

namespace videowide {
void SetLog(const std::filesystem::path& log);
bool Draw(ID3D11DeviceContext* context, ID3D11ShaderResourceView* y, ID3D11ShaderResourceView* u, ID3D11ShaderResourceView* v, const D3D11_VIEWPORT& rect);
}
