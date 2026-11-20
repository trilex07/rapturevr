// L1: VrAimMode refuses cleanly outside the pinned game: no write location -> mode stays 0 (game),
// OnFrame leaves the game alone and the eye cameras keep the game's yaw.
#include "../src/vr_aim.h"
#include "../src/vr_settings.h"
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
    const auto log = dir / "vr_aim.log";
    std::filesystem::remove(log);
    vrsettings::SetAimMode(1);   // as the proxy's vrsettings::Load from VrAimMode=1
    vraim::Options options;
    options.mode = 1;
    vraim::Arm(log, options);
    float camera[12]{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    const vrm::Q head = vrm::YawPitchQ(0.4f, 0.2f);
    float body = 123.f;
    bool active = false;
    for (int frame = 0; frame < 300; ++frame) active = active || vraim::OnFrame(camera, &head, nullptr, &body);
    Sleep(2100);   // Locate is retried every 2 s
    active = active || vraim::OnFrame(camera, &head, nullptr, &body);
    const int effective = vraim::SetMode(2);
    float yaw{};
    const bool bodyOverride = vraim::BodyYaw(&yaw);
    Sleep(3300);   // the log line is written after 3 s
    std::ifstream in(log);
    std::stringstream text;
    text << in.rdbuf();
    const std::string s = text.str();
    std::printf("%s", s.c_str());
    const bool refusedLogged = s.find("vraim: write location refused") != std::string::npos;
    if (active || effective != 0 || bodyOverride || body != 123.f || vraim::Mode() != 0 || !refusedLogged) {
        std::printf("FAIL active=%d effective=%d bodyOverride=%d mode=%d refusedLogged=%d\n", active, effective, bodyOverride, vraim::Mode(), refusedLogged);
        return 1;
    }
    std::printf("OK\n");
    return 0;
}
