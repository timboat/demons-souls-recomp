#!/bin/bash
# Copies your game files (game/, from linux/native/build.sh game decrypt) to the phone over adb, into the
# app's own external folder: /sdcard/Android/data/io.github.timboat.desrecomp/files/game (~8 GB; no
# storage permission needed). Run it with the APK installed (android/build_apk.sh install). Files already
# there and current are skipped (adb push --sync), so it can be run again after an interruption.
#
#   android/push_game.sh [game folder]       default: game/ beside this checkout's android/
#
# Also pushes linux/native/input.toml (the controller map) and, if present, android/des.ini (your
# KEY=VALUE overrides of android_main.cpp's settings; not in git).
set -eo pipefail
here=$(cd "$(dirname "$0")" && pwd)
DES_ROOT=$(cd "$here/.." && pwd)
. "$here/env.sh"
ADB=${ADB:-$ANDROID_HOME/platform-tools/adb$DES_EXE}
PKG=io.github.timboat.desrecomp${DES_APP_SUFFIX:-}     # DES_APP_SUFFIX=.name: build_apk.sh's id beside the usual app
DST=/sdcard/Android/data/$PKG/files
SRC=$(cd "${1:-$DES_ROOT/game}" && pwd)
fail() { echo "ERROR: $*" >&2; exit 1; }
# Git Bash / MSYS2 turn every argument that looks like a Unix path into a Windows one -- the phone's
# /sdcard/... included. Keep them as written, and hand adb the PC side as a Windows path ourselves.
if [ "$DES_HOST_OS" = windows ]; then
  export MSYS_NO_PATHCONV=1 MSYS2_ARG_CONV_EXCL='*'
  winp() { cygpath -m "$1"; }
else
  winp() { printf '%s\n' "$1"; }
fi
[ -f "$SRC/PS3_GAME/USRDIR/EBOOT.elf" ] || fail "no $SRC/PS3_GAME/USRDIR/EBOOT.elf (the game and decrypt steps: $DES_LIFT_HINT)"
"$ADB" get-state >/dev/null 2>&1 || fail "no device (adb devices; accept the USB debugging prompt on the phone)"
# adb push cannot make folders below an app's Android/data folder on Android 13 ("remote secure_mkdirs
# failed: Operation not permitted"; AYN Thor), even ones the shell has just made. So the game goes to a
# staging folder in /sdcard first and is moved in afterwards by the phone's shell (a copy on some phones: minutes).
# DES_APP_SUFFIX=.name (also for setup.sh and build_apk.sh) goes to that app's folder, never the usual app's.
STAGE=/sdcard/.desrecomp_stage/game
"$ADB" shell mkdir -p "$STAGE" "$DST"
if "$ADB" shell "[ -f '$DST/game/.desrecomp_pushed' ] && [ ! -e '$STAGE/PS3_GAME' ]"; then
  # Moved in whole by an earlier run: copy in place (works as long as no new folders are needed).
  STAGE=$DST/game
  "$ADB" shell "rmdir /sdcard/.desrecomp_stage/game /sdcard/.desrecomp_stage 2>/dev/null; true"
fi

echo "copying $SRC -> $STAGE (about 8 GB: 5-15 minutes over USB 3)"
# --sync: only files that are newer here than on the phone, so a second run continues an interrupted one.
# Each entry of the folder on its own: Windows adb turns "folder/." into "./" path parts on the phone.
for _e in "$SRC"/* "$SRC"/.[!.]*; do
  [ -e "$_e" ] || continue
  "$ADB" push --sync "$(winp "$_e")" "$STAGE/"
done
if [ "$STAGE" != "$DST/game" ]; then
  "$ADB" shell "rm -rf '$DST/game' && mv '$STAGE' '$DST/game' && rmdir /sdcard/.desrecomp_stage &&
               touch '$DST/game/.desrecomp_pushed'" ||
    fail "could not move $STAGE to $DST/game"
fi
"$ADB" push -q "$(winp "$DES_ROOT/linux/native/input.toml")" "$DST/input.toml"
[ -f "$here/des.ini" ] && "$ADB" push -q "$(winp "$here/des.ini")" "$DST/des.ini"
# adb creates what it pushes as the shell user, folders drwxrws--- (group ext_data_rw): the app's own uid is
# neither, and reads its folder straight from the disk (not through the FUSE layer), so it could not open
# them (Permission denied on EBOOT.elf; Pixel 10, Android 17). Open them to everyone: only the app and adb
# can reach this folder anyway.
# On a second run some files are the app's own (the *.sdat.dec the game writes beside its .sdat files): chmod cannot change
# those and need not, but it must not end this script (NOTES fix 380).
"$ADB" shell "chmod -R a+rwX '$DST/game' '$DST/input.toml' 2>/dev/null; [ -r '$DST/game/PS3_GAME/USRDIR/EBOOT.elf' ]" ||
  fail "$DST/game/PS3_GAME/USRDIR/EBOOT.elf cannot be read on the device"
# The mod menu's item list, made from your game files as the desktop setup makes it (NOTES fix 380). The menu's Items page
# needs it; without a Python the rest works the same.
PY=${DES_PY:-}
if [ -z "$PY" ]; then      # tried, not only looked for: Windows has a python3 that only opens its store
  for c in "${DES_VENV:-$DES_ROOT/.venv}/bin/python" "${DES_VENV:-$DES_ROOT/.venv}/Scripts/python.exe" python3 python; do
    "$c" -c "import zlib" >/dev/null 2>&1 && PY=$c && break
  done
fi
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
ITEMS=/sdcard/.desrecomp_items.tsv
if [ -n "$PY" ] && "$PY" "$(winp "$DES_ROOT/tools/make_item_catalog.py")" --game "$(winp "$SRC")" --gamedata "$(winp "$TMP")" --quiet &&
   "$ADB" push -q "$(winp "$TMP/modmenu/items.tsv")" "$ITEMS" >/dev/null &&
   "$ADB" shell "d='$DST/gamedata'; mkdir -p \"\$d/modmenu\" && cp '$ITEMS' \"\$d/modmenu/items.tsv\" && rm '$ITEMS' &&
                 chmod a+rw \"\$d/modmenu/items.tsv\" && { chmod a+rwx \"\$d\" \"\$d/modmenu\" 2>/dev/null || true; }"; then
  echo "the mod menu's item list is there"
else
  "$ADB" shell "rm -f '$ITEMS'" 2>/dev/null || true
  echo "note: no item list for the mod menu (its Items page stays empty; everything else works)"
fi
[ -f "$here/des.ini" ] && "$ADB" shell chmod a+rw "$DST/des.ini"
echo "done: $DST"
