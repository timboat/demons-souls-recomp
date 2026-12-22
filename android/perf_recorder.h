// The performance recorder (docs/ANDROID.md "Recording a performance run", NOTES fix 364).
// android_main.cpp starts it when DES_PERF_REC=1 (the first screen's "Performance recording", launcher.ini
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

// Ends the recording: the hooks are taken away, the files closed. Nothing happens when none is running. why: a word
// for events.csv ("player", "time limit", "game ended"). wait_ms: wait at most that long for the files to be closed.
void stop(const char* why, int wait_ms = 0);

// A mark: the player saw a stutter. src: "chord", "touch", "adb".
void mark(const char* src);

}  // namespace perfrec
