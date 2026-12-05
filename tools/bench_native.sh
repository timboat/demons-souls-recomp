#!/bin/bash
# usage: bench.sh <run-name> <seconds> [extra NAME=value ...]   (run inside the des-play container)
# Loads slot 1 from the title with scripted button presses, then records frame timing (DES_PERF) for the run.
set -u
D=/home/timboat/Documents/Claude/DemonsSoulsRecomp/demons-souls-recomp
NAME=$1; SECS=$2; shift 2
OUT=$D/logs/bench/$NAME; mkdir -p "$OUT"
cd "$D"
export DES_FULLSCREEN=0 DES_GOD=1 DES_SKIP_INTRO=1 DES_DISTROBOX= HITCH_MS=1
export DES_PERF=1 LD_PRESENT_LOG="$OUT/perf.txt" LD_PRESENT_LOG_FROM=0 LD_PRESENT_LOG_SECS=0
export PAD_SCRIPT="${PAD_SCRIPT:-22:0x0008,26:0x0008,30:0x4000,33:0x4000,36:0x4000,40:0x4000,44:0x4000,48:0x4000}"
for kv in "$@"; do export "$kv"; done
env | grep -E '^(DES_|PAD_SCRIPT|LD_PRESENT|HITCH)' | sort > "$OUT/env.txt"
timeout "$SECS" linux/native/play.sh > "$OUT/play_out.txt" 2>&1
cp logs/last_run_err.txt "$OUT/err.txt" 2>/dev/null
echo "done: $OUT"
