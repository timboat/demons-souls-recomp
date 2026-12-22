#!/bin/bash
# Pulls the newest performance run (the app's "Performance recording", NOTES fix 364) from the connected
# device over adb into perf_runs/<run>/, writes the report next to it and packs both into perf_runs/<run>.zip.
# Send that zip.
#
#   android/pull_perf.sh [run name | all]     default: the newest run (logs/perf/latest.txt)
#
# DES_APP_SUFFIX=.name picks a test app (build_apk.sh); ADB overrides the adb program; PERF_OUT the output folder.
# The game's own logs of that run (last_run_err.txt / last_run_out.txt) go into the folder too, when they are still on the
# device: they hold the [fps] lines and any crash. The device keeps the last two; the one that names the run is its own.
set -eo pipefail
here=$(cd "$(dirname "$0")" && pwd)
DES_ROOT=$(cd "$here/.." && pwd)
. "$here/env.sh"
ADB=${ADB:-$ANDROID_HOME/platform-tools/adb$DES_EXE}
PKG=io.github.timboat.desrecomp${DES_APP_SUFFIX:-}
SRC=/sdcard/Android/data/$PKG/files
OUT=${PERF_OUT:-$DES_ROOT/perf_runs}
fail() { echo "ERROR: $*" >&2; exit 1; }
if [ "$DES_HOST_OS" = windows ]; then
  export MSYS_NO_PATHCONV=1 MSYS2_ARG_CONV_EXCL='*'
  winp() { cygpath -m "$1"; }
else
  winp() { printf '%s\n' "$1"; }
fi
[ -x "$ADB" ] || ADB=$(command -v adb) || fail "no adb (the Android SDK's platform-tools: android/setup.sh fetches them)"
"$ADB" get-state >/dev/null 2>&1 || fail "no device (adb devices; accept the USB debugging prompt on the device)"
"$ADB" shell "[ -d '$SRC/logs/perf' ]" || fail "no $SRC/logs/perf on the device: turn on 'Performance recording' on the app's first screen and play first"

want=${1:-}
if [ "$want" = all ]; then
  runs=$("$ADB" shell "ls '$SRC/logs/perf'" | tr -d '\r' | grep -E '^[0-9]{8}-[0-9]{6}$' || true)
else
  [ -n "$want" ] || want=$("$ADB" shell "cat '$SRC/logs/perf/latest.txt'" | tr -d '\r\n')
  [ -n "$want" ] || fail "no run on the device"
  runs=$want
fi
[ -n "$runs" ] || fail "no run on the device"
# a run's name becomes a folder that is made anew below: nothing else may get there
for r in $runs; do
  case $r in [0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9]-[0-9][0-9][0-9][0-9][0-9][0-9]) ;; *) fail "not a run's name: $r (like 20261222-221500, or all)" ;; esac
done
mkdir -p "$OUT"
PY=
for _p in "$DES_ROOT/.venv/Scripts/python.exe" "$DES_ROOT/.venv/bin/python3" python3 python; do
  command -v "$_p" >/dev/null 2>&1 && "$_p" -c "import zipfile" 2>/dev/null && { PY=$_p; break; }
done
for r in $runs; do
  dst=$OUT/$r
  rm -rf "$dst.tmp"; mkdir -p "$dst.tmp"
  echo "pulling $r ..."
  "$ADB" pull "$SRC/logs/perf/$r/." "$(winp "$dst.tmp")" >/dev/null || fail "adb pull of $r failed"
  for v in "" _prev; do
    if "$ADB" shell "grep -q 'performance recorder on: .*/$r' '$SRC/logs/last_run_err$v.txt' 2>/dev/null && echo yes" | grep -q yes; then
      for n in err out; do
        "$ADB" pull "$SRC/logs/last_run_$n$v.txt" "$(winp "$dst.tmp/last_run_$n.txt")" >/dev/null 2>&1 || true
      done
      break
    fi
  done
  # what is on this computer: the code the app was built from
  { echo "pulled: $(date '+%Y-%m-%d %H:%M:%S')"
    echo "package: $PKG"
    echo "git: $(git -C "$DES_ROOT" rev-parse --short HEAD 2>/dev/null || echo unknown) $(git -C "$DES_ROOT" branch --show-current 2>/dev/null || true)"
  } > "$dst.tmp/pc_info.txt"
  rm -rf "$dst"; mv "$dst.tmp" "$dst"
  if [ -n "$PY" ] && [ -f "$DES_ROOT/tools/android_perf_report.py" ]; then
    PYTHONUTF8=1 "$PY" -I "$(winp "$DES_ROOT/tools/android_perf_report.py")" "$(winp "$dst")" -o "$(winp "$dst/report.md")" >/dev/null ||
      echo "warning: the report could not be made (the zip has the raw files)"
  fi
  if [ -n "$PY" ]; then
    "$PY" -I - "$(winp "$dst")" "$(winp "$OUT/$r.zip")" <<'PYEOF'
import os, sys, zipfile
src, dst = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(dst, 'w', zipfile.ZIP_DEFLATED) as z:
    for root, _, files in os.walk(src):
        for n in files:
            p = os.path.join(root, n)
            z.write(p, os.path.join(os.path.basename(src), os.path.relpath(p, src)))
PYEOF
  elif command -v zip >/dev/null 2>&1; then
    (cd "$OUT" && zip -qr "$r.zip" "$r")
  else
    echo "warning: no zip tool; send the folder $dst"
  fi
  echo "run folder: $dst"
  if [ -f "$OUT/$r.zip" ]; then echo "zip:        $OUT/$r.zip ($(du -h "$OUT/$r.zip" | cut -f1))"; fi
done
