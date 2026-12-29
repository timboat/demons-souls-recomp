#!/bin/bash
# Launches Demon's Souls (BLUS-30443, ps3recomp static recompilation) natively on Linux: the x86-64 build in
# port/build_linux (linux/native/build.sh), drawn by ps3recomp's Vulkan backend. No Wine, no Proton, no
# D3D12. Same game settings as linux/play.sh / PLAY.bat otherwise. On SteamOS the build lives in a distrobox
# container (port/build_linux/.distrobox names it) and the game runs inside it.
#
# Input: a controller (DualSense, DualShock 4, Xbox, the Steam Deck's own) through SDL; keyboard + mouse
# (PAD_KEYMAP=souls, the Windows layout) in the game's window.
#
# Settings (environment):
#   DES_NAME=<name>      the character name the game's on-screen keyboard gets (default "Slayer")
#   DES_FPS=60|30|unlimited   the frame rate (default 60: the port's 60 fps patch with 120 Hz vblanks and the
#                        guest clock at 200 %; 30 = the console's own rate; unlimited = as fast as it runs,
#                        still held to the screen's refresh by vsync)
#   DES_FULLSCREEN=0|1   borderless full screen (default: 1 on a Steam Deck, 0 elsewhere; F11 toggles it)
#   DES_MOVIES=0|1       the movies, decoded by the system's FFmpeg (libavcodec) at run time: on when the build
#                        found FFmpeg's headers; 0 skips them
#   DES_ASYNC_SHADERS=0|1   a shader the game has never shown before is translated in the background and what
#                        uses it appears a frame or a few late (default 1); 0 translates it at once, on the render
#                        thread: no pop-in, but a brief stutter the first time a new area, enemy or effect shows
#   DES_GAME=game_remaster   run the PC Remaster mod's copy instead of game/
#   DES_BOSS_RUSH=1      boss rush mode (as in PLAY.bat); DES_BR_SOULS=2|3|5|10 multiplies the souls
#   DES_COOP=host|join   seamless co-op (docs/COOP.md; not with boss rush); DES_COOP_JOIN=<the host's address>
#                        for join; DES_NAME is also the online name
#   DES_GOD=1            no damage (testing)
#   DES_EASY=1           Easy mode: attacks that hit the player take half the HP (DES_EASY_DAMAGE=<1..99>
#                        sets the percent, default 50; docs/NOTES.md fix 164)
#   DES_OMNIROLL=1       locked-on rolls follow the stick (the OmniRoll mod, built in; docs/NOTES.md fix 165)
#   DES_MANA_REGEN=1     the player gets MP back over time (DES_MANA_REGEN_RATE=<1..600> MP a minute, default 180 = 3 a second)
#   DES_RES_SCALE=<scale>   the resolution the game renders at (the window shows it scaled to its size): 360p or 0.5
#                        (640x360), 480p or 2/3 (854x480), 540p, 720p / 1 (default: the game's 1280x720), 900p / 1.25, 1080p /
#                        1.5, 2 (1440p), 3, 4 (2880p): anything from 0.5 to 4, in twelfths. The game's log (logs/last_run_err.txt)
#                        names the size it chose ("[RSX vulkan] internal resolution ..."). LD_RES_SCALE does the same and wins.
#   DES_SIZE=<w>x<h>    the window's size when it opens (320x180 .. 8192x8192, e.g. 1024x768 for a 4:3 window; default
#                        1280x720; not with DES_FULLSCREEN=1, which covers the screen). The window can be resized afterwards.
#                        The game's picture stays 16:9 at its own resolution; DES_ASPECT says what it does in a window of
#                        another shape. Not on Android.
#   DES_ASPECT=stretch|letterbox|crop   what the 16:9 picture does in a window that is not 16:9: stretch fills the
#                        window (the default here: a 4:3 window shows everything, tall and thin), letterbox shows all of it
#                        undistorted with black bars, crop fills the window undistorted and cuts the edges (in 4:3 the
#                        left and right eighth). The mouse in the menus follows the shape. LD_ASPECT does the same and wins.
#   DES_SCREEN=4:3|16:10|21:9|5:4|1024x768|window   a TRUE picture of that shape (docs/NOTES.md fix 248): the game itself draws
#                        the world for it (its camera code gets the wanted aspect instead of 16:9) and the window shows the whole
#                        picture, undistorted in the world, with bars in a window of another shape (DES_ASPECT still wins); pair it
#                        with DES_SIZE=1024x768. window = the shape of the window, meant to follow it while you resize (not verified live yet). The 2D layer (HUD,
#                        menus, text, icons) is un-squeezed by the draw engine (DES_SCREEN_HUD, fix 250); the pre-rendered movies are
#                        shown letterboxed at their own 16:9 (in-engine cutscenes stay 4:3). Off = unset.
#                        Works with every disc.
#   DES_SCREEN_FOV=vert|horplus   with DES_SCREEN: vert (default) keeps the vertical field of view, so a narrower picture
#                        loses the sides of the 16:9 view; horplus keeps the 16:9 horizontal field and shows more above and below.
#   DES_SCREEN_HUD=fix|squeeze   with DES_SCREEN: fix (default) draws the HUD / menu icons and text undistorted (small quads are scaled
#                        about their own centre by the draw engine); squeeze leaves them as they come (75% as wide in 4:3)
#   DES_SCREEN_MOVIE_HOLD_MS=<ms>   (debug) how long the 16:9 movie frame is held after a movie ends (default 60)
#   DES_ASPECT_LOG=1     (debug) once a second per caller: the fov / aspect / near / far the game's three camera builders see
#   DES_UPSCALE=smooth|nearest   how the picture is enlarged to the window (default smooth, bilinear; nearest = hard
#                        square pixels, the retro look, best with 360p / 480p). LD_UPSCALE does the same and wins.
#   DES_LOG=1            the runtime's per-event log lines (PS3_VERBOSE=1); off by default, they cost frames
#   DES_GPU_CLOCK=<MHz>|auto   Steam Deck only: pin the GPU clock for the session (default 800; see
#                        linux/play.sh, the same helper and the same reason)
#   DES_EXE=<path>       run another build of DemonsSoulsRecomp (A/B tests)
#   DES_LOG_DIR=<dir>    where last_run_out.txt / last_run_err.txt go (default logs/)
set -u
D=$(cd "$(dirname "$0")/../.." && pwd)
cd "$D"
die() { echo "error: $*" >&2; exit 1; }

BUILD=${DES_BUILD:-$D/port/build_linux}   # DES_BUILD: another build folder (a build.sh DES_BUILD=... build)
BIN=${DES_EXE:-$BUILD/DemonsSoulsRecomp}
[ -x "$BIN" ] || die "the native Linux build is not there yet ($BIN). Build it first: linux/native/build.sh"

DECK=
case "$(cat /sys/class/dmi/id/board_vendor 2>/dev/null)/$(cat /sys/class/dmi/id/product_name 2>/dev/null)" in
  Valve/Jupiter|Valve/Galileo) DECK=1 ;;
esac

DES_GAME=${DES_GAME:-game}
if [ "${DES_BOSS_RUSH:-}" = 1 ]; then
  DES_GAME=game_bossrush
  export DES_BOSS_RUSH=1 DES_BOSS_RUSH_DIR="${DES_BOSS_RUSH_DIR:-$D/bossrush}"
  export PS3_GAMEDATA_ROOT="$DES_BOSS_RUSH_DIR/gamedata"
  mkdir -p "$PS3_GAMEDATA_ROOT"
  [ -x "$D/.venv/bin/python" ] || die "Boss rush needs the setup's Python (.venv): run linux/native/build.sh venv."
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
# DES_COOP=host|join: seamless co-op, as in PLAY.bat / linux/play.sh / mac/play.sh (docs/COOP.md) -- game_coop,
# made from game/ by tools/make_coop.py (hard links), and saves of its own in coop/gamedata, a copy of your normal
# saves the first time. Host: this game is the server (TCP + UDP port 36100, and the game's UDP port 3658). Join:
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
  [ -x "$D/.venv/bin/python" ] || die "Co-op needs the setup's Python (.venv): run linux/native/build.sh venv."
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
  "$MO_PY" "$D/tools/make_mods.py"
  case $? in
    0) DES_GAME=game_mods ;;
    3) ;;
    *) echo "Mods: game_mods could not be made (the messages above say why). Playing without mods this time." >&2 ;;
  esac
fi
EBOOT="$D/$DES_GAME/PS3_GAME/USRDIR/EBOOT.elf"
[ "$DES_GAME" != game_remaster ] || [ -f "$EBOOT" ] ||
  die "the PC Remaster mod is not installed in this folder yet (README.md, Mods)."
[ -f "$EBOOT" ] || die "no $DES_GAME/PS3_GAME/USRDIR/EBOOT.elf. Run linux/native/build.sh first."

if [ -d "$BUILD/built" ] && [ -z "${DES_STALE_SAID:-}" ]; then   # what the last build was made from (build.sh); as PLAY.bat's :stale
  export DES_STALE_SAID=1   # not again inside the build container
  for p in "$BUILD"/built/*.patch; do
    if [ -f "$p" ] && ! cmp -s "$p" "$D/patches/${p##*/}"; then
      echo "This update is not built yet: you are playing the version from before it. Press Rebuild in the launcher, or"
      echo "run linux/native/build.sh."
      break
    fi
  done
fi

export PS3_TITLE="Demon's Souls (ps3recomp)"
[ "$DES_GAME" = game_remaster ] && PS3_TITLE="Demon's Souls (ps3recomp) - PC Remaster mod"
[ "${DES_BOSS_RUSH:-}" = 1 ] && PS3_TITLE="Demon's Souls (ps3recomp) - Boss rush"
[ "$DES_GAME" = game_random ] && PS3_TITLE="Demon's Souls (ps3recomp) - Randomiser"
[ "$DES_GAME" = game_coop ] && PS3_TITLE="Demon's Souls (ps3recomp) - Co-op"
[ "$DES_GAME" = game_mods ] && PS3_TITLE="Demon's Souls (ps3recomp) - with mods"
LOGS=${DES_LOG_DIR:-$D/logs}
export PS3_HDD0_ROOT="${PS3_HDD0_ROOT:-$D/hdd0}" PS3_HDD1_ROOT="${PS3_HDD1_ROOT:-$D/hdd1}" PS3_DEV_FLASH="${PS3_DEV_FLASH:-$D/no_flash}"
# The game copies files it read from the disc into its HDD1 cache and trusts them on the next run; that cache
# goes before every run, as in PLAY.bat (a killed run leaves truncated files there).
rm -rf "${PS3_HDD1_ROOT:?}/cache"
mkdir -p "$PS3_HDD0_ROOT" "$PS3_HDD1_ROOT" "$PS3_DEV_FLASH" "$LOGS"
export GCM_NO_TITLE_RECYCLE=1 PS3_NP_STRICT_OFFLINE=1 SPU_INTERP_UNLIFTED=1 SPURS_JC_EVENTS=0
[ "$DES_GAME" = game_coop ] && unset PS3_NP_STRICT_OFFLINE   # co-op is online
export PAD_KEYMAP=souls OSK_TEXT="${DES_NAME:-Slayer}" PAD_SCRIPT="${PAD_SCRIPT:-}" PS3_PRIO_START=1
export PS3_INPUT_MAP="${PS3_INPUT_MAP:-$D/linux/native/input.toml}"
# The Vulkan renderer: the game's own shaders translated (guest programs), drawn in batches, in a window.
export PS3RECOMP_VK_GUEST_PROGRAMS=1 PS3RECOMP_VK_WINDOW=1 VK_DRAW_BATCH=1
# The game's shaders, translated to SPIR-V, kept between runs (keyed by the full shader text and the glslang
# version): only a shader never seen before is translated, when it first draws -- by background threads (its
# draws skipped meanwhile: pop-in) unless DES_ASYNC_SHADERS=0 (on the render thread: a stutter).
export PS3RECOMP_SPIRV_CACHE="${PS3RECOMP_SPIRV_CACHE:-${XDG_CACHE_HOME:-$HOME/.cache}/demons-souls-recomp/spirv}"
mkdir -p "$PS3RECOMP_SPIRV_CACHE" 2>/dev/null || unset PS3RECOMP_SPIRV_CACHE
# The disc's own shader files: their programs are built in the background from the start, so nothing is missing or
# stops the picture when it is first seen (RSX_VK_GPL=0 or RSX_VK_DISC_LIST=0 turns it off).
for DS in "$D/$DES_GAME" "$D/game"; do
  [ -n "${PS3RECOMP_DISC_SHADERS:-}" ] && break
  [ -f "$DS/PS3_GAME/USRDIR/SHADER/ds_flver.shaderbnd" ] && export PS3RECOMP_DISC_SHADERS="$DS/PS3_GAME/USRDIR/SHADER"
done
# The SPU command dispatcher takes the rest of a fetched queue line without re-reserving it (NOTES fix 150) and
# waits for work instead of spinning (fix 145).
export DES_DISPQ_BATCH="${DES_DISPQ_BATCH:-1}" SPU_DISPQ_WAIT="${SPU_DISPQ_WAIT:-1}"
# A few cheap lines in the game log for a report of sound running late / the game slowing: every 5 s the
# audio rate, its queue and the voice thread's CPU; every second the game speed; the voice queue's backlog;
# every frame that took 100 ms or more ([hitch], with the time to line it up with a profile).
export AUDIO_RATE="${AUDIO_RATE:-1}" DES_STEP_STATS="${DES_STEP_STATS:-1}" EVT_BACKLOG="${EVT_BACKLOG:-1}"
export HITCH_MS="${HITCH_MS:-100}"
# The present: the direct one (the frame blitted straight into the swap chain image, no copy-out to the CPU, no wait
# for the GPU: +2% on a GTX 980; the Steam Deck stays on the read-back present until it is measured there).
# A Wayland session: FIFO throttled the game to 20 fps on an NVIDIA GPU (the compositor's frame callbacks), so
# mailbox (no tearing either) unless PS3RECOMP_VK_PRESENT_MODE is set.
# Hot cores (HighGraphics, the SPU dispatcher and the RSX thread each on a CPU of their own, the rest kept off
# them: +4% on a 4-core / 8-thread i7-7700K). Not on the Steam Deck until it is measured there.
[ -n "$DECK" ] && export DES_HOTCORES="${DES_HOTCORES:-0}"
[ -z "$DECK" ] && export PS3RECOMP_VK_UNSPLIT_PRESENT="${PS3RECOMP_VK_UNSPLIT_PRESENT:-1}"
if [ "${XDG_SESSION_TYPE:-}" = wayland ] && [ "${SDL_VIDEODRIVER:-wayland}" = wayland ] && [ -z "$DECK" ]; then
  export PS3RECOMP_VK_PRESENT_MODE="${PS3RECOMP_VK_PRESENT_MODE:-mailbox}"
fi
if [ -n "$DECK" ]; then
  # 4 cores share 15 W with the GPU: idle SPUs back off and then sleep (linux/play.sh has the measurements).
  export SPU_IDLE_PAUSE="${SPU_IDLE_PAUSE:-128}" SPU_IDLE_SLEEP_US="${SPU_IDLE_SLEEP_US:-50}"
fi
[ "${DES_GOD:-}" = 1 ] && export DES_GOD=1
[ "${DES_EASY:-}" = 1 ] && export DES_EASY=1
[ "${DES_OMNIROLL:-}" = 1 ] && export DES_OMNIROLL=1
[ "${DES_MANA_REGEN:-}" = 1 ] && export DES_MANA_REGEN=1
# DES_FULLSCREEN and DES_FPS_ASKED: what was chosen, for the game's Settings menu (NOTES 497).
if [ "${DES_FULLSCREEN:-${DECK:-0}}" = 1 ]; then export DES_FULLSCREEN=1 PS3RECOMP_VK_FULLSCREEN=1
else export DES_FULLSCREEN=0; unset PS3RECOMP_VK_FULLSCREEN; fi
export DES_FPS_ASKED="${DES_FPS:-auto}"
if [ "${DES_MOVIES:-1}" = 1 ]; then unset PS3_NO_SAIL; else export PS3_NO_SAIL=1; fi
if [ "${DES_ASYNC_SHADERS:-1}" = 1 ]; then export RSX_VK_ASYNC_SHADERS=1; else export RSX_VK_ASYNC_SHADERS=0; fi
case "${DES_FPS:-60}" in
  60) export DES_60FPS=1 PS3_VBLANK_HZ=120 PS3_CLOCK_SCALE=200 ;;
  30) unset DES_60FPS PS3_VBLANK_HZ PS3_CLOCK_SCALE ;;
  unlimited) export DES_60FPS=1 PS3_VBLANK_HZ=480 PS3_CLOCK_SCALE=200 DES_MAX_FPS=240 ;;
  *) die "DES_FPS=$DES_FPS: the native build runs at 60, 30 or unlimited." ;;
esac
# The internal resolution (libs/video/rsx_res_scale.h). The distrobox forwarder below passes DES_* names and not LD_*
# ones, so LD_RES_SCALE (which wins over DES_RES_SCALE in the game) is carried across as DES_RES_SCALE.
[ -n "${LD_RES_SCALE:-}" ] && DES_RES_SCALE=$LD_RES_SCALE
[ -n "${LD_RES_SCALE_SHADOW:-}" ] && export DES_RES_SHADOWS=$LD_RES_SCALE_SHADOW   # README's name for it (sharper shadows)
if [ -n "${DES_RES_SCALE:-}" ]; then
  export DES_RES_SCALE
  echo "Internal resolution: DES_RES_SCALE=$DES_RES_SCALE (the game's log says the size it renders at)."
fi
# The window and the picture's shape (libs/video/rsx_present_fit.h): DES_SIZE=WxH, DES_ASPECT, DES_UPSCALE. Same
# forwarding rule: LD_ASPECT / LD_UPSCALE (they win in the game) are carried across as the DES_ names.
[ -n "${LD_ASPECT:-}" ] && DES_ASPECT=$LD_ASPECT
[ -n "${LD_UPSCALE:-}" ] && DES_UPSCALE=$LD_UPSCALE
if [ -n "${DES_SIZE:-}" ]; then
  # WxH, W 320..8192 and H 180..8192 (the game's own range; the Mac's play.sh takes any size up to 16384)
  case "$DES_SIZE" in *x*) SW=${DES_SIZE%%x*} SH=${DES_SIZE#*x} ;; *) SW=bad SH=bad ;; esac
  case "$SW$SH" in ''|*[!0-9]*) SW=bad ;; esac
  { [ "$SW" != bad ] && [ "$SW" -ge 320 ] && [ "$SW" -le 8192 ] && [ "$SH" -ge 180 ] && [ "$SH" -le 8192 ]; } 2>/dev/null ||
    die "DES_SIZE=$DES_SIZE: give the window size as <width>x<height>, 320x180 up to 8192x8192, e.g. 1024x768."
  export DES_SIZE
  echo "Window size: DES_SIZE=$DES_SIZE"
fi
if [ -n "${DES_ASPECT:-}" ]; then export DES_ASPECT; echo "Picture shape: DES_ASPECT=$DES_ASPECT (letterbox, stretch or crop; the game's log says if it is not understood)."; fi
if [ -n "${DES_SCREEN:-}" ]; then
  export DES_SCREEN; echo "Picture: DES_SCREEN=$DES_SCREEN (the world is drawn for that shape; the game's log says if it is not understood)."
  [ -n "${DES_SCREEN_FOV:-}" ] && { export DES_SCREEN_FOV; echo "World view: DES_SCREEN_FOV=$DES_SCREEN_FOV (vert or horplus)."; }
  [ -n "${DES_SCREEN_HUD:-}" ] && { export DES_SCREEN_HUD; echo "HUD: DES_SCREEN_HUD=$DES_SCREEN_HUD (fix or squeeze)."; }
  [ -n "${DES_SCREEN_MOVIE_HOLD_MS:-}" ] && export DES_SCREEN_MOVIE_HOLD_MS
fi
[ -n "${DES_ASPECT_LOG:-}" ] && export DES_ASPECT_LOG
if [ -n "${DES_UPSCALE:-}" ]; then export DES_UPSCALE; echo "Upscale filter: DES_UPSCALE=$DES_UPSCALE (smooth or nearest)."; fi
if [ "${DES_LOG:-0}" = 1 ]; then export PS3_VERBOSE=1; else export PS3_VERBOSE="${PS3_VERBOSE:-0}"; fi

# Steam Deck: pin the GPU clock for this session (linux/play.sh explains why), back to automatic on exit.
GPU_DEV=/sys/class/drm/card0/device GPU_PRIV=/usr/bin/steamos-polkit-helpers/steamos-priv-write
GPU_MARK=${XDG_RUNTIME_DIR:-/tmp}/des-gpu-clock     # the pid of the play.sh that pinned it
gpu_clock_restore() { "$GPU_PRIV" "$GPU_DEV/power_dpm_force_performance_level" auto >/dev/null 2>&1; rm -f "$GPU_MARK"; }
# A session that was killed (Steam's "Exit game" can end this script before its trap runs) left the clock pinned.
if [ -n "$DECK" ] && [ -x "$GPU_PRIV" ] && [ -f "$GPU_MARK" ] && ! kill -0 "$(cat "$GPU_MARK")" 2>/dev/null; then
  gpu_clock_restore
fi
if [ -n "$DECK" ] && [ "${DES_GPU_CLOCK:-800}" != auto ] && [ -x "$GPU_PRIV" ] &&
   [ -f "$GPU_DEV/pp_od_clk_voltage" ] && [ "$(cat "$GPU_DEV/power_dpm_force_performance_level" 2>/dev/null)" = auto ]; then
  GC=${DES_GPU_CLOCK:-800}
  case "$GC" in *[!0-9]*|'') die "DES_GPU_CLOCK=$GC: use a clock in MHz (200-1600) or auto." ;; esac
  if "$GPU_PRIV" "$GPU_DEV/power_dpm_force_performance_level" manual &&
     "$GPU_PRIV" "$GPU_DEV/pp_od_clk_voltage" "s 0 $GC" && "$GPU_PRIV" "$GPU_DEV/pp_od_clk_voltage" "s 1 $GC" &&
     "$GPU_PRIV" "$GPU_DEV/pp_od_clk_voltage" c; then
    trap gpu_clock_restore EXIT
    trap 'exit 130' INT TERM HUP
    # Killed without a chance to run the trap: a watcher outside Steam's process tree puts it back, so that
    # other games do not stay at this clock. It leaves alone what a newer session pinned (its pid in the mark).
    echo $$ > "$GPU_MARK"
    command -v systemd-run >/dev/null && systemd-run --user --collect --quiet -- bash -c '
      while kill -0 "$1" 2>/dev/null; do sleep 2; done
      [ "$(cat "$2" 2>/dev/null)" = "$1" ] && { "$3" "$4" auto; rm -f "$2"; }' \
      _ $$ "$GPU_MARK" "$GPU_PRIV" "$GPU_DEV/power_dpm_force_performance_level" >/dev/null 2>&1
    echo "GPU clock pinned at $GC MHz for this session (DES_GPU_CLOCK=auto turns this off)."
  else
    gpu_clock_restore
  fi
fi

# Started by Steam: an X11 window (SDL_VIDEODRIVER set: that one). Steam follows the focused window through X11,
# and a native Wayland window is invisible to it: in desktop mode it would hand the controller to its desktop
# layout (mouse and keys) while the game has the focus. Game Mode's gamescope offers only X11 anyway.
if [ -n "${SteamGameId:-}${SteamAppId:-}${SteamOverlayGameId:-}" ] && [ -z "${SDL_VIDEODRIVER:-}" ]; then
  export SDL_VIDEODRIVER=x11
fi

# Steam's own environment can point PulseAudio at a socket inside its runtime container
# (PULSE_SERVER=unix:/run/pressure-vessel/...), which does not exist out here: SDL could then fall through to
# plain ALSA, with its much longer buffers (sound late). Drop it when that socket is not there.
case "${PULSE_SERVER:-}" in
  unix:*) [ -S "${PULSE_SERVER#unix:}" ] || unset PULSE_SERVER PULSE_CLIENTCONFIG ;;
esac

# Built in a distrobox container (SteamOS): run it there too, with this environment.
RUN=()
BOX=${DES_DISTROBOX-$(cat "$BUILD/.distrobox" 2>/dev/null || true)}   # DES_DISTROBOX= (empty): run on the host
if [ -n "$BOX" ] && ! [ -f /run/.containerenv ]; then
  command -v distrobox >/dev/null || die "the build was made in the distrobox container '$BOX', and distrobox is not here"
  RUN=(distrobox enter "$BOX" -- env -C "$D")
  # Better, into the running container's namespaces (DES_NSENTER=0: not): the game then stays a child of this
  # script, so Steam and Game Mode's gamescope see it as the game they started. Through `distrobox enter`
  # (podman exec) it runs under podman's conmon, outside Steam's process tree, and Steam takes its window for
  # a desktop one: the controller then gets Steam's desktop layout (mouse and keys), and the game nothing.
  if [ "${DES_NSENTER:-1}" != 0 ] && command -v podman >/dev/null && command -v nsenter >/dev/null; then
    [ "$(podman inspect -f '{{.State.Running}}' "$BOX" 2>/dev/null)" = true ] ||
      distrobox enter "$BOX" -- true >/dev/null 2>&1    # starts it
    CPID=$(podman inspect -f '{{.State.Pid}}' "$BOX" 2>/dev/null || true)
    if [ -n "$CPID" ] && [ "$CPID" != 0 ] && nsenter -t "$CPID" -U -m --preserve-credentials -- true 2>/dev/null; then
      RUN=(nsenter -t "$CPID" -U -m --preserve-credentials -- env -C "$D")
    fi
  fi
  # (PSNR_: the co-op server address and its reconnect)
  for v in $(env | sed -n 's/^\(\(PS3\|DES_\|PAD_\|SPU_\|GCM_\|VK_\|RSX_\|OSK_\|SDL_\|PSNR_\)[A-Za-z0-9_]*\)=.*/\1/p'); do
    RUN+=("$v=${!v}")
  done
fi

for f in out err; do
  [ -f "$LOGS/last_run_$f.txt" ] && mv -f "$LOGS/last_run_$f.txt" "$LOGS/last_run_${f}_prev.txt"
done
echo "Running at ${DES_FPS:-60} fps. Game log: $LOGS/last_run_err.txt"
"${RUN[@]}" "$BIN" "$EBOOT" > "$LOGS/last_run_out.txt" 2> "$LOGS/last_run_err.txt"
CODE=$?
[ $CODE -eq 0 ] || echo "Demon's Souls exited with code $CODE. The logs are in $LOGS/last_run_*.txt."
exit $CODE
