// Diagnostic view of what the game actually presents. Evidence only: counts
// Present calls and saves the back buffer on request. Changes no render state.
#pragma once
#include <cstdio>
#include <filesystem>

namespace gfx {
// Patches IDXGISwapChain::Present in the shared DXGI vtable. Refuses if the slot
// does not point into dxgi.dll. Call off the loader lock.
bool InstallPresentProbe(FILE* log, const std::filesystem::path& logPath);
// The next Present saves the back buffer as a BMP under %LOCALAPPDATA%\RaptureVR\captures.
void RequestCapture();
long PresentCount();
}
