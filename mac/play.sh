#!/bin/sh
# Launches Demon's Souls (BLUS-30443, ps3recomp static recompilation) natively on macOS (Apple silicon):
# the arm64 build in port/build_mac, drawn by ps3recomp's Metal backend. No Wine, no D3D12: the port's
# Direct3D 12 renderer (rsx_live_draw.c) is Windows-only, so the Mac build draws through the toolkit's own
# Metal RSX backend. Same game settings as linux/play.sh / PLAY.bat otherwise.
#
# The game runs under the window launcher (DemonsSoulsRecomp_window): it owns the window on the main
# thread and the game renders into IOSurfaces it shares (ps3recomp tools/host_window).
#
# Input: a controller (DualSense, DualShock 4, Xbox) through SDL, and keyboard + mouse (the Windows
# layout: mac/input.toml, PS3_INPUT_MAP picks another file). A click in the window captures the mouse
# for the camera; Esc or Cmd releases it. PS3_INPUT_MODE=controller|keyboard|both (default both).
#
# Settings (environment):
#   DES_NAME=<name>   the character name the game's on-screen keyboard gets (default "Slayer")
#   DES_FPS=60|30|unlimited|<31-240>   the frame rate (default 60, as PLAY.bat on a desktop: the port's
#                     60 fps patch with 120 Hz vblanks and the guest clock at 200 %; 30 = the console's
#                     own rate; unlimited = as fast as the Mac runs it, a number = that cap, both set
#                     up as PLAY.bat does). The game's clock runs on the screen's refreshes and the
#                     window holds each frame for its refresh (NOTES fix 303): a rate the Mac holds
#                     that divides the screen's (60 or 120 on a 120 Hz screen) is shown evenly;
#                     unlimited is not paced
#   DES_MOVIES=0|1    the movies (MPEG-2) are decoded by FFmpeg, loaded at run time: on by default when
#                     its libavcodec is found (Homebrew's, or PS3RECOMP_FFMPEG_AVCODEC / _AVUTIL), off
#                     without it -- the opening movie never ends with no decoder. "brew install ffmpeg"
#   DES_GAME=game_remaster   run the PC Remaster mod's copy instead of game/
#   DES_BOSS_RUSH=1   boss rush mode (below); DES_BR_SOULS=2|3|5|10 multiplies the souls enemies give
#   DES_LOG=1         the runtime's per-event log lines (PS3_VERBOSE=1). Off by default: thousands of
#                     lines a second from every guest thread through one stderr lock change the game's
#                     timing (frame drops, hitches) and grew the log by ~50 MB in five minutes
#   DES_SIZE=<w>x<h>  the window's size (default 1280x720; the picture keeps its 16:9 inside it)
#   DES_RES_SCALE=1|1.5|2|3   the internal resolution, as on Windows (default 1 = 1280x720; any 1/12
#                     step from 1 to 4; below 1 is raised to 1 on the Mac). Sharper, and costs frame rate. The shadow maps stay at the
#                     game's size; PS3RECOMP_METAL_RES_SHADOWS=1 scales them too
#   DES_LOG_DIR=<dir> where last_run_out.txt / last_run_err.txt go (default logs/; the launcher's
#                     debug mode points it at the session's folder)
set -e
D=$(cd "$(dirname "$0")/.." && pwd)
cd "$D"
die() { echo "error: $*" >&2; exit 1; }

BUILD=${DES_BUILD:-$D/port/build_mac}
case "$BUILD" in /*) ;; *) BUILD="$D/$BUILD" ;; esac
BIN="$BUILD/DemonsSoulsRecomp"
WIN="$BUILD/DemonsSoulsRecomp_window"
[ -x "$BIN" ] && [ -x "$WIN" ] || die "the macOS build is not there yet ($BUILD). Build it first (docs/MACOS.md)."

# Reject malformed sizes before creating directories or rotating existing logs.
SIZE=${DES_SIZE:-1280x720}
valid_dimension() {
  case "$1" in ''|*[!0-9]*) return 1 ;; esac
  [ "$1" -gt 0 ] 2>/dev/null && [ "$1" -le 16384 ] 2>/dev/null
}
case "$SIZE" in
  *x*) valid_dimension "${SIZE%x*}" && valid_dimension "${SIZE#*x}" ||
         die "DES_SIZE=$SIZE: give positive dimensions up to 16384x16384, e.g. 1920x1080." ;;
  *) die "DES_SIZE=$SIZE: give the window size as <width>x<height>, e.g. 1920x1080." ;;
esac

DES_GAME=${DES_GAME:-game}
# DES_BOSS_RUSH=1: boss rush mode, as in PLAY.bat / linux/play.sh -- game_bossrush, made from game/ by
# tools/make_boss_rush.py (hard links: no extra disk space), its own saves in bossrush/gamedata (your normal
# saves are never used) and the run timer's files in bossrush/. DES_BR_SOULS=<n> multiplies the souls.
# DES_BOSS_RUSH_DIR moves bossrush/ (a test run).
if [ "${DES_BOSS_RUSH:-}" = 1 ]; then
  DES_GAME=game_bossrush
  export DES_BOSS_RUSH=1 DES_BOSS_RUSH_DIR="${DES_BOSS_RUSH_DIR:-$D/bossrush}"
  export PS3_GAMEDATA_ROOT="$DES_BOSS_RUSH_DIR/gamedata"
  mkdir -p "$PS3_GAMEDATA_ROOT"
  [ -x "$D/.venv/bin/python" ] || die "Boss rush needs the setup's Python (.venv): run mac/rebuild.sh venv."
  "$D/.venv/bin/python" "$D/tools/make_boss_rush.py" ||
    die "Boss rush: game_bossrush could not be made from your game files (the messages above say why)."
fi
# DES_RANDOM=items|enemies|both: the Randomiser, as in PLAY.bat (NOTES fix 167, 168; DES_RANDOM_HP=own: enemies keep their own HP) -- game_random, made from game/ by
# tools/make_random.py (hard links) with the items in the world shuffled. Each playthrough is a run,
# random/runs/<n>/: its own seed (DES_RANDOM_SEED=<text> or new for another) and saves. DES_RANDOM_RUN=<n> picks it
# (default: the last played, else 1); make_random.py leaves the number it built in random/last.txt. Not with boss rush.
case "${DES_RANDOM:-}" in items|enemies|both) ;; *) unset DES_RANDOM ;; esac
if [ -n "${DES_RANDOM:-}" ] && [ "${DES_BOSS_RUSH:-}" != 1 ]; then
  DES_GAME=game_random
  RD_PY="$D/.venv/bin/python"
  [ -x "$RD_PY" ] || RD_PY=python3
  "$RD_PY" "$D/tools/make_random.py" --mode "$DES_RANDOM" ||
    die "Randomiser: game_random could not be made from your game files (the messages above say why)."
  RD_RUN=$(tr -cd '0-9' < "$D/random/last.txt")
  [ -n "$RD_RUN" ] || die "Randomiser: random/last.txt has no run number."
  export PS3_GAMEDATA_ROOT="$D/random/runs/$RD_RUN/gamedata"
fi
# DES_COOP=host|join: seamless co-op, as in PLAY.bat / linux/play.sh (docs/COOP.md) -- game_coop, made from
# game/ by tools/make_coop.py (hard links), and saves of its own in coop/gamedata, a copy of your normal saves the
# first time. Host: this game is the server (TCP + UDP port 36100, and the game's UDP port 3658). Join:
# DES_COOP_JOIN=<the host's address>.
# Co-op is off (DES_COOP and DES_COOP_JOIN cleared, so nothing below or in the game sees them) with boss rush, and
# when DES_COOP is anything but host / join.
case "${DES_COOP:-}" in
  [Hh][Oo][Ss][Tt]|[Jj][Oo][Ii][Nn]) [ "${DES_BOSS_RUSH:-}" != 1 ] && [ -z "${DES_RANDOM:-}" ] ||
    unset DES_COOP DES_COOP_JOIN ;;
  *) unset DES_COOP DES_COOP_JOIN ;;
esac
if [ -n "${DES_COOP:-}" ]; then
  case "$DES_COOP" in [Hh][Oo][Ss][Tt]) PSNR_SERVER=127.0.0.1 ;;
    *) [ -n "${DES_COOP_JOIN:-}" ] || die "Co-op: Join needs the host's address (the launcher's Co-op box)."
       PSNR_SERVER="$DES_COOP_JOIN" ;; esac
  [ -x "$D/.venv/bin/python" ] || die "Co-op needs the setup's Python (.venv): run mac/rebuild.sh venv."
  "$D/.venv/bin/python" "$D/tools/make_coop.py" ||
    die "Co-op: game_coop could not be made from your game files (the messages above say why)."
  DES_GAME=game_coop
  # The first time: a copy of the normal saves, made in coop/gamedata.tmp and renamed when it is complete, so a
  # copy cut short (full disk) is never taken for the co-op saves. No normal saves yet: the game makes the folder
  # (cellSaveData / sceNpTrophy create PS3_GAMEDATA_ROOT and its subfolders when they first need them).
  if [ ! -d "$D/coop/gamedata" ] && [ -d "$D/gamedata" ]; then
    if ! { rm -rf "$D/coop/gamedata.tmp" && mkdir -p "$D/coop" && cp -RH "$D/gamedata" "$D/coop/gamedata.tmp" &&
           mv "$D/coop/gamedata.tmp" "$D/coop/gamedata"; }; then
      rm -rf "$D/coop/gamedata.tmp"
      die "Co-op: your saves could not be copied to coop/gamedata (is the disk full?). Your normal saves are untouched."
    fi
  fi
  export PS3_GAMEDATA_ROOT="$D/coop/gamedata" PS3_NET_ONLINE=1 DES_COOP_AUTO=1 PSNR_SERVER
  export PS3_NP_ONLINE_ID="${DES_NAME:-${USER:-Player}}"
  # the server connection is retried in the background: the guest may start before the host
  export PSNR_RECONNECT=1
  unset DES_COOP_MAILBOX
fi
# Mods (mods/README.txt), as in PLAY.bat: mod archives (.zip / .7z / .rar from Nexus Mods) put in mods/ are played
# through game_mods, which tools/make_mods.py builds from game/ (hard links) and the archives -- again only after a
# change in mods/. game/ is never changed. Only with the normal game; DES_MODS=0 plays without them. make_mods.py
# exits 3 when mods/ has no archives.
if [ "${DES_MODS:-}" != 0 ] && [ "$DES_GAME" = game ] && [ -d "$D/mods" ]; then
  MO_PY="$D/.venv/bin/python"
  [ -x "$MO_PY" ] || MO_PY=python3
  # (set -e is on: without the || a "no archives" exit 3 ended this script before the game started, NOTES fix 218)
  MO_RC=0
  "$MO_PY" "$D/tools/make_mods.py" || MO_RC=$?
  case $MO_RC in
    0) DES_GAME=game_mods ;;
    3) ;;
    *) echo "Mods: game_mods could not be made (the messages above say why). Playing without mods this time." >&2 ;;
  esac
fi
EBOOT="$D/$DES_GAME/PS3_GAME/USRDIR/EBOOT.elf"
[ -f "$EBOOT" ] || die "no $DES_GAME/PS3_GAME/USRDIR/EBOOT.elf. Run the setup steps first (docs/MACOS.md)."

export PS3_TITLE="Demon's Souls (ps3recomp)"
[ "$DES_GAME" = game_remaster ] && PS3_TITLE="Demon's Souls (ps3recomp) - PC Remaster mod"
[ "${DES_BOSS_RUSH:-}" = 1 ] && PS3_TITLE="Demon's Souls (ps3recomp) - Boss rush"
[ "$DES_GAME" = game_random ] && PS3_TITLE="Demon's Souls (ps3recomp) - Randomiser"
[ "$DES_GAME" = game_coop ] && PS3_TITLE="Demon's Souls (ps3recomp) - Co-op"
[ "$DES_GAME" = game_mods ] && PS3_TITLE="Demon's Souls (ps3recomp) - with mods"
LOGS=${DES_LOG_DIR:-$D/logs}
# (a test run moves these, and PS3_GAMEDATA_ROOT for the saves, into its own folder)
export PS3_HDD0_ROOT="${PS3_HDD0_ROOT:-$D/hdd0}" PS3_HDD1_ROOT="${PS3_HDD1_ROOT:-$D/hdd1}" PS3_DEV_FLASH="${PS3_DEV_FLASH:-$D/no_flash}"
# The game copies files it has read from the disc into its HDD1 cache and trusts them on the next run. That
# cache goes before every run, as in PLAY.bat / linux/play.sh: a killed run leaves truncated files there, and
# a copy from another version of the game's files (boss rush, the Remaster mod, an update that changed shops
# or texts) would be used instead of the files themselves.
rm -rf "${PS3_HDD1_ROOT:?}/cache"
mkdir -p "$PS3_HDD0_ROOT" "$PS3_HDD1_ROOT" "$PS3_DEV_FLASH" "$LOGS"
export GCM_NO_TITLE_RECYCLE=1 PS3_NP_STRICT_OFFLINE=1 SPU_INTERP_UNLIFTED=1 SPURS_JC_EVENTS=0
[ "$DES_GAME" = game_coop ] && unset PS3_NP_STRICT_OFFLINE   # co-op is online
# The SPU command dispatcher sleeps while its queue is empty (NOTES fix 145; off by default outside
# Windows because it was only measured there). On an M2 Pro: the same 60 fps with about half a core
# less (NOTES fix 301). SPU_DISPQ_WAIT=0 is the old spin.
export SPU_DISPQ_WAIT="${SPU_DISPQ_WAIT:-1}"
# The dispatcher takes the rest of a fetched queue line without reserving it again (NOTES fix 150, the default
# since fix 372). DES_DISPQ_BATCH=0 is the old loop, 3 checks every entry and says so in the log.
export DES_DISPQ_BATCH="${DES_DISPQ_BATCH:-1}"
# cellSpursJoinTaskset waits for a shut-down taskset's jobs. Windows / Linux give up after 3 s (NOTES fix 159); the Mac
# keeps fix 305's wait without a limit, which is what was tested here. PS3RECOMP_JOIN_WAIT_MS=3000 gives the Mac the limit.
export PS3RECOMP_JOIN_WAIT_MS="${PS3RECOMP_JOIN_WAIT_MS:-0}"
export PS3_INPUT_MAP="${PS3_INPUT_MAP:-$D/mac/input.toml}"
# Translated shaders (HLSL -> SPIR-V -> MSL) kept on disk, as deadpool-recomp's run.sh does: a new
# material hitches the game the first time it is ever seen, not once per run. macOS keeps the compiled
# Metal side in its own shader cache.
export PS3RECOMP_MSL_CACHE="${PS3RECOMP_MSL_CACHE:-$D/cache/msl}"
mkdir -p "$PS3RECOMP_MSL_CACHE"
export PAD_KEYMAP=souls OSK_TEXT="${DES_NAME:-Slayer}" PAD_SCRIPT="${PAD_SCRIPT:-}" PS3_PRIO_START=1
if [ -z "${PS3RECOMP_FFMPEG_AVCODEC:-}" ]; then
  for P in /opt/homebrew/lib /usr/local/lib; do
    C=$(ls "$P"/libavcodec.[0-9]*.dylib 2>/dev/null | grep -E 'libavcodec\.[0-9]+\.dylib$' | head -n 1)
    U=$(ls "$P"/libavutil.[0-9]*.dylib 2>/dev/null | grep -E 'libavutil\.[0-9]+\.dylib$' | head -n 1)
    if [ -n "$C" ] && [ -n "$U" ]; then
      export PS3RECOMP_FFMPEG_AVCODEC="$C" PS3RECOMP_FFMPEG_AVUTIL="$U"; break
    fi
  done
fi
if [ -z "${DES_MOVIES:-}" ]; then
  if [ -n "${PS3RECOMP_FFMPEG_AVCODEC:-}" ]; then DES_MOVIES=1; else DES_MOVIES=0
    echo "No FFmpeg found (brew install ffmpeg): the movies are skipped."; fi
fi
if [ "$DES_MOVIES" = 1 ]; then unset PS3_NO_SAIL; else export PS3_NO_SAIL=1; fi
export DES_FPS_ASKED="${DES_FPS:-auto}"   # the choice itself, for the game's Settings menu (NOTES 497)
case "${DES_FPS:-60}" in
  60) export DES_60FPS=1 PS3_VBLANK_HZ=120 PS3_CLOCK_SCALE=200 ;;
  30) unset DES_60FPS PS3_VBLANK_HZ PS3_CLOCK_SCALE ;;
  unlimited) export DES_60FPS=1 PS3_VBLANK_HZ=480 PS3_CLOCK_SCALE=200 DES_MAX_FPS=240 ;;
  *)  # a whole number 31-240, as PLAY.bat's :custom_fps (DES_MAX_FPS lets the game's step go below 1/60 s)
      case "$DES_FPS" in ''|*[!0-9]*) die "DES_FPS=$DES_FPS: use 30, 60, unlimited, or a whole number from 31 to 240." ;; esac
      [ "$DES_FPS" -ge 31 ] && [ "$DES_FPS" -le 240 ] || die "DES_FPS=$DES_FPS: use 30, 60, unlimited, or a whole number from 31 to 240."
      CS=$(( (DES_FPS * 100 + 15) / 30 )); [ $CS -gt 200 ] && CS=200
      export DES_60FPS=1 PS3_VBLANK_HZ=$(( DES_FPS * 2 )) PS3_CLOCK_SCALE=$CS
      [ "$DES_FPS" -gt 60 ] && export DES_MAX_FPS="$DES_FPS" ;;
esac
if [ "${DES_LOG:-0}" = 1 ]; then export PS3_VERBOSE=1; else export PS3_VERBOSE="${PS3_VERBOSE:-0}"; fi

for f in out err; do
  [ -f "$LOGS/last_run_$f.txt" ] && mv -f "$LOGS/last_run_$f.txt" "$LOGS/last_run_${f}_prev.txt"
done
# Full screen from the game's Settings menu (NOTES 497): the window is there before the game, so its line in
# menu_settings.ini (PS3_WINDOW_MODE=<new>;<the launcher's then>[;direct]) is applied here, while the launcher's choice is
# still that one. The window gets the new value, the game the launcher's: the game judges the same line itself.
set -- "$BIN" "$EBOOT"
MENU_INI=${DES_MENU_FILE:-$(dirname "$PS3_HDD0_ROOT")/menu_settings.ini}
if [ "${DES_SETTINGS_MENU:-1}" != 0 ] && [ -f "$MENU_INI" ]; then
  MODE_WAS=${PS3_WINDOW_MODE:-} MODE_NOW=
  case "$MODE_WAS" in fullscreen|borderless) MODE_FULL=fullscreen ;; *) MODE_FULL= ;; esac
  case "$(tr -d '\r' < "$MENU_INI" | sed -n -e 's/;direct$//' -e 's/^PS3_WINDOW_MODE=//p' | tail -n 1)|$MODE_FULL" in
    'fullscreen;|') MODE_NOW=fullscreen ;;
    ';fullscreen|fullscreen') MODE_NOW=windowed ;;
  esac
  if [ -n "$MODE_NOW" ]; then
    if [ -n "$MODE_WAS" ]; then set -- /usr/bin/env "PS3_WINDOW_MODE=$MODE_WAS" "$@"
    else set -- /usr/bin/env -u PS3_WINDOW_MODE "$@"; fi
    export PS3_WINDOW_MODE="$MODE_NOW"
  fi
fi
echo "Demon's Souls: game log in $LOGS/last_run_err.txt"
set +e
"$WIN" --title "$PS3_TITLE" --size "$SIZE" -- "$@" \
  > "$LOGS/last_run_out.txt" 2> "$LOGS/last_run_err.txt"
CODE=$?
[ $CODE -eq 0 ] || echo "Demon's Souls exited with code $CODE. The logs are in $LOGS/last_run_*.txt."
exit $CODE
