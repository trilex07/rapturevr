// L1: pad (E029) and HUD console-variable modules refuse cleanly outside the pinned game exe.
#include "../src/hud_hide.h"
#include "../src/pad_input.h"
#include <Windows.h>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

int main(int argc, char** argv)
{
    if (argc < 2) return 2;
    const std::filesystem::path dir = argv[1];
    std::filesystem::create_directories(dir);
    const auto log = dir / "pad_hud.log";
    std::filesystem::remove(log);
    const bool haveXinput = LoadLibraryW(L"xinput1_3.dll") != nullptr;
    pad::Options options;
    options.log = options.steps = options.noPitch = true;
    pad::Arm(log, options);
    hud::Arm(log, L"hud_hide 1;bad entry here;g_showhud 0");
    hud::ArmHideCursor(log);
    std::ifstream in(log);
    std::stringstream text;
    text << in.rdbuf();
    const std::string s = text.str();
    std::printf("%s", s.c_str());
    const bool padRefused = s.find(haveXinput ? "pad: image too small" : "pad: xinput1_3.dll not loaded") != std::string::npos;
    const bool hudRefused = s.find("hud: image too small") != std::string::npos;
    const bool cursorRefused = s.find("hud-cursor: not the pinned exe; refused") != std::string::npos;
    const bool parsed = s.find("hud: unreadable entry 'bad entry here'") != std::string::npos;
    if (!padRefused || !hudRefused || !cursorRefused || !parsed || s.find("armed") != std::string::npos || s.find("holding") != std::string::npos) {
        std::printf("FAIL padRefused=%d hudRefused=%d\n", padRefused, hudRefused);
        return 1;
    }
    std::printf("OK\n");
    return 0;
}
