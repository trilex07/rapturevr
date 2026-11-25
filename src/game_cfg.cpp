// See game_cfg.h.
#include "game_cfg.h"
#include <Windows.h>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <cstring>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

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

namespace { int anisotropy = 0; }
void SetAnisotropy(int n) { anisotropy = n == 1 || n == 2 || n == 4 || n == 8 || n == 16 ? n : 0; }

std::string Edit(const std::string& text, bool first, int eyeW, int eyeH)
{
    std::string out = text;
    if (first) {
        // B007 (tester report 2026-11-25): the sys_spec groups are no longer set to 1 here; the graphics quality the
        // user saved in the game stays (the GPU guard of cvar_ab lowers it for one session only, see UndoGuard).
        out = Set(out, "r_antialiasingmode", "0");
        out = Set(out, "r_TexMinAnisotropy", "1");
        out = Set(out, "r_TexMaxAnisotropy", "1");
        out = Set(out, "r_Width", "2560");
        out = Set(out, "r_Height", "1440");
    }
    // E059: the engine builds its eye targets at the game.cfg size and keeps them (a later r_Width change is rebuilt
    // back to that size), so the wanted eye size has to be in game.cfg before the engine reads it.
    if (eyeW >= 64 && eyeH >= 64) {
        out = Set(out, "r_Width", std::to_string(eyeW).c_str());
        out = Set(out, "r_Height", std::to_string(eyeH).c_str());
    }
    // E063: anisotropic filtering is REQUIRE_LEVEL_RELOAD in this engine (Game.log), so it is written here on every start
    // (the first-start preset's 1 left textures blurred at grazing angles: road, roofs).
    if (anisotropy) {
        out = Set(out, "r_TexMinAnisotropy", std::to_string(anisotropy).c_str());
        out = Set(out, "r_TexMaxAnisotropy", std::to_string(anisotropy).c_str());
    }
    return Set(out, "r_fullscreen", "0");
}

namespace {
bool SpecKey(const std::string& key) { return _strnicmp(key.c_str(), "sys_spec", 8) == 0 && (key.size() == 8 || key[8] == '_'); }
std::string Trim(std::string v)
{
    while (!v.empty() && (v.back() == ' ' || v.back() == '\t' || v.back() == '\r' || v.back() == '\n')) v.pop_back();
    size_t a = 0;
    while (a < v.size() && (v[a] == ' ' || v[a] == '\t')) ++a;
    return v.substr(a);
}
// key and value of every "key = value" line accepted by `match`, in file order.
template <typename Match>
std::vector<std::pair<std::string, std::string>> Values(const std::string& text, Match match)
{
    std::vector<std::pair<std::string, std::string>> out;
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        end = end == std::string::npos ? text.size() : end + 1;
        const std::string line = text.substr(start, end - start);
        start = end;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = Trim(line.substr(0, eq));
        if (match(key)) out.emplace_back(key, Trim(line.substr(eq + 1)));
    }
    return out;
}
std::string SetExisting(const std::string& text, const std::string& name, const std::string& value)
{
    std::string replaced;
    return Replace(text, [&](const std::string& key) { return SameKey(key, name.c_str()); }, value.c_str(), replaced) ? replaced : text;
}
}

std::string RestoreSpecs(const std::string& text, const std::string& original)
{
    const auto now = Values(text, SpecKey);
    if (now.empty()) return text;
    for (const auto& kv : now) if (kv.second != "1") return text;   // the user changed something since: theirs
    std::string out = text;
    for (const auto& kv : Values(original, SpecKey)) out = SetExisting(out, kv.first, kv.second);
    return out;
}

std::string UndoGuard(const std::string& text, const std::string& guardText)
{
    std::string out = text;
    std::istringstream in(guardText);
    std::string name, user, guard;
    while (in >> name >> user >> guard) {
        if (!SpecKey(name)) continue;
        bool lowered = false;   // still at the guard's value; otherwise the user changed it afterwards: kept
        for (const auto& kv : Values(out, [&](const std::string& key) { return SameKey(key, name.c_str()); })) lowered = kv.second == guard;
        if (lowered) out = SetExisting(out, name, user);
    }
    return out;
}

void NoteGuardLowered(const char* name, int userValue, int guardValue)
{
    const auto local = EnvPath(L"LOCALAPPDATA");
    if (local.empty()) return;
    const auto file = local / L"RaptureVR" / L"gamecfg" / L"spec-guard.txt";
    std::string text;
    ReadAll(file, text);
    std::istringstream in(text);
    std::string n, u, g;
    while (in >> n >> u >> g) if (SameKey(n, name)) return;   // the first (the user's) value of a session chain is kept
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    WriteAtomic(file, text + name + " " + std::to_string(userValue) + " " + std::to_string(guardValue) + "\r\n");
}

namespace {
std::filesystem::path EyeSizeFile()
{
    const auto local = EnvPath(L"LOCALAPPDATA");
    return local.empty() ? std::filesystem::path() : local / L"RaptureVR" / L"eye-size.txt";
}
}

bool ParseSize(const std::string& text, int& w, int& h)
{
    w = h = 0;
    int a = 0, b = 0;
    char sep[4]{};
    if (sscanf_s(text.c_str(), "%d%3[xX ]%d", &a, sep, static_cast<unsigned>(sizeof sep), &b) != 3) return false;
    if (a < 256 || b < 256 || a > 8192 || b > 8192) return false;
    w = a & ~7; h = b & ~7;
    return true;
}

namespace { int cacheProfile = 0; }   // E061: EyeSizeCacheProfile (INI); a cache saved by an older profile is ignored once
void SetEyeSizeCacheProfile(int profile) { cacheProfile = profile; }

int CacheProfileOf(const std::string& text)
{
    const auto at = text.find("profile=");
    return at == std::string::npos ? 0 : std::atoi(text.c_str() + at + 8);
}

bool LoadEyeSize(int& w, int& h)
{
    const auto p = EyeSizeFile();
    std::string text;
    if (p.empty() || !ReadAll(p, text)) return false;
    if (CacheProfileOf(text) < cacheProfile) { w = h = 0; return false; }   // E061: older profile -> EyeSizeFirstStart
    return ParseSize(text, w, h);
}

void SaveEyeSize(int w, int h)
{
    const auto p = EyeSizeFile();
    if (p.empty() || w < 256 || h < 256) return;
    int ow = 0, oh = 0;
    if (LoadEyeSize(ow, oh) && ow == (w & ~7) && oh == (h & ~7)) return;
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    WriteAtomic(p, std::to_string(w) + "x" + std::to_string(h) + "\r\nprofile=" + std::to_string(cacheProfile) + "\r\n");
}

namespace {
std::filesystem::path ResAdaptFile()
{
    const auto local = EnvPath(L"LOCALAPPDATA");
    return local.empty() ? std::filesystem::path() : local / L"RaptureVR" / L"res-adapt.txt";
}
}

std::string LoadResAdaptText()
{
    const auto p = ResAdaptFile();
    std::string text;
    if (p.empty() || !ReadAll(p, text)) return {};
    return text;
}

void SaveResAdaptText(const std::string& text)
{
    const auto p = ResAdaptFile();
    if (p.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    WriteAtomic(p, text);
}

int EyeSizeCacheProfile() { return cacheProfile; }

void Apply(const std::filesystem::path& log, int eyeW, int eyeH)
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
    // B007: the user's saved graphics quality. (1) Once per machine: builds up to 20261123 set every sys_spec group to 1
    // at the first start; if all of them are still 1, the values of the pre-VR original come back. (2) What the GPU
    // guard lowered in the last session (spec-guard.txt, cvar_ab) goes back to the user's value unless they changed it.
    const auto restoredMark = dir / L"specs-restored", guardFile = dir / L"spec-guard.txt";
    std::string wanted = text;
    if (!first && !std::filesystem::exists(restoredMark, ec)) {
        std::string original;
        if (ReadAll(backup, original)) {
            wanted = RestoreSpecs(text, original);
            Log(log, wanted == text ? "game-cfg: sys_spec values are not the old all-1 preset (or equal the original); kept\n"
                                    : "game-cfg: old all-1 sys_spec preset found; the values of the pre-VR game.cfg are restored (B007)\n");
        }
    }
    if (std::string guardText; ReadAll(guardFile, guardText)) {
        const std::string undone = UndoGuard(wanted, guardText);
        if (undone != wanted) Log(log, "game-cfg: sys_spec values lowered by the GPU guard in the last session are set back to the saved ones (B007)\n");
        wanted = undone;
    }
    const std::string edited = Edit(wanted, first, eyeW, eyeH);
    { std::ofstream mark(restoredMark, std::ios::binary | std::ios::app); }
    std::filesystem::remove(guardFile, ec);
    if (edited == text) { Log(log, "game-cfg: already set (%s; eye size %dx%d)\n", first ? "first start" : "windowed", eyeW, eyeH); return; }
    if (!WriteAtomic(cfg, edited)) { Log(log, "game-cfg: writing %ls failed (error %lu)\n", cfg.c_str(), GetLastError()); return; }
    Log(log, "game-cfg: %s applied to %ls%s%ls\n", first ? "VR start preset (AA 0, anisotropy 1, windowed 2560x1440; sys_spec kept)" : "windowed (r_fullscreen 0)",
        cfg.c_str(), first ? "; original kept as " : "", first ? backup.c_str() : L"");
    if (eyeW >= 64 && eyeH >= 64) Log(log, "game-cfg: eye size %dx%d written as r_Width/r_Height before the engine reads it (E059)\n", eyeW, eyeH);
}
namespace {
int upsOutW{}, upsOutH{}, upsRenderW{}, upsRenderH{}, upsPct{};
}
void SetUpscaleStart(int outW, int outH, int renderW, int renderH, int percent)
{
    upsOutW = outW; upsOutH = outH; upsRenderW = renderW; upsRenderH = renderH; upsPct = percent;
}
bool UpscaleStart(int& outW, int& outH, int& renderW, int& renderH, int& percent)
{
    outW = upsOutW; outH = upsOutH; renderW = upsRenderW; renderH = upsRenderH; percent = upsPct;
    return upsPct > 0 && upsOutW > 0 && upsRenderW > 0 && upsRenderW < upsOutW;
}
void UpscaleRenderSize(int outW, int outH, int percent, int& renderW, int& renderH)
{
    renderW = (outW * percent / 100) & ~7; renderH = (outH * percent / 100) & ~7;
    if (renderW < 256) renderW = 256;
    if (renderH < 256) renderH = 256;
}
}
