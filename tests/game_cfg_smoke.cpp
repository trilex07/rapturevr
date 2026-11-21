// L1 checks for src/game_cfg.cpp (E046): the game.cfg text edit.
#include <cstdio>
#include <string>
#include "game_cfg.h"

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)

int main()
{
    const std::string original =
        "-- [Game-Configuration]\r\nr_Width = 1920\r\nr_Height = 1080\r\nr_fullscreen = 1\r\nsys_spec = 3\r\nsys_spec_Shadows = 4\r\n"
        "r_antialiasingmode = 3\r\nr_TexMaxAnisotropy = 16\r\nr_TexMinAnisotropy = 16\r\n";
    const std::string first = gamecfg::Edit(original, true);
    CHECK(first.find("r_fullscreen = 0\r\n") != std::string::npos);
    CHECK(first.find("sys_spec = 1\r\n") != std::string::npos && first.find("sys_spec_Shadows = 1\r\n") != std::string::npos);
    CHECK(first.find("r_antialiasingmode = 0") != std::string::npos && first.find("r_TexMaxAnisotropy = 1\r\n") != std::string::npos);
    CHECK(first.find("r_Width = 2560") != std::string::npos && first.find("r_Height = 1440") != std::string::npos);
    CHECK(first.find("-- [Game-Configuration]") == 0);
    // Later starts: only windowed; the user's quality choices stay.
    const std::string later = gamecfg::Edit(original, false);
    CHECK(later.find("r_fullscreen = 0") != std::string::npos && later.find("sys_spec_Shadows = 4") != std::string::npos &&
          later.find("r_antialiasingmode = 3") != std::string::npos);
    // Missing key is appended, idempotent.
    const std::string bare = gamecfg::Edit("sys_spec = 2\n", false);
    CHECK(bare == "sys_spec = 2\nr_fullscreen = 0\n");
    CHECK(gamecfg::Edit(bare, false) == bare);
    CHECK(gamecfg::Edit(first, true) == first);
    std::printf(failures ? "game_cfg: %d failure(s)\n" : "game_cfg: ok\n", failures);
    return failures ? 1 : 0;
}
