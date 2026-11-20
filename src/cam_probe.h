// Phase 3, stage 1 (E023): read-only discovery of where the engine builds the camera
// it renders each eye with. Started by a request file in the captures folder, it
//  - lists every code reference to the named console-variable strings and their
//    backing variables,
//  - arms hardware READ/WRITE watchpoints on up to four backing variables on all
//    threads for a bounded window and records who touches them (thread, return RVA,
//    caller chain, argument registers and the bytes they point to),
//  - saves the live bytes of the functions involved (local diagnostic artifacts).
// No game memory or code is written; watchpoints are disarmed after the window.
#pragma once
#include <Windows.h>
#include <filesystem>

namespace camprobe {
// Polls %LOCALAPPDATA%\RaptureVR\captures\camprobe-<pid>.req; runs once per request
// (at most 3). The file's content is the watch window in milliseconds (100..10000).
void Arm(const std::filesystem::path& log);
}
