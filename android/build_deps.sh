#!/bin/bash
# Builds SDL2 2.30.12 and glslang 15.4.0 for arm64-v8a (Android API 29) into one prefix, for
# android/build_so.sh. glslang without SPIRV-Tools (ENABLE_OPT=OFF): the Vulkan backend's shaders do not
# need its optimizer (rsx_shader_spirv.cpp). Sources are downloaded into deps/android/src (beside the SDK:
# android/env.sh), which setup/cleanup.py --android deletes once the prefix is built. Runs on Linux, macOS and
# Windows (Git Bash): android/env.sh.
#
# Then libadrenotools (BSD-2-Clause, docs/third_party), which loads a graphics driver the player chose on Adreno
# devices (NOTES fix 365): two sources pinned by commit and sha256, built as libraries of their own for the APK. The
# game does without it: when it cannot be fetched or built, the APK only lacks that option. Not in Termux, where no
# APK is built.
#
#   android/build_deps.sh
#
# DES_SDL_ONLY=1: no glslang. DES_ADRENOTOOLS_ONLY=1: only libadrenotools, and its failure is this script's.
# Environment: android/env.sh (ANDROID_HOME, ANDROID_NDK, DES_ANDROID_PREFIX, DES_ANDROID_SRC). JOBS: parallel compile jobs,
# as in build_so.sh.
set -eo pipefail
here=$(cd "$(dirname "$0")" && pwd)
# In Termux on an Android device the compiler is Termux's own clang: no NDK and none of env.sh.
ON_DEVICE=; [ "$(uname -o 2>/dev/null)" = Android ] && ON_DEVICE=1
if [ -n "$ON_DEVICE" ]; then
  root=$(cd "$here/.." && pwd)
  SRC=${DES_ANDROID_SRC:-$root/deps/android/src}
  OUT=${DES_ANDROID_PREFIX:-$root/deps/android/prefix-arm64}
else
  . "$here/env.sh"
  SRC=$SRC_DIR
  OUT=$PREFIX
fi
JOBS_ARG=(${JOBS:+-j "$JOBS"})
SDL_V=2.30.12
GLSLANG_V=15.4.0
[ -n "$ON_DEVICE" ] || [ -f "$NDK/build/cmake/android.toolchain.cmake" ] || { echo "ERROR: no NDK at '$NDK' (ANDROID_NDK)" >&2; exit 1; }
mkdir -p "$SRC"
cd "$SRC"
# fetch <folder> <url>: <folder>.tar.gz downloaded (or already there) and unpacked. Each step is complete or not
# there at all, so a run that was stopped goes on cleanly.
fetch() {
  [ -f "$1/.unpacked" ] && return 0
  [ ! -f "$1.tar.gz" ] && [ -f "$1/CMakeLists.txt" ] && return 0   # unpacked by an earlier version of this script
  [ -f "$1.tar.gz" ] || { curl -fsSL --retry 3 -o "$1.tar.gz.part" "$2" && mv "$1.tar.gz.part" "$1.tar.gz"; }
  rm -rf "$1"
  tar -xzf "$1.tar.gz" || { rm -f "$1.tar.gz"; echo "ERROR: $1.tar.gz was damaged; run this again" >&2; return 1; }
  : > "$1/.unpacked"
}
# sha256 <file>
sha256() { if command -v sha256sum >/dev/null 2>&1; then sha256sum < "$1"; else shasum -a 256 < "$1"; fi | cut -d ' ' -f 1; }
# libadrenotools' last commit (2024-09-10) and the liblinkernsbypass commit it names as its submodule
ADT_C=8fae8ce254dfc1344527e05301e43f37dea2df80
ADT_SHA=ceffce971676d4cfdf348a082df06fc92a1dca6d95bea892a480d63f200961cb
LNB_C=aa3975893d83ef1bc84c321ec60c65fbf1287887
LNB_SHA=da1128c8aa771c4d24766b53a47822d0717baa5c536ca8491220402942b80638
# pinned <folder> <url> <sha256>: as fetch, and what was downloaded is that file or it is thrown away
pinned() {
  [ -f "$1/.unpacked" ] && return 0
  [ -f "$1.tar.gz" ] || { curl -fsSL --retry 3 -o "$1.tar.gz.part" "$2" && mv "$1.tar.gz.part" "$1.tar.gz"; } || return 1
  [ "$(sha256 "$1.tar.gz")" = "$3" ] || { rm -f "$1.tar.gz"; echo "$2 is not the file it should be (sha256)" >&2; return 1; }
  fetch "$1" "$2"
}
# Its failures are returned one by one: "set -e" does not work in a function whose result is tested.
adrenotools() {
  local s=libadrenotools-$ADT_C l=liblinkernsbypass-$LNB_C n
  pinned "$s" https://github.com/bylaws/libadrenotools/archive/$ADT_C.tar.gz $ADT_SHA || return 1
  pinned "$l" https://github.com/bylaws/liblinkernsbypass/archive/$LNB_C.tar.gz $LNB_SHA || return 1
  cp "$l"/*.cpp "$l"/*.h "$l"/CMakeLists.txt "$s/lib/linkernsbypass/" || return 1
  # libadrenotools.so and its hook libraries, each with its own copy of the C++ runtime (c++_static): the hooks are
  # loaded where the app's libraries cannot be seen
  # (CMAKE_ANDROID_ARCH_ABI: its CMakeLists.txt asks for it before the toolchain file has been read)
  cmake -S "$s" -B build-adrenotools "${X[@]}" -DCMAKE_ANDROID_ARCH_ABI=arm64-v8a -DANDROID_STL=c++_static \
        -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DBUILD_SHARED_LIBS=ON -DGEN_INSTALL_TARGET=ON || return 1
  ninja -C build-adrenotools ${JOBS_ARG[@]+"${JOBS_ARG[@]}"} install || return 1
  for n in adrenotools hook_impl main_hook; do [ -f "$OUT/lib/lib$n.so" ] || return 1; done
  echo "libadrenotools ${ADT_C:0:7} for arm64-v8a in $OUT"
}
[ -n "${DES_ADRENOTOOLS_ONLY:-}" ] || fetch SDL2-$SDL_V https://github.com/libsdl-org/SDL/releases/download/release-$SDL_V/SDL2-$SDL_V.tar.gz
# DES_SDL_ONLY=1: only SDL2 (the shell APK holds no glslang; the release workflow)
[ -n "${DES_SDL_ONLY:-}${DES_ADRENOTOOLS_ONLY:-}" ] || fetch glslang-$GLSLANG_V https://github.com/KhronosGroup/glslang/archive/refs/tags/$GLSLANG_V.tar.gz
X=(-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$OUT")
SDL_X=()
if [ -n "$ON_DEVICE" ]; then
  flags=--target=aarch64-linux-android29
  X+=(-DANDROID_NDK="$here/termux-ndk")   # the one NDK file SDL2 wants: android/termux-ndk
  # This libSDL2 is only linked against: at run time the APK's own is used. So libmain.so must ask for
  # "libSDL2.so" (Termux's cmake would give it a versioned soname), and SDL's OpenGL ES renderer is not needed.
  SDL_X=(-DSDL_OPENGLES=OFF -DCMAKE_PLATFORM_NO_VERSIONED_SONAME=ON)
  X+=(-DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_C_FLAGS=$flags -DCMAKE_CXX_FLAGS=$flags)
else
  X+=(-DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=29)
fi
[ -z "${DES_ADRENOTOOLS_ONLY:-}" ] || { adrenotools; exit; }
cmake -S SDL2-$SDL_V -B build-sdl "${X[@]}" -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TEST=OFF ${SDL_X[@]+"${SDL_X[@]}"}
ninja -C build-sdl ${JOBS_ARG[@]+"${JOBS_ARG[@]}"} install
[ -n "$ON_DEVICE" ] || adrenotools || echo "warning: no libadrenotools: the app cannot load a custom graphics driver" >&2
[ -z "${DES_SDL_ONLY:-}" ] || { echo "SDL2 $SDL_V for arm64-v8a in $OUT"; exit 0; }
cmake -S glslang-$GLSLANG_V -B build-glslang "${X[@]}" -DENABLE_OPT=OFF -DGLSLANG_TESTS=OFF \
      -DENABLE_GLSLANG_BINARIES=OFF -DBUILD_SHARED_LIBS=OFF -DCMAKE_POSITION_INDEPENDENT_CODE=ON
ninja -C build-glslang ${JOBS_ARG[@]+"${JOBS_ARG[@]}"} install
echo "SDL2 $SDL_V + glslang $GLSLANG_V for arm64-v8a in $OUT"
# The Java side of SDL (org.libsdl.app) in android/app/src/main/java is SDL2-$SDL_V/android-project's, unchanged.
