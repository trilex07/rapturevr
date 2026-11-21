// See game_cfg.h.
#include "game_cfg.h"
#include <Windows.h>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <cstring>
#include <sstream>

namespace gamecfg {
namespace {
// Line-based edit: for every line whose key (before '=', trimmed) matches `match`, the value after "= " is replaced.
// Returns how many lines were changed into `out`. Line endings and the rest of the file are kept byte for byte.
template <typename Match>
int Replace(const std::string& text, Match match, const char* value, std::string& out)
{
    out.clear();
    int hits = 0;
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        end = end == std::string::npos ? text.size() : end + 1;
        std::string line = text.substr(start, end - start);
        const size_t eq = line.find('=');
        if (eq != std::string::npos) {
            std::string key = line.substr(0, eq);
            while (!key.empty() && (key.back() == ' ' || key.back() == '\t')) key.pop_back();
            size_t k0 = 0;
            while (k0 < key.size() && (key[k0] == ' ' || key[k0] == '\t')) ++k0;
            if (match(key.substr(k0))) {
                size_t v = eq + 1;
                while (v < line.size() && (line[v] == ' ' || line[v] == '\t')) ++v;
                size_t ve = line.size();
                while (ve > v && (line[ve - 1] == '\n' || line[ve - 1] == '\r')) --ve;
                line = line.substr(0, v) + value + line.substr(ve);
                ++hits;
            }
        }
        out += line;
        start = end;
    }
    return hits;
}
bool SameKey(const std::string& a, const char* b) { return _stricmp(a.c_str(), b) == 0; }

// Sets "name = value" (case-insensitive key); appends the line when missing.
std::string Set(const std::string& text, const char* name, const char* value)
{
    std::string replaced;
    if (Replace(text, [&](const std::string& key) { return SameKey(key, name); }, value, replaced)) return replaced;
    std::string out = text;
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' ')) out.pop_back();
    const bool crlf = text.find("\r\n") != std::string::npos || text.empty();
    return out + (crlf ? "\r\n" : "\n") + name + " = " + value + (crlf ? "\r\n" : "\n");
}

void Log(const std::filesystem::path& log, const char* format, ...)
{
    FILE* file{};
    if (_wfopen_s(&file, log.c_str(), L"a") || !file) return;
    va_list arguments;
    va_start(arguments, format);
    vfprintf(file, format, arguments);
    va_end(arguments);
    fclose(file);
}

bool ReadAll(const std::filesystem::path& p, std::string& out)
{
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    std::ostringstream s;
    s << in.rdbuf();
    out = s.str();
    return true;
}

bool WriteAtomic(const std::filesystem::path& p, const std::string& text)
{
    const auto temp = p.wstring() + L".raptvr.tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << text;
        if (!out) return false;
    }
    return MoveFileExW(temp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
}

std::filesystem::path EnvPath(const wchar_t* name)
{
    wchar_t buffer[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(name, buffer, MAX_PATH);
    return n && n < MAX_PATH ? std::filesystem::path(buffer) : std::filesystem::path();
}
}

std::string Edit(const std::string& text, bool first)
{
    std::string out = text;
    if (first) {
        std::string specs;
        Replace(out, [](const std::string& key) { return _strnicmp(key.c_str(), "sys_spec", 8) == 0 && (key.size() == 8 || key[8] == '_'); }, "1", specs);
        out = specs;
        out = Set(out, "r_antialiasingmode", "0");
        out = Set(out, "r_TexMinAnisotropy", "1");
        out = Set(out, "r_TexMaxAnisotropy", "1");
        out = Set(out, "r_Width", "2560");
        out = Set(out, "r_Height", "1440");
    }
    return Set(out, "r_fullscreen", "0");
}

void Apply(const std::filesystem::path& log)
{
    const auto profile = EnvPath(L"USERPROFILE"), local = EnvPath(L"LOCALAPPDATA");
    if (profile.empty() || local.empty()) { Log(log, "game-cfg: USERPROFILE/LOCALAPPDATA unknown; nothing changed\n"); return; }
    const auto cfg = profile / L"Saved Games" / L"Rapture" / L"game.cfg";
    std::string text;
    if (!ReadAll(cfg, text)) { Log(log, "game-cfg: %ls not found (first game start creates it); nothing changed\n", cfg.c_str()); return; }
    const auto dir = local / L"RaptureVR" / L"gamecfg";
    const auto backup = dir / L"game.cfg.before-vr";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const bool first = !std::filesystem::exists(backup, ec);
    if (first && !CopyFileW(cfg.c_str(), backup.c_str(), TRUE)) {
        Log(log, "game-cfg: backup to %ls failed (error %lu); nothing changed\n", backup.c_str(), GetLastError());
        return;
    }
    const std::string edited = Edit(text, first);
    if (edited == text) { Log(log, "game-cfg: already set (%s)\n", first ? "first start" : "windowed"); return; }
    if (!WriteAtomic(cfg, edited)) { Log(log, "game-cfg: writing %ls failed (error %lu)\n", cfg.c_str(), GetLastError()); return; }
    Log(log, "game-cfg: %s applied to %ls%s%ls\n", first ? "VR start preset (sys_spec 1, AA 0, anisotropy 1, windowed 2560x1440)" : "windowed (r_fullscreen 0)",
        cfg.c_str(), first ? "; original kept as " : "", first ? backup.c_str() : L"");
}
}
