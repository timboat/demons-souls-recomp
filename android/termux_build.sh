#!/data/data/com.termux/files/usr/bin/bash
# Builds Demon's Souls on an Android handheld or phone, in Termux, from your own disc: no computer.
#
#   bash termux_build.sh [/sdcard/Download/yourdisc.iso]
#
# With no argument it finds the disc image itself: the one the app chose (/sdcard/DemonsSoulsRecomp/disc_path.txt),
# else the Demon's Souls .iso / .zip / dumped folder in Download, ROMs, Documents or anywhere in the first levels
# of shared storage. The app (its first-run guide) shows the one command to paste:
#   DES_GUIDED=1 bash <(curl -fsSL https://github.com/timboat/demons-souls-recomp/releases/latest/download/termux_build.sh)
# While it runs it writes /sdcard/DemonsSoulsRecomp/progress.txt (step|steps|words|minutes left), which the app shows.
#
# This one file is enough: run outside a copy of the repository, it downloads the release's source into
# ~/demons-souls-recomp and goes on there. A .dkey file next to an encrypted image is picked up by itself; a
# dumped disc folder also works. It installs the Termux packages, extracts and decrypts the game, recompiles
# its code (setup/setup.py --lift-only, the desktop setup's own steps), builds SDL2 and glslang
# (android/build_deps.sh) and the game library, and puts the game files and the library in
# /sdcard/DemonsSoulsRecomp, where the app (the "shell" APK) reads them. Safe to run again: finished steps are
# skipped. Keep the device on the charger and Termux open.
# The game files and the library are made from your disc: they are for your devices only. Never share them.
#
# Environment: JOBS (compile jobs; default by free memory, at most 4), DES_TAG (release to download),
# DES_HOME (where to download to), DES_SRC_ARCHIVE (a source .tar.gz already on the device),
# DES_SHARED (default /sdcard/DemonsSoulsRecomp), DES_ANDROID_PREFIX / DES_ANDROID_SRC (build_deps.sh),
# DES_GUIDED=1 (started from the app's guide: no questions, the downloads it announced are taken as agreed),
# DES_APP_ID (the app to bring back at the end; default io.github.timboat.desrecomp.shell).
set -eo pipefail
REPO=timboat/demons-souls-recomp
DES_TAG=${DES_TAG:-}   # the release workflow writes the tag here in the copy it attaches to a release
TOTAL=6
NEED_GAME=8500   # MB: the extracted game files
NEED_BUILD=3000  # MB: toolkit, recompiled code, SDL2 + glslang, the library and its copy in the app
NEED_PKG=1500    # MB: the Termux packages
NEED_SPARE=1000  # MB

EST=(0 1 3 7 2 12 1)   # minutes each step usually takes on a Snapdragon 8 Gen 2 (index = step)
shared=${DES_SHARED:-/sdcard/DemonsSoulsRecomp}
PROG=0   # 1 once progress.txt can be written
[ "${DES_GUIDED:-}" != 1 ] || export DS_ASSUME_YES=1

fail() { printf '\nERROR: %s\n' "$*" >&2; progress failed "$*"; exit 1; }
# progress.txt for the app: step|steps|words|minutes left|time now (seconds since 1970). The app judges "still
# working" by that time, not by the file's date (which shared storage can leave stale). Written in place.
left_min() {
  local i t=0 spent rest
  spent=$(( ($(date +%s) - ${STEP_AT:-0}) / 60 ))   # a separate line: "local a=.. b=$a" would not see a
  rest=$(( ${EST[${N:-0}]:-0} - spent )); [ "$rest" -ge 1 ] || rest=1
  for i in $(seq $((${N:-0} + 1)) "$TOTAL"); do t=$((t + EST[i])); done
  echo $((t + rest))
}
progress() { [ "$PROG" = 1 ] || return 0
  printf '%s|%s|%s|%s|%s\n' "${1:-$N}" "$TOTAL" "${2:-$STEP_WORDS}" "$(left_min)" "$(date +%s)" > "$shared/progress.txt" 2>>"${root:-/tmp}/port/beat.log" || true; }
step() {
  N=$((${N:-0} + 1)); STEP_AT=$(date +%s);   # epoch seconds: SECONDS restarts in the background heartbeat
  STEP_WORDS=$*
  local left; left=$(left_min)
  printf '\n############################################################\n'
  printf '  STEP %s OF %s: %s\n' "$N" "$TOTAL" "$*"
  printf '  %s minutes so far, about %s minutes left\n' "$((SECONDS / 60))" "$left"
  printf '############################################################\n'
  printf '%s|%s|%s\n' "$N" "$STEP_AT" "$STEP_WORDS" > "$root/port/.step"
  progress
}
beat() {   # a subshell: the step comes from .step
  local line
  set +e
  while sleep 20; do
    line=$(cat "$root/port/.step" 2>/dev/null) || continue
    IFS='|' read -r N STEP_AT STEP_WORDS <<< "$line"
    progress
  done
}
free_mb() { df -Pk "$1" | awk 'NR==2 {print int($4 / 1024)}'; }

[ "$(uname -o 2>/dev/null)" = Android ] && command -v pkg >/dev/null ||
  fail "this script runs in Termux (https://termux.dev) on an Android device"
[ "$(uname -m)" = aarch64 ] || fail "this needs a 64-bit ARM device; this one is $(uname -m)"
api=$(getprop ro.build.version.sdk 2>/dev/null || true)
[ -z "$api" ] || [ "$api" -ge 30 ] || fail "this needs Android 11 or newer (the app reads the game with 'All files access')"

# Outside a copy of the repository: fetch one, then run the script in it.
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/.." && pwd)
if [ ! -f "$root/setup/setup.py" ]; then
  root=${DES_HOME:-$HOME/demons-souls-recomp}
  printf '\nGetting the port into %s\n' "$root"
  mkdir -p "$root"
  command -v curl >/dev/null || pkg install -y curl || fail "could not install curl"
  archive=${DES_SRC_ARCHIVE:-}
  if [ -z "$archive" ]; then
    if [ -z "$DES_TAG" ]; then   # where the "latest release" page leads names the tag
      DES_TAG=$(curl -fsSLI -o /dev/null -w '%{url_effective}' "https://github.com/$REPO/releases/latest") ||
        fail "could not reach github.com: check the internet connection and run this again"
      DES_TAG=${DES_TAG##*/}
    fi
    archive=$root/source-$DES_TAG.tar.gz
    [ -f "$archive" ] || {
      curl -fL --retry 3 -o "$archive.part" "https://github.com/$REPO/archive/refs/tags/$DES_TAG.tar.gz" ||
        fail "could not download release $DES_TAG: check the internet connection and run this again"
      mv "$archive.part" "$archive"
    }
  fi
  # Unpacked over what is there: game/, deps/ and port/ are not in the archive, so finished work stays. Beside it first:
  # the archive gives every file the date of the release, and the build goes by dates. A file that did not change keeps
  # the date it has here (nothing to compile again), a changed one gets today's (older than the last build otherwise,
  # when the release was made before that build: the change would be left out).
  fresh=$root/.source-new
  rm -rf "$fresh"; mkdir -p "$fresh"
  tar -xzf "$archive" -C "$fresh" --strip-components=1 || fail "the source archive $archive is damaged: delete it and run this again"
  (cd "$fresh" && find . -type f -print0 | while IFS= read -r -d '' f; do
     if cmp -s "$f" "$root/$f"; then touch -r "$root/$f" "$f"; else touch "$f"; fi
   done) && cp -a "$fresh/." "$root/" || fail "could not unpack the source into $root (is the storage full?)"
  rm -rf "$fresh"
  [ -f "$root/android/termux_build.sh" ] && [ -f "$root/setup/setup.py" ] ||
    fail "release ${DES_TAG:-in $archive} has no on-device build (it is from before this was added)"
  exec bash "$root/android/termux_build.sh" "$@"
fi
here=$root/android
case $(cd "$root" && pwd -P) in
  /sdcard/*|/storage/*) fail "shared storage cannot hold the build: move this folder into Termux's home (cp -r \"$root\" ~/)" ;;
esac

# Everything is also written to a log, for bug reports.
mkdir -p "$root/port"
log=$root/port/termux_build.log
exec > >(tee -a "$log") 2>&1
export PYTHONUNBUFFERED=1
printf '\n=== termux_build.sh, %s\n' "$(date)"
command -v termux-wake-lock >/dev/null && termux-wake-lock || true   # the build must go on with the screen off
# Tells the app the build is alive (its time left counts down) even in a step that prints nothing for minutes.
heartbeat=
trap 'rc=$?; [ -z "$heartbeat" ] || kill "$heartbeat" 2>/dev/null; [ $rc = 0 ] || printf "\nStopped. The log is %s. Running this again goes on where it stopped.\n" "$log"' EXIT

# --- 1: storage ----------------------------------------------------------------------------------
step "Storage"
writable() { mkdir -p "$shared" 2>/dev/null && : > "$shared/.write_test" 2>/dev/null && rm -f "$shared/.write_test"; }
if ! writable; then
  echo "Termux needs access to your files (for your disc image, and to hand the result to the app)."
  echo ">>> Tap ALLOW in the window that opens. <<<"
  command -v termux-setup-storage >/dev/null && termux-setup-storage
  for _ in $(seq 120); do writable && break; sleep 2; done   # waits for the tap: no Enter to press
  writable || fail "cannot write $shared: allow Termux file access (Android Settings > Apps > Termux > Permissions > Files) and run this again"
fi
PROG=1
progress 1 "Storage"
beat >/dev/null 2>&1 &
heartbeat=$!

game_done=; [ -f "$root/game/.extracted" ] || [ -f "$root/game/PS3_GAME/USRDIR/EBOOT.elf" ] && game_done=1
need=$NEED_SPARE
if [ -z "$game_done" ]; then   # what an earlier, stopped run extracted already counts
  got=$(du -skL "$root/game" 2>/dev/null | awk '{print int($1 / 1024)}' || true)   # no game/ yet: nothing
  [ "${got:-0}" -ge "$NEED_GAME" ] || need=$((need + NEED_GAME - ${got:-0}))
fi
[ -f "$root/port/build_termux/libmain.so" ] || need=$((need + NEED_BUILD))
command -v clang >/dev/null || need=$((need + NEED_PKG))
have=$(free_mb "$shared")
echo "free: ${have} MB, needed: about ${need} MB"
[ "$have" -ge "$need" ] || fail "not enough free storage: about $((need - have)) MB more is needed"

# The game files live in shared storage, where the app can read them: game/ here is a link to them.
if [ -z "$game_done" ] && [ ! -e "$root/game" ]; then
  mkdir -p "$shared/game"
  ln -s "$shared/game" "$root/game"
elif [ -L "$root/game" ]; then
  mkdir -p "$shared/game"
fi

# The disc image: the argument; else the one the app chose (disc_path.txt); else the Demon's Souls image found in
# Download, ROMs, Documents and the first levels of shared storage.
DeS_NAME='(demon.?s.?soul|blus30443|bles00932|bces00644|bcas20071|bcjs30022|bcus98)'
is_ps3_image() {   # an ISO 9660 image (CD001 at 0x8001) or a zip, big enough to be a disc
  [ "$(stat -c %s "$1" 2>/dev/null || echo 0)" -ge 1073741824 ] || return 1
  case "$1" in *.[Zz][Ii][Pp]) return 0 ;; esac
  [ "$(dd if="$1" bs=1 skip=32769 count=5 2>/dev/null)" = CD001 ]
}
find_discs() {   # prints one candidate per line, the usual folders first
  local f
  { find /sdcard -maxdepth 4 \( -path /sdcard/Android -o -path "$shared" -o -name '.*' \) -prune -o \
        -type f \( -iname '*.iso' -o -iname '*.zip' \) -print 2>/dev/null
    find /sdcard -maxdepth 4 \( -path /sdcard/Android -o -path "$shared" -o -name '.*' \) -prune -o \
        -type d -iname '*demon*soul*' -print 2>/dev/null
  } | grep -iE "/[^/]*$DeS_NAME[^/]*$" |
  awk '{ k = ($0 ~ /\/[Rr][Oo][Mm]/) ? 0 : ($0 ~ /\/Download/) ? 1 : 2; print k "\t" $0 }' | sort -s -n -k1,1 | cut -f2- |
  while IFS= read -r f; do
    if [ -d "$f" ]; then [ -f "$f/PS3_GAME/USRDIR/EBOOT.BIN" ] && echo "$f"
    else is_ps3_image "$f" && echo "$f"; fi
  done
}
if [ $# -eq 0 ] && [ -z "$game_done" ]; then
  chosen=
  if [ -f "$shared/disc_path.txt" ]; then
    chosen=$(head -n 1 "$shared/disc_path.txt" | tr -d '\r')
    [ -e "$chosen" ] || chosen=
    [ -z "$chosen" ] || echo "disc image (chosen in the app): $chosen"
  fi
  if [ -z "$chosen" ]; then
    echo "Looking for your Demon's Souls disc image..."
    mapfile -t found < <(find_discs)
    if [ ${#found[@]} -eq 1 ]; then
      chosen=${found[0]}
    elif [ ${#found[@]} -gt 1 ] && [ -t 0 ] && [ "${DES_GUIDED:-}" != 1 ]; then
      printf '  %s\n' "${found[@]}"
      chosen=${found[0]}
    elif [ ${#found[@]} -gt 1 ]; then
      chosen=${found[0]}   # the usual folders come first; the app's step 2 can choose another
      echo "more than one found; using the first (choose another in the app, step 2, and run this again)"
    fi
    [ -z "$chosen" ] || echo "disc image: $chosen"
  fi
  [ -n "$chosen" ] ||
    fail "I could not find your Demon's Souls disc image. Open the app, choose it in step 2, and run this again (or: bash termux_build.sh /sdcard/Download/yourdisc.iso)"
  set -- "$chosen"
fi
if [ $# -gt 0 ] && [ "${1#-}" = "$1" ] && [ -z "$game_done" ] && [ ! -e "$1" ]; then
  fail "no such disc image: $1"
fi

# --- 2: packages ---------------------------------------------------------------------------------
step "Termux packages"
want=(clang lld cmake ninja git python python-pycryptodomex vulkan-headers libglvnd-dev curl)
missing() { need_pkg=(); for p in "${want[@]}"; do dpkg -s "$p" >/dev/null 2>&1 || need_pkg+=("$p"); done; [ ${#need_pkg[@]} -gt 0 ]; }
if missing; then
  echo "installing: ${need_pkg[*]}"
  pkg install -y "${need_pkg[@]}" || { pkg update -y && pkg install -y "${need_pkg[@]}"; } || true
  ! missing || fail "could not install: ${need_pkg[*]}. Run 'pkg upgrade' (it updates Termux), then this again."
fi
echo "all there"

# --- 3: the game ---------------------------------------------------------------------------------
step "The game files and code, from your disc"
# a half-made clone (stopped while downloading) is removed, so that setup clones it again
r=$root/deps/ps3recomp
[ ! -d "$r/.git" ] || git -C "$r" rev-parse -q --verify HEAD >/dev/null 2>&1 || rm -rf "$r"
export DS_SETUP_NAME="bash $here/termux_build.sh"   # what its messages say to run again
python "$root/setup/setup.py" --lift-only "$@"
[ -f "$root/port/.lifted" ] || fail "the game's code was not recompiled (see above)"

# --- 4: libraries --------------------------------------------------------------------------------
step "SDL2 and glslang"
prefix=${DES_ANDROID_PREFIX:-$root/deps/android/prefix-arm64}
if [ -f "$prefix/.built" ]; then
  echo "already built"
else
  bash "$here/build_deps.sh" > "$root/port/build_deps.log" 2>&1 ||
    { tail -n 30 "$root/port/build_deps.log"; fail "SDL2 / glslang did not build (port/build_deps.log)"; }
  : > "$prefix/.built"
  echo "built"
fi

# --- 5: the library ------------------------------------------------------------------------------
if [ -z "${JOBS:-}" ]; then   # a compiler can take 2 GB
  JOBS=$(awk '/^MemAvailable/ {n = int($2 / 2000000); print (n < 1 ? 1 : n > 4 ? 4 : n)}' /proc/meminfo)
fi
step "The game library ($JOBS jobs at a time)"
build=$root/port/build_termux
# as android/build_so.sh, with Termux's clang in place of the NDK toolchain; -g0: the phone's storage
flags="--target=aarch64-linux-android29 -ffp-contract=off -g0 -w"   # -w: progress lines, not screens of warnings
cmake -S "$root/project" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Fast \
      -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
      -DCMAKE_PREFIX_PATH="$prefix" -DCMAKE_FIND_ROOT_PATH="$prefix" -DSDL2_DIR="$prefix/lib/cmake/SDL2" \
      -DCMAKE_C_FLAGS="$flags" -DCMAKE_CXX_FLAGS="$flags" -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
      -DDS_LIFT_OPT=ON -DDS_LIFT_OPT_PASSES=drain,mem,so,cs,cr,noalias,vscr,vbyte,vsse,nan,tail \
      -DDS_SPU_RZ_ONLY=ON -DDS_SPU_RZ_CHECK=OFF \
      -DDS_AVX2=OFF -DDS_BOOT_HARNESS=ON -DPS3RECOMP_BUILD_TESTS=OFF \
      -DPS3RECOMP_FFMPEG_RUNTIME=OFF -DPS3RECOMP_RSX_VULKAN=ON \
      -DPS3RECOMP_DIR="$root/deps/ps3recomp" -DRECOMP_DIR="$root/port/recompiled" -DSPU_DIR="$root/port/spu" \
      > "$root/port/cmake.log" 2>&1 ||
  { tail -n 30 "$root/port/cmake.log"; fail "cmake could not configure the build (port/cmake.log)"; }
ninja -C "$build" -j "$JOBS" DemonsSoulsRecomp ||
  fail "the build failed (see above). Run this again to go on; if it was killed for memory, run: JOBS=2 bash $here/termux_build.sh"

# --- 6: hand over --------------------------------------------------------------------------------
step "Handing the game to the app"
mkdir -p "$shared/lib"
cp "$PREFIX/lib/libc++_shared.so" "$shared/lib/" || fail "could not copy to $shared/lib"
cp "$here/library_version" "$shared/lib/library_version" || fail "could not copy to $shared/lib"   # GameLibrary.java
cp "$build/libmain.so" "$shared/lib/libmain.so.part" && mv "$shared/lib/libmain.so.part" "$shared/lib/libmain.so" ||
  fail "could not copy to $shared/lib"
if [ ! -L "$root/game" ] && [ ! -f "$shared/game/PS3_GAME/USRDIR/EBOOT.elf" ]; then
  echo "note: the game files are in $root/game (not moved). The app reads $shared/game."
fi
[ -z "$heartbeat" ] || { kill "$heartbeat" 2>/dev/null; heartbeat=; }
progress done "Finished"
command -v termux-wake-unlock >/dev/null && termux-wake-unlock || true
printf '\n############################################################\n'
printf '  Finished in %s minutes.\n' "$((SECONDS / 60))"
printf '  Go back to the Demon'"'"'s Souls app and press PLAY.\n'
printf '############################################################\n'
echo "(The game files and the library are in $shared; they are made from your disc: never share them.)"
# Bring the app back by itself; Android may refuse it while Termux is in front, so the words above stay.
am start -n "${DES_APP_ID:-io.github.timboat.desrecomp.shell}/io.github.timboat.desrecomp.LauncherActivity" >/dev/null 2>&1 || true
