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
    // B007: the first start keeps the user's graphics quality.
    CHECK(first.find("sys_spec = 3\r\n") != std::string::npos && first.find("sys_spec_Shadows = 4\r\n") != std::string::npos);
    const std::string preset = "sys_spec = 1\r\nsys_spec_Shadows = 1\r\nr_Width = 2560\r\n";
    CHECK(gamecfg::RestoreSpecs(preset, original) == "sys_spec = 3\r\nsys_spec_Shadows = 4\r\nr_Width = 2560\r\n");
    CHECK(gamecfg::RestoreSpecs("sys_spec = 1\r\nsys_spec_Shadows = 2\r\n", original) == "sys_spec = 1\r\nsys_spec_Shadows = 2\r\n");
    CHECK(gamecfg::RestoreSpecs("r_Width = 5\r\n", original) == "r_Width = 5\r\n");
    // B007: the GPU guard's lowering is undone unless the value was changed afterwards.
    CHECK(gamecfg::UndoGuard("sys_spec_Shadows = 2\r\nsys_spec_Water = 3\r\n", "sys_spec_Shadows 4 2\r\nsys_spec_Water 4 2\r\nr_Width 9 2\r\n") ==
          "sys_spec_Shadows = 4\r\nsys_spec_Water = 3\r\n");
    CHECK(gamecfg::UndoGuard(preset, "") == preset);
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
    // E059: eye size written on every start (first start: over the 2560x1440 preset), idempotent; 0 leaves it alone.
    const std::string sized = gamecfg::Edit(original, true, 2400, 2448);
    CHECK(sized.find("r_Width = 2400\r\n") != std::string::npos && sized.find("r_Height = 2448\r\n") != std::string::npos);
    CHECK(sized.find("2560") == std::string::npos);
    const std::string laterSized = gamecfg::Edit(original, false, 2272, 2320);
    CHECK(laterSized.find("r_Width = 2272\r\n") != std::string::npos && laterSized.find("sys_spec_Shadows = 4") != std::string::npos);
    CHECK(gamecfg::Edit(laterSized, false, 2272, 2320) == laterSized);
    CHECK(gamecfg::Edit(original, false, 0, 0) == later);
    int w = 0, h = 0;
    CHECK(gamecfg::ParseSize("2272x2320\r\n", w, h) && w == 2272 && h == 2320);
    CHECK(gamecfg::ParseSize("2405 2449", w, h) && w == 2400 && h == 2448);
    CHECK(!gamecfg::ParseSize("", w, h) && !gamecfg::ParseSize("100x100", w, h) && !gamecfg::ParseSize("abc", w, h));
    // E061: eye-size cache profile (no line = 0; the size still parses with the profile line after it)
    CHECK(gamecfg::CacheProfileOf("2408x2456\r\n") == 0 && gamecfg::CacheProfileOf("2672x2728\r\nprofile=1\r\n") == 1);
    CHECK(gamecfg::ParseSize("2672x2728\r\nprofile=1\r\n", w, h) && w == 2672 && h == 2728);
    std::printf(failures ? "game_cfg: %d failure(s)\n" : "game_cfg: ok\n", failures);
    // E063: anisotropy on every start (also over the first-start preset's 1); 0 leaves the file's value.
    gamecfg::SetAnisotropy(16);
    const std::string aniso = gamecfg::Edit(original, true);
    CHECK(aniso.find("r_TexMinAnisotropy = 16") != std::string::npos && aniso.find("r_TexMaxAnisotropy = 16") != std::string::npos);
    CHECK(gamecfg::Edit(aniso, false) == aniso);
    gamecfg::SetAnisotropy(3);
    CHECK(gamecfg::Edit(original, true) == first);
    gamecfg::SetAnisotropy(0);
    return failures ? 1 : 0;
}
