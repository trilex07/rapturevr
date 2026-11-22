// E064: which Track View sequences the game is playing (read only), for the memory-scene haptics.
//
// The memory scenes ("light people" re-enacting a moment, with voice-over) are Track View sequences named VO_SEQ_*
// in levels/production/level.pak moviedata.xml (77 of the 99 sequences; RaptureObjectTilt.lua has a SequenceName
// property: a tuned light orb starts one). The movie system is the gEnv field at exe+0x1EBCDE8 (CMovieSystem,
// vtable exe+0x1C472C0; e64-mov2 external read: +0x28 = vector of the 99 sequences, name char* at sequence +0x48).
// Playing sequences: vector at +0x40, 0x20-byte elements whose first qword is the sequence (e64-vt1 live code:
// vtable[16] GetNumPlayingSequences = ([+0x48]-[+0x40])>>5); an element that is not one of the 99 sequences makes the
// whole read untrusted (empty). Polled every 100 ms on an own thread with SEH-guarded reads; nothing is written to
// the game and no engine function is called (except the lab-only MovieTestSequence: CMovieSystem::PlaySequence(name)
// = vtable +0xD0, e64-vt1, called once on the game's polling thread through the pad hook).
//
// INI: MovieWatch=1 (default with the haptics), MemorySequencePrefix=VO_SEQ_. Log: "movie: start <name> ..." /
// "movie: stop <name> ..." for every sequence (intro_video_game_fade included) and the memory-start serial.
#pragma once
#include <filesystem>
#include <string>

namespace moviewatch {
void Start(const std::filesystem::path& log, const std::filesystem::path& ini);
// Grows by one each time a sequence matching the memory prefix starts (any thread).
unsigned long long MemoryStarts();
// Name of the last started memory sequence (for logs).
std::string LastMemory();
// True while at least one memory sequence plays.
bool MemoryPlaying();
}
