#!/bin/bash
# Demon's Souls on Android -- one-step setup. From a folder that has been through the normal setup (SETUP.bat,
# the Mac app or mac/install.sh, linux/native/install.sh) to the game on your phone or handheld:
#
#   1. the tools: a JDK 17, the Android SDK's command-line tools, NDK, platform and build tools (CMake + Ninja
#      come from the setup's .venv). What is missing is downloaded after you say yes -- about 1.5 GB, into
#      deps/android in this folder (JDK and command-line tools pinned and checked against their checksums);
#      nothing is installed system-wide and no password is asked for
#   2. SDL2 and glslang for arm64                                  (android/build_deps.sh)
#   3. the game's code as an Android library, from your own disc   (android/build_so.sh: 10 minutes to over
#      an hour, by the computer)
#   4. the APK                                                     (android/build_apk.sh)
#   5. with a device connected by USB (USB debugging on): the app installed, your game files copied over
#      (8 GB) and boss rush's files                                (android/push_game.sh, push_bossrush.sh)
#
# Safe to run again: finished steps are skipped, an interrupted copy continues. Without a device steps 1-4
# still run; plug it in and run this again for step 5. Double-click starters: ANDROID.bat (Windows),
# android/setup.command (macOS). At the end setup/cleanup.py --android deletes what only the setup needed
# (sdkmanager, the SDL2 / glslang sources, Gradle's zip, the APK's build files); the NDK, the JDK, Gradle and
# the build folder stay, so a rebuild after an update needs no downloads (DS_KEEP_SETUP_TOOLS=1 keeps it all).
#
#   android/setup.sh [--yes] [--no-device] [--no-bossrush]
#
#   --yes           answer yes to the download and licence questions (also DES_YES=1)
#   --no-device     stop after the APK
#   --no-bossrush   do not make and copy boss rush's files
#   --replace-app   uninstall the app from the device first (its saves there go too): for a device that has
#                   the app from another computer's build (INSTALL_FAILED_UPDATE_INCOMPATIBLE)
#
# Under the launcher (DS_GUI=1, DS_PROGRESS=jsonl: setup/run.py android, the Android page of the Windows launcher)
# it never asks: --yes is the launcher's own dialog, without it the download and licence questions end the run with
# the error "licence_needed". Its progress goes out as "@@DS" lines (android/gui.sh). Steps: tools, deps, build, apk,
# install, copy, bossrush.
#
# Environment: android/env.sh's (ANDROID_HOME, ANDROID_NDK, JAVA_HOME, ...), JOBS (compile jobs; default by
# this computer's memory), ANDROID_SERIAL (which device, with several connected), DES_VENV / DES_PY (the
# setup's Python when it is not .venv), DES_APP_SUFFIX (e.g. .test: the app is built, installed and filled under the
# id io.github.timboat.desrecomp.test, beside the usual app and without touching its files or saves).
#
# The APK holds code made from your own disc: it is for your devices only. Never share it.
set -eo pipefail
here=$(cd "$(dirname "$0")" && pwd)
DES_ROOT=$(cd "$here/.." && pwd)
. "$here/env.sh"
. "$here/gui.sh"
trap 'ds_copy_watch_stop' EXIT

NDK_V=$DES_NDK_V                # android/env.sh
CLT_V=13114758                 # Google's command-line tools archive (it then updates itself to "latest")
# sha1 per host, from Google's own repository2-3.xml (what sdkmanager checks its packages with)
CLT_SHA1_win=54a582f3bf73e04253602f2d1c80bd5868aac115
CLT_SHA1_mac=c3e06a1959762e89167d1cbaa988605f6f7c1d24
CLT_SHA1_linux=5fdcc763663eefb86a5b8879697aa6088b041e70
# Eclipse Temurin 17, one pinned release (adoptium.net's own sha256 for each download), not "latest"
JDK_REL=jdk-17.0.21.1+2
JDK_FILE=17.0.21.1_2
JDK_SHA_windows_x64=eafba0944f777abdc74d5aad16049c9b5a1275b6ce99e2939ba9f7f3e6f08c87
JDK_SHA_linux_x64=0b0ac5eab6db6abaec68c9913bcddb31321e5da411c45073d520d9c125e6f7b4
JDK_SHA_linux_aarch64=1d808f4b558e9de63d8ba3ead21ffc8b9de204894eff3c19d52c1480aa17cc58
JDK_SHA_mac_x64=63a1469b52a8063a9f70e539f815093f3a33ef71e6f901b5f43545dbe4e72858
JDK_SHA_mac_aarch64=2a88ccb044a8fb00957be93245da6357c11b55717511509d147cbcc5d93b2109
CMAKE_PKG_V=3.22.1             # the SDK's CMake package: cmake and ninja in one folder
PKG=io.github.timboat.desrecomp${DES_APP_SUFFIX:-}     # DES_APP_SUFFIX=.name: build_apk.sh's id beside the usual app
YES=${DES_YES:-}; DEVICE=1; BOSSRUSH=1; REPLACE_APP=
for a in "$@"; do
  case $a in
    --yes|-y)      YES=1 ;;
    --no-device)   DEVICE= ;;
    --no-bossrush) BOSSRUSH= ;;
    --replace-app) REPLACE_APP=1 ;;
    -h|--help)     sed -n '2,30p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "unknown option: $a (android/setup.sh --help)" >&2; exit 2 ;;
  esac
done

step() { printf '\n== %s\n' "$*"; }
# failc code text...: the error (the launcher says what to do from the code), the current step failed, exit 1
failc() {
  local c=$1; shift
  printf '\nERROR: %s\n' "$*" >&2
  ds_copy_watch_stop
  [ -n "$DS_STEP" ] && ds_step "$DS_STEP" fail
  ds_error "$c" "$*"
  exit 1
}
fail() { failc internal "$@"; }
# A yes/no question, yes by default. Without a terminal and without --yes the answer is no; under the launcher
# there is no terminal and the launcher has asked already: without --yes it ends the run (licence_needed).
ask() {
  [ -n "$YES" ] && { echo "$1 [Y/n] y (--yes)"; return 0; }
  ds_gui && failc licence_needed "the Android tools are downloaded after you agree to it (and to Google's SDK licence): nothing was downloaded"
  [ -t 0 ] || { echo "$1 -- no terminal to ask on: run with --yes to agree" >&2; return 1; }
  local a; read -r -p "$1 [Y/n] " a
  case $a in n*|N*) return 1 ;; *) return 0 ;; esac
}
if [ "$DES_HOST_OS" = windows ]; then
  # No MSYS_NO_PATHCONV here: the build scripts below pass /c/... paths to native cmake and the NDK, which MSYS must
  # convert (push_game.sh and push_bossrush.sh turn it off for the phone's /sdcard/... paths themselves).
  unset MSYS_NO_PATHCONV MSYS2_ARG_CONV_EXCL   # also when the caller had them set
  winp() { cygpath -m "$1"; }
else
  winp() { printf '%s\n' "$1"; }
fi
BAT=; [ "$DES_HOST_OS" = windows ] && BAT=.bat
base=$(dirname "$ANDROID_HOME")
# file algorithm hex: the file's checksum is that one
sum_ok() {
  "$PY" -c "import hashlib, sys
h = hashlib.new(sys.argv[2])
with open(sys.argv[1], 'rb') as f:
    for b in iter(lambda: f.read(1 << 20), b''):
        h.update(b)
sys.exit(h.hexdigest() != sys.argv[3].lower())" "$(winp "$1")" "$2" "$3"
}
# What only the setup needed goes (setup/cleanup.py --android): before every normal end of this script
tidy() {
  echo
  "$PY" "$(winp "$DES_ROOT/setup/cleanup.py")" --android || true
}

# ---- 0. the normal setup has to be done: the lifted code and the game files come from it -----------------
step "Checking this folder"
[ -f "$DES_ROOT/port/.lifted" ] && [ -f "$DES_ROOT/game/PS3_GAME/USRDIR/EBOOT.elf" ] ||
  failc android_not_ready "this folder has not been through the normal setup yet (no lifted code in port/ or no game/): run
       $DES_LIFT_HINT first, then this again."
echo "the game's lifted code and game files are here"
PY=${DES_PY:-}
if [ -z "$PY" ]; then
  for c in "${DES_VENV:-$DES_ROOT/.venv}/bin/python" "${DES_VENV:-$DES_ROOT/.venv}/Scripts/python.exe"; do
    [ -x "$c" ] && PY=$c && break
  done
fi
[ -n "$PY" ] || fail "the setup's Python (.venv) is not here: run $DES_LIFT_HINT first"
command -v curl >/dev/null 2>&1 || fail "curl is needed for the downloads and was not found"
CURL=(curl); ds_gui && CURL=(curl -sS)    # no progress meter in the launcher's log

# ---- 1. the tools ---------------------------------------------------------------------------------------
step "Tools"
ds_step tools start
# Java 17 to 22 (Gradle 8.9 stops at anything newer: "Unsupported class file major version"): JAVA_HOME (env.sh finds Homebrew's on macOS), one this script fetched before, java on PATH.
java_major() { "$1" -version 2>&1 | sed -n 's/.*version "\([0-9]*\).*/\1/p' | head -n 1; }
JDK_DIR=$base/jdk-17
java_fits() { local v; v=$(java_major "$1"); [ "${v:-0}" -ge 17 ] && [ "$v" -le 22 ]; }
jdk_home() {   # the folder with bin/java inside an unpacked Temurin (macOS: Contents/Home)
  local d
  for d in "$JDK_DIR"/*/Contents/Home "$JDK_DIR"/*; do [ -x "$d/bin/java$DES_EXE" ] && { echo "$d"; return 0; }; done
  return 1
}
have_java=
if [ -n "${JAVA_HOME:-}" ] && [ -x "$JAVA_HOME/bin/java$DES_EXE" ] && java_fits "$JAVA_HOME/bin/java$DES_EXE" 2>/dev/null; then
  have_java=1
elif j=$(jdk_home); then
  export JAVA_HOME=$(winp "$j"); have_java=1   # C:/... on Windows: sdkmanager.bat is not an MSYS program
elif [ "$DES_HOST_OS" != darwin ] && command -v java >/dev/null 2>&1 && java_fits java 2>/dev/null; then
  have_java=1; unset JAVA_HOME     # macOS's /usr/bin/java is a stub that opens a dialog: never tried there
fi

SDKM=
for c in "$ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager$BAT" "$(command -v sdkmanager 2>/dev/null || true)"; do
  [ -n "$c" ] && [ -f "$c" ] && { SDKM=$c; break; }   # -f: Git Bash's -x is false for a .bat
done

want=()
[ -f "$ANDROID_HOME/ndk/$NDK_V/build/cmake/android.toolchain.cmake" ] || [ -n "${ANDROID_NDK:-}" ] || want+=("ndk;$NDK_V")
[ -x "$ANDROID_HOME/platform-tools/adb$DES_EXE" ] || want+=("platform-tools")
[ -d "$ANDROID_HOME/build-tools/35.0.0" ] || want+=("build-tools;35.0.0")
[ -d "$ANDROID_HOME/build-tools/34.0.0" ] || want+=("build-tools;34.0.0")    # the Android Gradle plugin's own
[ -d "$ANDROID_HOME/platforms/android-35" ] || want+=("platforms;android-35")
SDK_CMAKE=$ANDROID_HOME/cmake/$CMAKE_PKG_V/bin
if ! { command -v cmake >/dev/null 2>&1 && command -v ninja >/dev/null 2>&1; }; then
  [ -x "$SDK_CMAKE/cmake$DES_EXE" ] || want+=("cmake;$CMAKE_PKG_V")
  export PATH="$SDK_CMAKE:$PATH"
fi

[ -n "$DES_OWN_SDK" ] || echo "Android SDK: $ANDROID_HOME (yours, used as it is; nothing in it is cleaned up)"
# the tools step's share per stage (for its progress): the JDK, the command-line tools, the SDK packages
TW_J=0; TW_C=0; TW_P=0
[ -z "$have_java" ] && TW_J=10
[ ${#want[@]} -gt 0 ] && [ -z "$SDKM" ] && TW_C=5
[ ${#want[@]} -gt 0 ] && TW_P=85
TW=$((TW_J + TW_C + TW_P)); TACC=0
[ "$TW" -gt 0 ] && ds_progress tools 0 "$TW" %
if [ -z "$have_java" ] || [ ${#want[@]} -gt 0 ]; then
  echo "Missing, to be downloaded into $base (nothing is installed system-wide):"
  [ -z "$have_java" ] && echo "  - a JDK 17 (Eclipse Temurin, from adoptium.net): about 190 MB"
  [ ${#want[@]} -gt 0 ] && [ -z "$SDKM" ] && echo "  - Google's Android command-line tools (dl.google.com): about 150 MB"
  [ ${#want[@]} -gt 0 ] && echo "  - Android SDK packages from Google: ${want[*]} (the NDK is about 1 GB down, 3 GB on disk)"
  ask "Download them now?" || failc licence_needed "the tools are needed to build the app. Nothing was downloaded."
fi

if [ -z "$have_java" ]; then
  case "$(uname -m)" in arm64|aarch64) arch=aarch64 ;; *) arch=x64 ;; esac
  case $DES_HOST_OS in darwin) os=mac ;; windows) os=windows ;; *) os=linux ;; esac
  eval "want_sha=\${JDK_SHA_${os}_${arch}:-}"
  [ -n "$want_sha" ] || failc internal "no pinned JDK 17 for $os/$arch: set JAVA_HOME to a JDK 17 and run this again"
  ext=tar.gz; [ "$os" = windows ] && ext=zip
  url="https://github.com/adoptium/temurin17-binaries/releases/download/${JDK_REL/+/%2B}/OpenJDK17U-jdk_${arch}_${os}_hotspot_$JDK_FILE.$ext"
  echo "downloading the JDK ($JDK_REL) ..."
  rm -rf "$JDK_DIR" "$JDK_DIR.part"; mkdir -p "$JDK_DIR.part"
  "${CURL[@]}" -fL --retry 3 -o "$(winp "$JDK_DIR.part/jdk.pkg")" "$url" || failc network "the JDK download failed ($url)"
  sum_ok "$JDK_DIR.part/jdk.pkg" sha256 "$want_sha" ||
    { rm -rf "$JDK_DIR.part"; failc download_hash "the JDK download does not match its checksum ($url)"; }
  if [ "$os" = windows ]; then
    "$PY" -c "import sys, zipfile; zipfile.ZipFile(sys.argv[1]).extractall(sys.argv[2])" \
      "$(winp "$JDK_DIR.part/jdk.pkg")" "$(winp "$JDK_DIR.part")" || fail "the JDK archive could not be unpacked"
  else
    tar xzf "$JDK_DIR.part/jdk.pkg" -C "$JDK_DIR.part" || fail "the JDK archive could not be unpacked"
  fi
  rm -f "$JDK_DIR.part/jdk.pkg"; mv "$JDK_DIR.part" "$JDK_DIR"
  j=$(jdk_home) || fail "no bin/java in the unpacked JDK ($JDK_DIR)"
  export JAVA_HOME=$(winp "$j")
  TACC=$((TACC + TW_J)); ds_progress tools "$TACC" "$TW" %
fi
[ -n "${JAVA_HOME:-}" ] && echo "Java: $JAVA_HOME" || echo "Java: $(command -v java)"

if [ ${#want[@]} -gt 0 ]; then
  if [ -z "$SDKM" ]; then
    case $DES_HOST_OS in darwin) os=mac ;; windows) os=win ;; *) os=linux ;; esac
    url="https://dl.google.com/android/repository/commandlinetools-$os-${CLT_V}_latest.zip"
    echo "downloading the Android command-line tools ..."
    tmp=$ANDROID_HOME/cmdline-tools/.part
    rm -rf "$tmp"; mkdir -p "$tmp"
    "${CURL[@]}" -fL --retry 3 -o "$(winp "$tmp/clt.zip")" "$url" || failc network "the command-line tools download failed ($url)"
    eval "want_sha=\$CLT_SHA1_$os"
    sum_ok "$tmp/clt.zip" sha1 "$want_sha" ||
      { rm -rf "$tmp"; failc download_hash "the command-line tools download does not match its checksum ($url)"; }
    "$PY" -c "import sys, zipfile; zipfile.ZipFile(sys.argv[1]).extractall(sys.argv[2])" \
      "$(winp "$tmp/clt.zip")" "$(winp "$tmp")" || fail "the command-line tools archive could not be unpacked"
    [ -d "$tmp/cmdline-tools/bin" ] || fail "unexpected layout in the command-line tools archive"
    rm -rf "$ANDROID_HOME/cmdline-tools/latest"
    mv "$tmp/cmdline-tools" "$ANDROID_HOME/cmdline-tools/latest"; rm -rf "$tmp"
    chmod +x "$ANDROID_HOME/cmdline-tools/latest/bin/"* 2>/dev/null || true   # zipfile drops the x bits
    SDKM=$ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager$BAT
    TACC=$((TACC + TW_C)); ds_progress tools "$TACC" "$TW" %
  fi
  echo
  echo "Google's Android SDK packages come under licences you have to accept (the Android Software Development"
  echo "Kit License Agreement and the others sdkmanager lists: https://developer.android.com/studio/terms)."
  ask "Do you accept them?" || failc licence_needed "the SDK packages cannot be installed without accepting their licences"
  yes 2>/dev/null | "$SDKM" --sdk_root="$(winp "$ANDROID_HOME")" --licenses >/dev/null || true
  echo "installing: ${want[*]} ..."
  if ds_jsonl; then
    "$SDKM" --sdk_root="$(winp "$ANDROID_HOME")" "${want[@]}" 2>&1 | ds_sdkmanager_progress tools ${#want[@]} "$TACC" "$TW_P" "$TW" ||
      failc network "sdkmanager could not install the packages (the lines above say why)"
  else
    "$SDKM" --sdk_root="$(winp "$ANDROID_HOME")" "${want[@]}" || fail "sdkmanager could not install the packages"
  fi
fi
# env.sh picked the NDK before it was there: read it again, and keep to the tested one when it is installed.
[ -z "${ANDROID_NDK:-}" ] && [ -d "$ANDROID_HOME/ndk/$NDK_V" ] && export ANDROID_NDK=$ANDROID_HOME/ndk/$NDK_V
. "$here/env.sh"
[ -f "$NDK/build/cmake/android.toolchain.cmake" ] || fail "no Android NDK at $NDK"
command -v cmake >/dev/null 2>&1 && command -v ninja >/dev/null 2>&1 || fail "cmake and ninja were not found (PATH or $SDK_CMAKE)"
ADB=${ADB:-$ANDROID_HOME/platform-tools/adb$DES_EXE}
echo "SDK: $ANDROID_HOME    NDK: $(basename "$NDK")    $(cmake --version | head -n 1)"
if [ "$TW" -gt 0 ]; then ds_progress tools "$TW" "$TW" %; ds_step tools done; else ds_step tools skip "all there"; fi

# ---- 2-4. build ------------------------------------------------------------------------------------------
step "SDL2 and glslang for arm64"
if [ -f "$PREFIX/lib/libSDL2.so" ] && [ -f "$PREFIX/lib/libglslang.a" ]; then
  echo "already built in $PREFIX"
  # A setup from before fix 365 has no libadrenotools yet. The game does without it.
  [ -f "$PREFIX/lib/libadrenotools.so" ] || DES_ADRENOTOOLS_ONLY=1 "$here/build_deps.sh" ||
    echo "warning: no libadrenotools: the app cannot load a custom graphics driver"
  ds_step deps skip "already built"
else
  ds_step deps start
  "$here/build_deps.sh" || failc build_failed "SDL2 / glslang did not build (see the lines above)"
  ds_step deps done
fi

# After an update of this folder the lifted code and the runtime can still have the patches of before: bring them up to date, as the
# builds for the PC and the Mac do.
step "Patches"
if [ "$DES_HOST_OS" = darwin ]; then sync_cmd="mac/setup_steps.py sync"; else sync_cmd="setup/build.py --sync-only"; fi
DS_STEP=    # no step of ours: a failure here must not mark a finished one
sync_out=$(mktemp)
if ! ( cd "$DES_ROOT" && "$PY" -u $sync_cmd ) 2>&1 | tee "$sync_out"; then
  # The Python part has sent the launcher its own error (disk full, no network, ...): one error only
  if grep -q '^@@DS .*"ev": *"error"' "$sync_out"; then rm -f "$sync_out"; exit 1; fi
  rm -f "$sync_out"
  failc android_not_ready "the patches of this version could not be applied (see the lines above): run
       $DES_LIFT_HINT, then this again."
fi
rm -f "$sync_out"

step "The game's code for Android (the long step: finished files are not built again)"
# Compile jobs: a compiler process peaks near 2 GB, so about one job per 2.5 GB of memory, at most one per core.
if [ -z "${JOBS:-}" ]; then
  case $DES_HOST_OS in
    darwin)  mem=$(( $(sysctl -n hw.memsize) / 1048576 )); cpus=$(sysctl -n hw.ncpu) ;;
    windows) mem=$(awk '/MemTotal/{print int($2/1024)}' /proc/meminfo 2>/dev/null); cpus=${NUMBER_OF_PROCESSORS:-4} ;;
    *)       mem=$(awk '/MemTotal/{print int($2/1024)}' /proc/meminfo); cpus=$(nproc) ;;
  esac
  JOBS=$(( ${mem:-8192} / 2560 )); [ "$JOBS" -gt "$cpus" ] && JOBS=$cpus; [ "$JOBS" -lt 2 ] && JOBS=2
  export JOBS
fi
echo "compiling with $JOBS jobs (JOBS=<n> sets another number)"
ds_step build start
if ds_jsonl; then
  "$here/build_so.sh" 2>&1 | ds_ninja_progress build ||
    failc build_failed "the game's code did not build (see the lines above). Run this again to continue."
else
  "$here/build_so.sh" || fail "the game's code did not build (see the lines above). Run this again to continue."
fi
ds_step build done

step "The APK"
ds_step apk start
PYTHON="$PY" "$here/build_apk.sh" || failc build_failed "the APK was not built (see the lines above)"
ds_step apk done
APK=$here/app/build/outputs/apk/debug/app-debug.apk

# ---- 5. the device ---------------------------------------------------------------------------------------
# later code "what to do": the app is built but cannot go to the device yet. A console run ends well (run it again
# later); the launcher gets an error with the code and shows the phone's page again.
later() {
  tidy
  echo
  echo "The app is built: $APK"
  echo "$2"
  echo "Then run this again: the build steps are skipped and it goes on from here."
  ds_gui && failc "$1" "$2"
  exit 0
}
[ -n "$DEVICE" ] || { tidy; echo; echo "The app is built: $APK (--no-device: not installed)"; ds_step install skip "no device wanted"; exit 0; }
step "Your device"
ds_step install start
"$ADB" start-server >/dev/null 2>&1 || true
devs=$("$ADB" devices | awk 'NR>1 && NF>=2 {print $1 "=" $2}')
n=$(printf '%s\n' "$devs" | grep -c . || true)
if [ -n "${ANDROID_SERIAL:-}" ]; then
  printf '%s\n' "$devs" | grep -q "^$ANDROID_SERIAL=" || later android_no_device "The device $ANDROID_SERIAL (ANDROID_SERIAL) is not connected."
  state=$(printf '%s\n' "$devs" | sed -n "s/^$ANDROID_SERIAL=//p")
elif [ "$n" -eq 0 ]; then
  later android_no_device "No device found. On the device: Settings > About > tap \"Build number\" seven times, then Settings >
Developer options > USB debugging on. Connect it by USB and tap Allow when it asks about this computer."
elif [ "$n" -gt 1 ]; then
  echo "Several devices are connected:"; "$ADB" devices -l | sed -n '2,$p'
  later android_several "Say which one: ANDROID_SERIAL=<the first word of its line> android/setup.sh"
else
  export ANDROID_SERIAL=${devs%%=*}; state=${devs#*=}
fi
[ "$state" = unauthorized ] && later android_unauthorized "The device asks whether to allow USB debugging from this computer: tap Allow on its screen."
[ "$state" = device ] || later android_device_state "The device is \"$state\": unplug it, plug it in again and unlock it."
model=$("$ADB" shell getprop ro.product.model | tr -d '\r')
echo "device: $model (Android $("$ADB" shell getprop ro.build.version.release | tr -d '\r'))"
abi=$("$ADB" shell getprop ro.product.cpu.abi | tr -d '\r')
[ "$abi" = arm64-v8a ] || failc android_abi "this device's processor is $abi: the app is built for arm64-v8a only"

if [ -n "$REPLACE_APP" ]; then
  echo "removing the app from the device first (--replace-app): its game files and saves there go with it"
  "$ADB" uninstall "$PKG" || true
fi
echo "installing the app ..."
if ! out=$("$ADB" install -r "$(winp "$APK")" 2>&1); then
  printf '%s\n' "$out"
  case $out in
    *INSTALL_FAILED_UPDATE_INCOMPATIBLE*)
      failc android_other_key "the device has this app from another computer's build (each computer signs with its own key).
       To keep the saves on the device, copy them off first (docs/ANDROID.md, Run), then remove the app
       (\"$ADB\" uninstall $PKG -- that deletes its game files and saves on the device) and run this again." ;;
    *INSTALL_FAILED_INSUFFICIENT_STORAGE*) failc android_storage "the device is out of space: the app needs 0.4 GB and the game files 8 GB" ;;
    *) failc android_install "the app could not be installed (the lines above say why)" ;;
  esac
fi
ds_step install done
# The app's own folder exists once it has been installed; the game files go there.
ds_step copy start
ds_copy_watch_start copy "$DES_ROOT/game"
"$here/push_game.sh" || failc android_copy "the game files were not copied (see the lines above). Run this again to continue."
ds_copy_watch_stop
ds_step copy done
if [ -n "$BOSSRUSH" ]; then
  step "Boss rush"
  ds_step bossrush start
  if DES_PY="$PY" "$here/push_bossrush.sh"; then
    ds_step bossrush done
  else
    echo "warning: boss rush's files were not made or copied (see above). The normal game is ready; \"Boss rush\" stays greyed out." >&2
    ds_msg "boss rush's files were not copied: the game itself is ready" warn
    ds_step bossrush skip "not copied"
  fi
else
  ds_step bossrush skip "not wanted"
fi

tidy
echo
echo "Done. Open \"Demon's Souls (ps3recomp)\" on the device: choose the frame rate and the game, then PLAY."
echo "After an update of this folder (git pull + the normal setup), run this again."
