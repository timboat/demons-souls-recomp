#!/bin/bash
# Cross-builds the game as an arm64-v8a Android shared library (libmain.so) with the NDK: the same cmake
# line as linux/native/build.sh's build step, plus the NDK toolchain. Needs the game lifted first
# (linux/native/build.sh venv game decrypt toolkit lift; on macOS mac/rebuild.sh with the same steps) and
# SDL2 + glslang built for arm64-v8a into one prefix (android/build_deps.sh). Runs on Linux, macOS and
# Windows (Git Bash): android/env.sh.
#
#   android/build_so.sh            configure + build -> port/build_android/libmain.so
#
# Environment:
#   ANDROID_HOME, ANDROID_NDK, DES_ANDROID_PREFIX   the SDK, the NDK, the SDL2 + glslang prefix: android/env.sh
#   DES_BUILD     the build folder (default port/build_android)
#   JOBS          parallel compile jobs (ninja's -j)
#   DES_PPU_O2_UNITS  the ppu_recomp_NNN.cpp units built at -O2, e.g. "013;014;023" (default: project/CMakeLists.txt's; the units of DS_PPU_ANDROID_O2 come on top)
#   DES_PGO=<file>    an llvm-profdata profile to optimize with (-fprofile-use), as linux/native/build.sh.
#                     Default: port/pgo/android.profdata when it exists (DES_PGO=0: none)
#   DES_PGO_GEN=1     an instrumented build that records a profile on the device (docs/ANDROID.md); use it
#                     with its own DES_BUILD. Not for playing: it is slower
#   DES_SPU_RZ=only|check|0   SPU floats with the CPU at round toward zero (NOTES fix 443). only (default): no other form
#                     is in the build; check: also compares every 7th op with the exact form while playing (slow, for a
#                     test); 0: both forms, SPU_FLOAT_RZ=1 in des.ini picks this one (as before)
#   DES_SPU_LEAN=0    the SPU helpers' long arm64 forms (spu_helpers.h SPU_NEON_FULL), as before the short ones
#   DES_SPU_DIAG=1    keep the SPU local store's debug probes in the lifted code (NOTES fix 442)
#   DES_LIFT_OPT=0    build from the lifter's output as it is, not tools/lift_opt.py's rewrite of it (default: the
#                     rewrite, as linux/native/build.sh; NOTES fix 240). A PGO profile made without it does not match
#   DES_LIFT_OPT_PASSES=a,b,...  the rewrite's passes (default: all of them). Passed every time, so a build folder
#                     configured before a pass was added still gets it (a cached CMake value would not)
set -eo pipefail
here=$(cd "$(dirname "$0")" && pwd)
DES_ROOT=$(cd "$here/.." && pwd)
. "$here/env.sh"
DES_BUILD=${DES_BUILD:-$DES_ROOT/port/build_android}
fail() { echo "ERROR: $*" >&2; exit 1; }
[ -f "$NDK/build/cmake/android.toolchain.cmake" ] || fail "no NDK at '$NDK' (ANDROID_NDK)"
[ -f "$PREFIX/lib/libSDL2.so" ] || fail "no SDL2 for arm64 in $PREFIX: run android/build_deps.sh"
[ -f "$DES_ROOT/port/.lifted" ] || fail "nothing lifted yet: $DES_LIFT_HINT"

# No -march, no AVX2, no LTO. -ffp-contract=off: arm64 would fuse a multiply and an add the game does
# separately (the lifted PPU code has it already; this covers the SPU code and the runtime too).
flags="-ffp-contract=off"
lflags=
[ -z "${DES_PGO:-}" ] && [ -f "$DES_ROOT/port/pgo/android.profdata" ] && DES_PGO=$DES_ROOT/port/pgo/android.profdata
[ "${DES_PGO:-}" = 0 ] && DES_PGO=
if [ -n "${DES_PGO_GEN:-}" ]; then
  flags="$flags -fprofile-instr-generate -DDES_PGO_GEN=1"; lflags="-fprofile-instr-generate"
elif [ -n "${DES_PGO:-}" ]; then
  [ -f "$DES_PGO" ] || fail "DES_PGO=$DES_PGO: no such profile"
  # Git Bash: the NDK's clang is a Windows program and cannot open a /c/... path in a flag (NOTES fix 240).
  command -v cygpath >/dev/null 2>&1 && DES_PGO=$(cygpath -m "$DES_PGO")
  flags="$flags -fprofile-use=$DES_PGO -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date -Wno-backend-plugin"
fi
o2=; [ -n "${DES_PPU_O2_UNITS:-}" ] && o2="-DDS_PPU_O2_UNITS=$DES_PPU_O2_UNITS"
case "${DES_SPU_RZ:-only}" in
  0) rzo=OFF rzc=OFF;; only) rzo=ON rzc=OFF;; check) rzo=OFF rzc=ON;;
  *) fail "DES_SPU_RZ=$DES_SPU_RZ: only, check or 0";;
esac
# pkg-config sees only the arm64 prefix: on a Mac with Homebrew's spirv-cross the SDK's CMakeLists found the host's
# library and the link failed. The -U drop a host hit cached by an older configure (pull request 79, NOTES 504).
export PKG_CONFIG_LIBDIR="$PREFIX/lib/pkgconfig:$PREFIX/share/pkgconfig" PKG_CONFIG_PATH=
cmake -U 'SPVC*' -U 'pkgcfg_lib_SPVC*' -U '__pkg_config_*SPVC*' -S "$DES_ROOT/project" -B "$DES_BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Fast \
      -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
      -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=29 \
      -DCMAKE_PREFIX_PATH="$PREFIX" -DCMAKE_FIND_ROOT_PATH="$PREFIX" \
      -DCMAKE_C_FLAGS="$flags" -DCMAKE_CXX_FLAGS="$flags" \
      -DCMAKE_SHARED_LINKER_FLAGS="$lflags" ${o2:+"$o2"} \
      -DDS_LIFT_OPT=$([ "${DES_LIFT_OPT:-1}" = 0 ] && echo OFF || echo ON) \
      -DDS_LIFT_OPT_PASSES="${DES_LIFT_OPT_PASSES:-drain,mem,so,cs,cr,noalias,vscr,vbyte,vsse,nan,tail}" \
      -DDS_SPU_RZ_ONLY=$rzo -DDS_SPU_RZ_CHECK=$rzc \
      -DDS_SPU_LEAN=$([ "${DES_SPU_LEAN:-1}" = 0 ] && echo OFF || echo ON) \
      -DDS_SPU_LS_NODIAG=$([ "${DES_SPU_DIAG:-0}" = 1 ] && echo OFF || echo ON) \
      -DDS_AVX2=OFF -DDS_BOOT_HARNESS=ON -DPS3RECOMP_BUILD_TESTS=OFF \
      -DPS3RECOMP_FFMPEG_RUNTIME=OFF -DPS3RECOMP_RSX_VULKAN=ON \
      -DPS3RECOMP_DIR="$DES_ROOT/deps/ps3recomp" -DRECOMP_DIR="$DES_ROOT/port/recompiled" \
      -DSPU_DIR="$DES_ROOT/port/spu" ||
  fail "cmake could not configure the Android build (see the lines above)"
jobs=; [ -n "${JOBS:-}" ] && jobs="-j $JOBS"
# shellcheck disable=SC2086
ninja -C "$DES_BUILD" $jobs DemonsSoulsRecomp || fail "the build failed (see the lines above)"
[ -f "$DES_BUILD/libmain.so" ] || fail "the build ended without $DES_BUILD/libmain.so"
echo "built: $DES_BUILD/libmain.so ($(du -h "$DES_BUILD/libmain.so" | cut -f1))"
