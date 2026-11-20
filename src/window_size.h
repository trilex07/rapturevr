#pragma once
#include <filesystem>
namespace winsize {
// Phase 3 (eye resolution): keep the game's windowed render size at width x height per eye even
// when that is larger than the desktop. Lets the window grow past the screen (WM_GETMINMAXINFO),
// logs every size change and the r_Width/r_Height console values, and re-requests the size
// through the console a few times if the game shrinks it. Opt-in; no game-memory writes.
void Arm(const std::filesystem::path& log, int width, int height);
}
