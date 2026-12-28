#!/bin/sh
# Launches Demon's Souls (BLUS-30443, ps3recomp static recompilation) on Linux / Steam Deck: the
# Windows build linux/setup.sh (or the AppImage) made, run through Proton, whose vkd3d-proton turns the
# port's Direct3D 12 renderer into Vulkan. Same settings as PLAY.bat (read that for what each one does);
# this file only adds what Linux needs. docs/LINUX.md has the details and the list of open questions.
#
# Which Proton (DS_RUNNER picks one by hand: umu, proton or wine):
#   umu   -- umu-launcher (open source, runs Proton outside Steam and downloads UMU-Proton itself on the
#            first run). Used when "umu-run" is installed, or downloaded here on the first run.
#   proton -- PROTON=/path/to/a Proton folder (from Steam's steamapps/common, or GE-Proton).
#   wine  -- WINE=wine (needs a Wine with vkd3d-proton installed in the prefix; for testing).
# The Wine prefix (the game's own fake C: drive, with nothing of yours in it) is wineprefix/ here.
#
# Options: --ms-d3dcompiler  installs Microsoft's shader compiler (d3dcompiler_47.dll, downloaded from
#                            Microsoft by winetricks) into that prefix, for when Wine's own one fails on
#                            the game's shaders (black or missing geometry, "D3DCompile" errors in the log)
# Environment: DES_FPS=30|50|60|unlimited|31-240 (a Steam Deck defaults to 30), DES_MOVIES=0, DES_NAME,
#              DES_GAME, DES_BOSS_RUSH=1, DES_COOP=host|join + DES_COOP_JOIN, DES_RECORD=0, DES_GOD=1, DES_EASY=1,
#              DES_OMNIROLL=1, DES_MANA_REGEN=1 -- all as in PLAY.bat.
#              DES_FULLSCREEN=0|1 (a Steam Deck defaults to 1: borderless full screen).
set -u
D=$(cd "$(dirname "$0")/.." && pwd)
cd "$D"
PY=${DS_PYTHON:-python3}
UMU_VERSION=1.4.4

die() { echo "$*"; exit 1; }
# a Linux path as the Windows program sees it (Wine maps / to drive Z:)
winpath() { printf 'Z:%s' "$1" | sed 's|/|\\|g'; }

EXE="${DS_EXE:-$D/port/build_opt/DemonsSoulsRecomp.exe}"   # DS_EXE=<path>: run another build (A/B tests)
[ -f "$EXE" ] || die "DemonsSoulsRecomp.exe is not built yet. Run linux/setup.sh (or the AppImage) first."
if [ -z "${DS_EXE:-}" ] && [ -d "$D/port/build_opt/built" ]; then   # as PLAY.bat's :stale; setup/build.py writes built/
  for p in "$D"/port/build_opt/built/*.patch; do
    if [ -f "$p" ] && ! cmp -s "$p" "$D/patches/${p##*/}"; then
      echo "This update is not built yet: you are playing the version from before it. To build it, start the AppImage"
      echo "without \"play\" (or run linux/setup.sh)."
      break
    fi
  done
fi

# --- which Proton ------------------------------------------------------------------------------
PFX="${DS_PREFIX:-$D/wineprefix}"   # DS_PREFIX=<dir>: another Wine prefix (e.g. to try a different Proton)
mkdir -p "$PFX" "$D/logs"
find_umu() {
  command -v umu-run 2>/dev/null && return 0
  [ -f "$D/deps/umu/umu/umu-run" ] && { echo "$D/deps/umu/umu/umu-run"; return 0; }
  return 1
}
get_umu() {
  echo "To run the Windows build this uses Proton through umu-launcher (open source, GPL-3; it downloads"
  echo "UMU-Proton, about 400 MB, on its first run). Nothing of it is part of this kit."
  printf "Download umu-launcher %s from its GitHub releases now? [Y/n] " "$UMU_VERSION"
  read -r a || a=n
  case "$a" in [nN]*) return 1;; esac
  mkdir -p "$D/deps/umu"
  url="https://github.com/Open-Wine-Components/umu-launcher/releases/download/$UMU_VERSION/umu-launcher-$UMU_VERSION-zipapp.tar"
  "$PY" - "$url" "$D/deps/umu/umu.tar" <<'EOF' || return 1
import sys, urllib.request
with urllib.request.urlopen(sys.argv[1], timeout=120) as r, open(sys.argv[2], 'wb') as f:
    f.write(r.read())
EOF
  tar -xf "$D/deps/umu/umu.tar" -C "$D/deps/umu" && rm -f "$D/deps/umu/umu.tar"
  [ -f "$D/deps/umu/umu/umu-run" ]
}
RUNNER=${DS_RUNNER:-}
if [ -z "$RUNNER" ]; then
  if [ -n "${PROTON:-}" ]; then RUNNER=proton
  elif find_umu >/dev/null; then RUNNER=umu
  elif get_umu; then RUNNER=umu
  else die "No Proton to run the game with: install umu-launcher, or set PROTON=/path/to/Proton (docs/LINUX.md)."
  fi
fi
# run_win <exe> <args...>: one Windows program in the game's prefix
run_win() {
  case "$RUNNER" in
    umu)
      UMU=$(find_umu) || die "umu-run not found"
      # PROTONPATH (a Proton folder, or "GE-Proton") picks another Proton; the default is UMU-Proton
      WINEPREFIX="$PFX" GAMEID="${GAMEID:-umu-default}" "$PY" "$UMU" "$@" ;;
    proton)
      [ -x "${PROTON:-}/proton" ] || die "PROTON=$PROTON has no proton script"
      STEAM_COMPAT_DATA_PATH="$PFX" STEAM_COMPAT_CLIENT_INSTALL_PATH="${STEAM_COMPAT_CLIENT_INSTALL_PATH:-$HOME/.steam/steam}" \
        "$PROTON/proton" run "$@" ;;
    wine)
      WINEPREFIX="$PFX" "${WINE:-wine}" "$@" ;;
    *) die "DS_RUNNER=$RUNNER: use umu, proton or wine" ;;
  esac
}

# The first start downloads Proton (umu) and makes the prefix; do that here, where you can see it,
# rather than with the game's output going to the log files.
if [ "$RUNNER" = umu ] && [ ! -f "$PFX/.ds_ready" ]; then
  echo "Setting up Proton and the Wine prefix (first start only; downloads UMU-Proton)..."
  run_win "" && touch "$PFX/.ds_ready"
fi

if [ "${1:-}" = "--ms-d3dcompiler" ]; then
  echo "Installing Microsoft's d3dcompiler_47 into $PFX (winetricks downloads it from Microsoft)..."
  case "$RUNNER" in
    umu) run_win winetricks d3dcompiler_47 ;;
    *) WINEPREFIX="$PFX" winetricks d3dcompiler_47 ;;
  esac
  exit $?
fi

# --- the PLAY.bat settings ---------------------------------------------------------------------
export PS3_TITLE="Demon's Souls (ps3recomp)"
DES_GAME=${DES_GAME:-game}
[ "$DES_GAME" = game_remaster ] && PS3_TITLE="Demon's Souls (ps3recomp) - PC Remaster mod"
# DES_BOSS_RUSH=1: boss rush mode, as in PLAY.bat -- game_bossrush, made from game/ by tools/make_boss_rush.py
# (hard links), its own saves in bossrush/gamedata and the run timer's files in bossrush/.
if [ "${DES_BOSS_RUSH:-}" = 1 ]; then
  DES_GAME=game_bossrush
  PS3_TITLE="Demon's Souls (ps3recomp) - Boss rush"
  mkdir -p "$D/bossrush/gamedata"
  export DES_BOSS_RUSH=1 PS3_GAMEDATA_ROOT="$(winpath "$D/bossrush/gamedata")" DES_BOSS_RUSH_DIR="$(winpath "$D/bossrush")"
  BR_PY="$D/.venv/bin/python"
  [ -x "$BR_PY" ] || BR_PY=$PY
  "$BR_PY" "$D/tools/make_boss_rush.py" ||
    die "Boss rush: game_bossrush could not be made from your game files (the messages above say why)."
fi
# DES_RANDOM=items|enemies|both: the Randomiser, as in PLAY.bat (NOTES fix 167, 168; DES_RANDOM_HP=own: enemies keep their own HP) -- game_random, made from game/ by
# tools/make_random.py (hard links) with the items in the world shuffled. Each playthrough is a run,
# random/runs/<n>/: its own seed (DES_RANDOM_SEED=<text> or new for another) and saves. DES_RANDOM_RUN=<n> picks it
# (default: the last played, else 1); make_random.py leaves the number it built in random/last.txt. Not with boss rush.
case "${DES_RANDOM:-}" in items|enemies|both) ;; *) unset DES_RANDOM ;; esac
if [ -n "${DES_RANDOM:-}" ] && [ "${DES_BOSS_RUSH:-}" != 1 ]; then
  DES_GAME=game_random
  PS3_TITLE="Demon's Souls (ps3recomp) - Randomiser"
  RD_PY="$D/.venv/bin/python"
  [ -x "$RD_PY" ] || RD_PY=$PY
  "$RD_PY" "$D/tools/make_random.py" --mode "$DES_RANDOM" ||
    die "Randomiser: game_random could not be made from your game files (the messages above say why)."
  RD_RUN=$(tr -cd '0-9' < "$D/random/last.txt")
  [ -n "$RD_RUN" ] || die "Randomiser: random/last.txt has no run number."
  export PS3_GAMEDATA_ROOT="$(winpath "$D/random/runs/$RD_RUN/gamedata")"
fi
# DES_COOP=host|join: seamless co-op, as in PLAY.bat / mac/play.sh (docs/COOP.md) -- game_coop, made from game/ by
# tools/make_coop.py (hard links), and saves of its own in coop/gamedata, a copy of your normal saves the first time,
# so a session never touches them. Host: this game is the server (TCP + UDP port 36100, and the game's UDP port
# 3658). Join: DES_COOP_JOIN=<the host's address>. Ignored with DES_BOSS_RUSH=1: the two modes do not mix.
# Co-op is off (DES_COOP and DES_COOP_JOIN cleared, so nothing below or in the game sees them) with boss rush, and
# when DES_COOP is anything but host / join.
case "${DES_COOP:-}" in
  [Hh][Oo][Ss][Tt]|[Jj][Oo][Ii][Nn]) [ "${DES_BOSS_RUSH:-}" != 1 ] && [ -z "${DES_RANDOM:-}" ] ||
    unset DES_COOP DES_COOP_JOIN ;;
  *) unset DES_COOP DES_COOP_JOIN ;;
esac
if [ -n "${DES_COOP:-}" ]; then
  case "$DES_COOP" in [Hh][Oo][Ss][Tt]) PSNR_SERVER=127.0.0.1 ;;
    *) [ -n "${DES_COOP_JOIN:-}" ] || die "Co-op: DES_COOP=join needs DES_COOP_JOIN=<host address>, e.g. DES_COOP=join DES_COOP_JOIN=192.168.1.20 sh linux/play.sh"
       PSNR_SERVER="$DES_COOP_JOIN" ;; esac
  CO_PY="$D/.venv/bin/python"
  [ -x "$CO_PY" ] || CO_PY=$PY
  "$CO_PY" "$D/tools/make_coop.py" ||
    die "Co-op: game_coop could not be made from your game files (the messages above say why)."
  DES_GAME=game_coop
  PS3_TITLE="Demon's Souls (ps3recomp) - Co-op"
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
  # PSNR_SERVER is an address, not a path: it goes to the Windows program as it is
  export PS3_GAMEDATA_ROOT="$(winpath "$D/coop/gamedata")" PS3_NET_ONLINE=1 DES_COOP_AUTO=1 PSNR_SERVER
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
  [ -x "$MO_PY" ] || MO_PY=$PY
  "$MO_PY" "$D/tools/make_mods.py"
  case $? in
    0) DES_GAME=game_mods; PS3_TITLE="Demon's Souls (ps3recomp) - with mods" ;;
    3) ;;
    *) echo "Mods: game_mods could not be made (the messages above say why). Playing without mods this time." >&2 ;;
  esac
fi
[ "$DES_GAME" != game_remaster ] || [ -f "$D/$DES_GAME/PS3_GAME/USRDIR/EBOOT.elf" ] ||
  die "The PC Remaster mod is not installed in this folder yet (README.md, Mods)."
[ -f "$D/$DES_GAME/PS3_GAME/USRDIR/EBOOT.elf" ] || die "No $DES_GAME/PS3_GAME/USRDIR/EBOOT.elf. Run linux/setup.sh first."
export PS3_HDD0_ROOT="$(winpath "$D/hdd0")"
export PS3_HDD1_ROOT="$(winpath "$D/hdd1")"
export RSX_LIVE_DRAW=1 GCM_NO_TITLE_RECYCLE=1 PS3_NP_STRICT_OFFLINE=1 SPU_INTERP_UNLIFTED=1 SPURS_JC_EVENTS=0
[ "$DES_GAME" = game_coop ] && unset PS3_NP_STRICT_OFFLINE   # co-op is online
export PS3_DEV_FLASH="$(winpath "$D/no_flash")"
if [ "${DES_MOVIES:-}" = 0 ]; then export PS3_NO_SAIL=1; else unset PS3_NO_SAIL; fi
export PAD_KEYMAP=souls OSK_TEXT="${DES_NAME:-}" PAD_SCRIPT="${PAD_SCRIPT:-}" PS3_PRIO_START=1 LD_PRESENT_PACE=0.85
# DES_POWER_SAVE=1 (GitHub issue #59): the SPU command dispatcher sleeps whenever its queue is empty instead of
# keeping a core busy (it is adaptive by default). As in PLAY.bat; SPU_DISPQ_WAIT set by hand wins.
[ "${DES_POWER_SAVE:-}" = 1 ] && export SPU_DISPQ_WAIT="${SPU_DISPQ_WAIT:-1}"
# The dispatcher takes the rest of a fetched queue line without reserving it again (NOTES fix 150, 372). 0 = the old loop.
export DES_DISPQ_BATCH="${DES_DISPQ_BATCH:-1}"
if [ -f "$D/port/build_opt/no_avx2.txt" ]; then unset PS3_REQUIRE_AVX2; else export PS3_REQUIRE_AVX2=1; fi
export LD_F12_CAPTURE="$(winpath "$D/captures")"

# A Steam Deck (LCD "Jupiter", OLED "Galileo"): 4 Zen 2 cores hold 30 fps, not 60.
DECK=
case "$(cat /sys/class/dmi/id/board_vendor 2>/dev/null)/$(cat /sys/class/dmi/id/product_name 2>/dev/null)" in
  Valve/Jupiter|Valve/Galileo) DECK=1 ;;
esac
# An idle SPU dispatcher polls its event channel while HighGraphics writes the queue line it polls;
# a longer pause per empty poll gives that line back. Deck, uncapped: 16 (the default) 31-33 fps with
# ~200 frames over 50 ms a minute, 128: 34 fps with ~100 (2 runs each).
[ -n "$DECK" ] && export SPU_IDLE_PAUSE="${SPU_IDLE_PAUSE:-128}"
# ...and an SPU that has polled with no work for 200 polls in a row sleeps 50 us per poll (Wine sleeps
# that precisely). Deck, uncapped: 40-75 frames over 50 ms per run against 79-237, 5-15% less CPU.
[ -n "$DECK" ] && export SPU_IDLE_SLEEP_US="${SPU_IDLE_SLEEP_US:-50}"
# Steam Deck: start in borderless full screen (F11 or Alt+Enter toggles it; DES_FULLSCREEN=0 = windowed).
[ -n "$DECK" ] && export DES_FULLSCREEN="${DES_FULLSCREEN:-1}"
# Steam Deck: the 15 W the CPU and GPU share goes to the CPU here, and the GPU's automatic clock then sits
# at 200 MHz while it is ~90% busy. Pinned at 800 MHz the GPU has room and the CPU keeps nearly all its
# clock (Boletaria, uncapped: 32.9 -> 34.5 fps; the native Vulkan build 28.5 -> 35.8; 500 MHz is far
# slower, 1100 and 1600 no faster). DES_GPU_CLOCK=<MHz> pins it for the session the way Steam's "Manual
# GPU clock" does, through SteamOS's own helper, and puts it back to automatic when the game exits;
# DES_GPU_CLOCK=auto leaves it alone. Nothing is changed when a manual clock is already set (Steam's).
GPU_DEV=/sys/class/drm/card0/device GPU_PRIV=/usr/bin/steamos-polkit-helpers/steamos-priv-write
gpu_clock_restore() { "$GPU_PRIV" "$GPU_DEV/power_dpm_force_performance_level" auto >/dev/null 2>&1; }
if [ -n "$DECK" ] && [ "${DES_GPU_CLOCK:-800}" != auto ] && [ -x "$GPU_PRIV" ] &&
   [ -f "$GPU_DEV/pp_od_clk_voltage" ] && [ "$(cat "$GPU_DEV/power_dpm_force_performance_level" 2>/dev/null)" = auto ]; then
  GC=${DES_GPU_CLOCK:-800}
  case "$GC" in *[!0-9]*|'') die "DES_GPU_CLOCK=$GC: use a clock in MHz (200-1600) or auto." ;; esac
  if "$GPU_PRIV" "$GPU_DEV/power_dpm_force_performance_level" manual >/dev/null 2>&1 &&
     "$GPU_PRIV" "$GPU_DEV/pp_od_clk_voltage" "s 0 $GC" >/dev/null 2>&1 &&
     "$GPU_PRIV" "$GPU_DEV/pp_od_clk_voltage" "s 1 $GC" >/dev/null 2>&1 &&
     "$GPU_PRIV" "$GPU_DEV/pp_od_clk_voltage" c >/dev/null 2>&1; then
    trap gpu_clock_restore EXIT
    trap 'exit 130' INT TERM HUP
    echo "GPU clock pinned at $GC MHz for this session (DES_GPU_CLOCK=auto turns this off)."
  else
    gpu_clock_restore
  fi
fi
# Refresh rate of the active display (xrandr marks it with *); 60 when it cannot tell (gamescope).
REFRESH=$(xrandr --current 2>/dev/null | sed -n 's/.* \([0-9][0-9]*\)\.[0-9]*\*.*/\1/p' | head -n 1)
REFRESH=${REFRESH:-60}
# Auto, as PLAY.bat: 30 on a Steam Deck; 60 with DES_VRR=1 (G-Sync / FreeSync) or when the refresh (or the next
# whole Hz) is a multiple of 60; 50 on ~100 Hz; else the highest rate 45-75 the refresh is a whole multiple of
# (144 -> 72, 165 -> 55, 75 -> 75), every frame then shown the same number of refreshes; 60 when there is none.
auto_fps() {
  [ -n "$DECK" ] && { echo 30; return; }
  [ "${DES_VRR:-}" = 1 ] && { echo 60; return; }
  if [ $((REFRESH % 60)) -eq 0 ] || [ $(((REFRESH + 1) % 60)) -eq 0 ]; then echo 60; return; fi
  if [ "$REFRESH" -ge 95 ] && [ "$REFRESH" -le 105 ]; then echo 50; return; fi
  for R in "$REFRESH" $((REFRESH + 1)); do
    best=0
    for K in 1 2 3 4 5; do
      N=$((R / K))
      if [ $((R % K)) -eq 0 ] && [ "$N" -ge 45 ] && [ "$N" -le 75 ] && [ "$N" -gt "$best" ]; then best=$N; fi
    done
    [ "$best" -gt 0 ] && { echo "$best"; return; }
  done
  echo 60
}
# For the game's Settings menu (NOTES 497), as PLAY.bat: the choice itself, the screen's refresh rate and the rate played;
# DES_FPS_AUTO is what auto means here (a Steam Deck's 30 is not in the game's own rule).
export DES_FPS_ASKED="${DES_FPS:-auto}" DES_REFRESH="$REFRESH" DES_FPS_AUTO="$(auto_fps)"
export DES_FPS="${DES_FPS:-$DES_FPS_AUTO}"
FPS_NOTE=
case "$DES_FPS" in
  30) ;;
  60) export DES_60FPS=1 PS3_VBLANK_HZ=120 PS3_CLOCK_SCALE=200 ;;
  50) export DES_60FPS=1 PS3_VBLANK_HZ=100 PS3_CLOCK_SCALE=167 LD_PRESENT_INTERVAL=2 LD_PRESENT_PACE=0 ;;
  unlimited) export DES_60FPS=1 PS3_VBLANK_HZ=480 PS3_CLOCK_SCALE=200 DES_MAX_FPS=240 LD_PRESENT_INTERVAL=0 LD_PRESENT_PACE=0 ;;
  *)
    case "$DES_FPS" in *[!0-9]*|'') N=0 ;; *) N=$DES_FPS ;; esac
    if [ "$N" -lt 31 ] || [ "$N" -gt 240 ]; then
      die "DES_FPS=$DES_FPS is not a frame rate this port can run: use 30, 50, 60, unlimited, or 31-240."
    fi
    S=$(( (N * 100 + 15) / 30 )); [ "$S" -gt 200 ] && S=200
    export DES_60FPS=1 PS3_VBLANK_HZ=$((N * 2)) PS3_CLOCK_SCALE=$S LD_PRESENT_PACE=0 LD_PRESENT_INTERVAL=0
    [ "$N" -gt 60 ] && export DES_MAX_FPS=$N
    FPS_NOTE=" (vsync off: $REFRESH Hz is not a multiple of $N)"
    for R in "$REFRESH" $((REFRESH + 1)); do
      if [ $((R % N)) -eq 0 ]; then
        export LD_PRESENT_INTERVAL=$((R / N))
        FPS_NOTE=" (vsync on: every frame shown $((R / N)) of your monitor's $REFRESH Hz refreshes)"
      fi
    done ;;
esac
# DES_VRR=1 (G-Sync / FreeSync screen): vsync-off presents may tear, so a variable-refresh monitor shows every
# frame when it is ready; 60 fps then runs vsync off too. Not for other screens: without VRR it tears.
if [ "${DES_VRR:-}" = 1 ]; then
  export LD_ALLOW_TEARING=1
  [ "$DES_FPS" = 60 ] && export LD_PRESENT_INTERVAL=0
  FPS_NOTE="$FPS_NOTE (G-Sync / FreeSync)"
fi
echo "Running at $DES_FPS fps$FPS_NOTE."

# Frame-timing recording, as in PLAY.bat: F8 in the game marks a stutter; perf/<date_time>/perf.txt.
if [ "${DES_RECORD:-}" != 0 ]; then
  PD="$D/perf/$(date +%Y-%m-%d_%H-%M-%S)"
  mkdir -p "$PD"
  ls -1d "$D"/perf/*/ 2>/dev/null | sort -r | tail -n +11 | while read -r old; do rm -rf "$old"; done
  export DES_PERF=1 LD_PRESENT_LOG="$(winpath "$PD/perf.txt")" LD_PRESENT_LOG_FROM=0 LD_PRESENT_LOG_SECS=0
  # stack sampling (RtlVirtualUnwind on suspended threads) crashes under Wine/Proton: off by default here
  export DES_PERF_STACKS="${DES_PERF_STACKS:-0}" DES_PERF_STACK_THREADS="${DES_PERF_STACK_THREADS:-HighGraphics}"
  echo "Recording frame timing: press F8 in the game right after any stutter you see."
fi

# A killed run can leave truncated files in the HDD1 cache that the next run trusts.
rm -rf "$D/hdd1/cache"
for f in out err; do
  [ -f "$D/logs/last_run_$f.txt" ] && mv -f "$D/logs/last_run_$f.txt" "$D/logs/last_run_${f}_prev.txt"
done
echo "Starting Demon's Souls through $RUNNER (the logos and loading take about a minute)..."
EBOOT="$D/$DES_GAME/PS3_GAME/USRDIR/EBOOT.elf"
OUT="$D/logs/last_run_out.txt" ERR="$D/logs/last_run_err.txt"
# Under Proton the game gets a console window of its own, and its log (hundreds of thousands of lines
# a session) goes there instead of to the files: unreadable, and slow to draw. So a batch file starts
# it and redirects its output on the Windows side, as PLAY.bat does; Proton's own output goes to
# logs/last_run_proton.txt. DS_RUN_DIRECT=1 starts the exe directly instead (log in that window).
# Batch files read paths in the OEM code page, so a non-ASCII folder also starts it directly.
batq() { printf '"%s"' "$(winpath "$1" | sed 's/%/%%/g')"; }   # in a .bat, "..." is literal except %
if [ "${DS_RUN_DIRECT:-}" != 1 ] && ! printf '%s' "$D" | LC_ALL=C grep -q '[^ -~]'; then
  BAT="$D/logs/run_game.bat"
  printf '@%s %s > %s 2> %s\r\n@exit /b %%ERRORLEVEL%%\r\n' \
    "$(batq "$EXE")" "$(batq "$EBOOT")" "$(batq "$OUT")" "$(batq "$ERR")" > "$BAT"
  CMD=cmd
  [ -f "$PFX/drive_c/windows/system32/cmd.exe" ] && CMD="$PFX/drive_c/windows/system32/cmd.exe"
  [ -f "$PFX/pfx/drive_c/windows/system32/cmd.exe" ] && CMD="$PFX/pfx/drive_c/windows/system32/cmd.exe"
  echo "Game log: logs/last_run_err.txt (an empty console window opens with the game; leave it open)."
  run_win "$CMD" /c "$(winpath "$BAT")" > "$D/logs/last_run_proton.txt" 2>&1
else
  run_win "$EXE" "$(winpath "$EBOOT")" > "$OUT" 2> "$ERR"
fi
CODE=$?
if [ "$CODE" != 0 ]; then
  echo
  echo "Demon's Souls exited with code $CODE. The logs are in logs/last_run_*.txt."
  echo "Please report what happened on GitHub (docs/LINUX.md says what helps)."
fi
exit "$CODE"
