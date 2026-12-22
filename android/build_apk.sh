#!/bin/bash
# Packs port/build_android/libmain.so (android/build_so.sh) and the arm64 SDL2 into a debug-signed APK:
# android/app/build/outputs/apk/debug/app-debug.apk. The APK holds code lifted from your own disc: it stays
# on your machine and your devices (never publish it).
#
#   android/build_apk.sh [shell] [install]     install: also adb install -r it on the connected device
#
# shell: an APK with NO game library (app-shell.apk, no game icon, nothing from your disc), which loads a
# libmain.so built elsewhere from <app files>/lib or /sdcard/DemonsSoulsRecomp/lib (GameLibrary.java).
# DES_APP_SUFFIX=.name installs beside the usual app.
set -eo pipefail
here=$(cd "$(dirname "$0")" && pwd)
DES_ROOT=$(cd "$here/.." && pwd)
. "$here/env.sh"      # ANDROID_HOME, NDK, NDK_BIN, PREFIX, JAVA_HOME (Linux, macOS, Windows)
DES_BUILD=${DES_BUILD:-$DES_ROOT/port/build_android}
fail() { echo "ERROR: $*" >&2; exit 1; }
shell=; install=
for a in "$@"; do
  case $a in shell) shell=1 ;; install) install=1 ;; *) fail "unknown argument: $a" ;; esac
done
[ -n "$shell" ] || [ -f "$DES_BUILD/libmain.so" ] || fail "no $DES_BUILD/libmain.so: run android/build_so.sh first"
J=$here/app/jniLibs${shell:+-shell}/arm64-v8a
mkdir -p "$J"
# The NDK toolchain builds with -g: libmain.so is ~2.1 GB with its debug info, ~330 MB without. The APK gets
# it without (the symbol table stays, so a tombstone still names the functions); the full one stays in
# $DES_BUILD for ndk-stack / llvm-symbolizer.
STRIP=$NDK_BIN/llvm-strip$DES_EXE
[ -n "$shell" ] || [ -x "$STRIP" ] || fail "no llvm-strip in the NDK ($NDK)"
if [ -z "$shell" ] && { [ ! -f "$J/libmain.so" ] || [ "$DES_BUILD/libmain.so" -nt "$J/libmain.so" ]; }; then
  "$STRIP" --strip-debug -o "$J/libmain.so" "$DES_BUILD/libmain.so"
fi
cp -f "$PREFIX/lib/libSDL2.so" "$J/"
# A custom graphics driver on Adreno (NOTES fix 365): libadrenotools and the two hook libraries it needs for that, or
# none of them (the app's row then says so and offers only the system's driver)
ADT="libadrenotools.so libhook_impl.so libmain_hook.so"
for n in $ADT; do rm -f "$J/$n"; done
have=1; for n in $ADT; do [ -f "$PREFIX/lib/$n" ] || have=; done
if [ -n "$have" ]; then for n in $ADT; do cp -f "$PREFIX/lib/$n" "$J/"; done
else echo "warning: no libadrenotools in $PREFIX (android/build_deps.sh): the app cannot load a custom graphics driver" >&2; fi
# The launcher icon, from your own disc's PIC1.PNG / ICON0.PNG (android/make_icon.py): into app/build/game-res,
# which app/build.gradle gives the debug and release builds as their resources (over SDL's icon in src/main).
# Without the game folder or Pillow the APK keeps SDL's icon.
ICON_OUT=$here/app/build/game-res
rm -rf "$ICON_OUT"
PY=${PYTHON:-}
if [ -z "$PY" ]; then
  for _p in "$DES_ROOT/.venv/bin/python3" "$DES_ROOT/.venv/Scripts/python.exe" python3 python; do
    command -v "$_p" >/dev/null 2>&1 && "$_p" -c "import PIL" 2>/dev/null && { PY=$_p; break; }
  done
fi
GAME_DIR=${DES_GAME:-$DES_ROOT/game}
if [ -n "$shell" ]; then
  :   # nothing from the disc in the shell APK
elif [ -n "$PY" ] && [ -f "$GAME_DIR/PS3_GAME/PIC1.PNG" ] && [ -f "$GAME_DIR/PS3_GAME/ICON0.PNG" ]; then
  "$PY" "$here/make_icon.py" "$GAME_DIR" "$ICON_OUT" || echo "warning: no game icon (make_icon.py failed): SDL's icon" >&2
else
  echo "warning: no game icon (needs Python with Pillow and $GAME_DIR/PS3_GAME/PIC1.PNG + ICON0.PNG): SDL's icon" >&2
fi
cd "$here"
# The shell APK with the project's signing key (DES_KEYSTORE, app/build.gradle) is a release build.
type=debug; task=assembleDebug
[ -z "$shell" ] || [ -z "${DES_KEYSTORE:-}" ] || { type=release; task=assembleRelease; }
APK=$here/app/build/outputs/apk/$type/app-$type.apk
# Gradle updates an APK in place, and a replaced 330 MB library leaves its old copy as dead space: start anew.
rm -f "$APK"
./gradlew --no-daemon -q $task ${shell:+-PdesShell} ${DES_APP_SUFFIX:+-PdesSuffix="$DES_APP_SUFFIX"}
if [ -n "$shell" ]; then mv -f "$APK" "$here/app/build/outputs/apk/app-shell.apk"; APK=$here/app/build/outputs/apk/app-shell.apk; fi
BT=$ANDROID_HOME/build-tools/$(des_newest "$ANDROID_HOME/build-tools")
"$BT/zipalign$DES_EXE" -c -P 16 4 "$APK" || fail "the APK's native libraries are not 16 KB aligned"
echo "built: $APK ($(du -h "$APK" | cut -f1)), native libraries 16 KB aligned"
if [ -n "$install" ]; then
  "$ANDROID_HOME/platform-tools/adb$DES_EXE" install -r "$APK"
fi
