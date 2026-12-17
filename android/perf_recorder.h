// The performance recorder (docs/ANDROID.md "Recording a performance run", NOTES fix 324).
// android_main.cpp starts it when DES_PERF_REC=1 (the first screen's "Record performance log", launcher.ini
// or des.ini); perf_recorder.cpp holds everything else.
#pragma once
#include <stdint.h>
#include <string>

namespace perfrec {

// Makes files/logs/perf/<date>-<time>/ and starts the writer and sampler threads. Returns false (and writes
// nothing) when the folder cannot be made. Also sets DES_PERF=1, which makes the game's step loop report
// its per-step and player-position lines through ps3_perf_note.
bool start(const std::string& files_dir, int fps_target);

// The performance-hint thread's last report: target and measured frame time, in ns.
void adpf(int64_t target_ns, int64_t actual_ns);

// A mark: the player saw a stutter. src: "chord", "touch", "adb".
void mark(const char* src);

bool active();

}  // namespace perfrec
