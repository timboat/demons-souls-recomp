#!/bin/bash
# Build the native Linux port (Vulkan, no Wine) from your own disc, step by step (docs/LINUX_NATIVE.md):
#
#   linux/native/build.sh [step ...]
#
# Steps, in order (default: all of them): deps venv game decrypt toolkit lift build
#
#   deps     checks the build tools: clang, lld, SDL2, glslang / SPIRV-Tools, the Vulkan headers (FFmpeg for
#            the movies: only a warning without it). CMake and Ninja come with the venv
#   venv     .venv from Python 3.10+ with setup/requirements.txt and pycryptodome (kept once complete). A
#            system Python without venv: the portable one in deps/python (get_python.sh), nothing installed
#   game     your disc image (DES_ISO; DES_KEY for a Redump image) -> game/ (mac/setup_steps.py game).
#            Skipped once game/ is extracted, so the image is needed only then
#   decrypt  EBOOT.BIN -> EBOOT.elf without RPCS3 (tools/fetch_keys.py + tools/decrypt_self.py, as on the
#            Mac), checked against setup/setup.py's EBOOT_ELF_SHA256 (DES_ANY_EBOOT=1: a warning only)
#   toolkit  deps/ps3recomp at the tested commit with patches/ps3recomp-local.patch
#   lift     the recompiled PPU and SPU code (port/recompiled, port/spu) and patches/lifted-code.patch
#   build    cmake (Ninja, clang, Vulkan) + ninja -> port/build_linux/DemonsSoulsRecomp; incremental. Then
#            setup/cleanup.py deletes what only the setup needed (docs/NOTES.md fix 242; DS_KEEP_SETUP_TOOLS=1: not)
#
# Each step prints "==> <step>" first (the launcher's progress reads them) and "==> done" at the end.
# Everything it writes (game/, port/, deps/, .venv/) is game-derived or fetched, and .gitignore'd.
#
# Environment:
#   DES_ISO, DES_KEY  your disc image and (Redump) disc key, as for mac/rebuild.sh
#   DES_KEYS          the key file decrypt writes (default ~/.local/share/demons-souls-recomp/keys/self_keys.txt)
#   DES_BUILD         the build folder (default port/build_linux)
#   DES_LTO=1         ThinLTO across the whole program (Steam Deck, Boletaria: +3.5% on top of PGO; a longer
#                     link). Changing it reconfigures the build folder, which then rebuilds everything
#   DES_PGO=<file>    an llvm-profdata profile to optimize with (-fprofile-use); see docs/LINUX_NATIVE.md.
#                     Default: port/pgo/des.profdata when it exists (DES_PGO=0: none)
#   DES_LIFT_OPT=0    build from the lifter's output as it is, not tools/lift_opt.py's rewrite of it (default: the
#                     rewrite; see that script's header). Changing it reconfigures the build folder, which rebuilds
#   DES_MARCH=0       build for plain x86-64 + AVX2 instead of x86-64-v3 (used when the CPU has all of v3)
#   DES_DISTROBOX=<name>  the distrobox container the build step compiles in. On SteamOS (no compiler on the
#                     host, and an older glibc than a current toolchain builds for) the default is "des-build"
#                     when that container exists; the game then also runs inside it (linux/native/play.sh)
#   JOBS              parallel compile jobs (ninja's -j; default: ninja's own)
#   PY                the Python 3.10+ the venv is made from (default: deps/python when there is one, else the
#                     newest python3.1x on PATH, else a portable one fetched into deps/python)
set -eo pipefail
here=$(cd "$(dirname "$0")" && pwd)
DES_ROOT=$(cd "$here/../.." && pwd)
cd "$DES_ROOT"
DES_VENV=${DES_VENV:-$DES_ROOT/.venv}
DES_BUILD=${DES_BUILD:-$DES_ROOT/port/build_linux}
[ -z "${DES_PGO:-}" ] && [ -f "$DES_ROOT/port/pgo/des.profdata" ] && DES_PGO=$DES_ROOT/port/pgo/des.profdata
[ "${DES_PGO:-}" = 0 ] && DES_PGO=
DES_KEYS=${DES_KEYS:-${XDG_DATA_HOME:-$HOME/.local/share}/demons-souls-recomp/keys/self_keys.txt}
DES_USRDIR=$DES_ROOT/game/PS3_GAME/USRDIR
DES_ELF=$DES_USRDIR/EBOOT.elf
VPY=$DES_VENV/bin/python
export PIP_NO_CACHE_DIR=1
[ -z "${PY:-}" ] && [ -x "$DES_ROOT/deps/python/bin/python3" ] && PY=$DES_ROOT/deps/python/bin/python3
if [ -z "${PY:-}" ]; then
  for c in python3.14 python3.13 python3.12 python3.11 python3.10 python3; do
    command -v "$c" >/dev/null && { PY=$(command -v "$c"); break; }
  done
fi

ALL="deps venv game decrypt toolkit lift build"
steps=${*:-$ALL}
for s in $steps; do
  case " $ALL " in *" $s "*) ;; *) echo "unknown step '$s' ($ALL)" >&2; exit 2 ;; esac
done

say() { echo "==> $*"; }
fail() { echo "ERROR: $*"; exit 1; }
need_venv() { [ -x "$VPY" ] || fail "no Python environment in $DES_VENV yet: run the venv step first"; }
in_container() { [ -f /run/.containerenv ] || [ -f /.dockerenv ] || [ -n "${CONTAINER_ID:-}" ]; }

# The container the compile runs in, if any: none inside one already, DES_DISTROBOX if given, else des-build
# on a host without clang (SteamOS) when distrobox has it.
BOX=
if ! in_container; then
  if [ -n "${DES_DISTROBOX:-}" ]; then BOX=$DES_DISTROBOX
  elif ! command -v clang >/dev/null && command -v distrobox >/dev/null &&
       distrobox list 2>/dev/null | awk -F'|' '{gsub(/ /,"",$2); print $2}' | grep -qx des-build; then BOX=des-build
  fi
fi

# An update by the updater of v2026.12.17 or older leaves new scripts without the right to run (docs/NOTES.md 489).
chmod +x "$here"/*.sh "$here"/launcher.py "$here"/installer.py "$DES_ROOT"/linux/*.sh 2>/dev/null || true

# The folder with FFmpeg's headers (the movies), or nothing. Fedora has them in /usr/include/ffmpeg.
ffmpeg_dir() {
  local d
  for d in /usr/include /usr/local/include /usr/include/ffmpeg /usr/include/*-linux-gnu; do
    [ -f "$d/libavcodec/avcodec.h" ] && { echo "$d"; return 0; }
  done
  return 0
}

# sha256 of every source ninja compares by date (patches/ are compared by content already, setup/patch_sync.py)
source_sums() { (cd "$DES_ROOT" && find project tools/lift_opt.py -type f -exec sha256sum {} + | sort -k 2); }

for s in $steps; do
  case $s in
  deps)
    say "deps (the build tools)"
    if [ -n "$BOX" ]; then
      echo "  the compile runs in the distrobox container '$BOX'; checking the tools there"
      distrobox enter "$BOX" -- env DES_DISTROBOX= bash "$here/build.sh" deps | grep --line-buffered -v '^==> ' || exit 1
    else
      missing=
      for t in clang clang++ ld.lld glslangValidator; do command -v "$t" >/dev/null || missing="$missing $t"; done
      for h in vulkan/vulkan.h SDL2/SDL.h glslang/Public/ShaderLang.h spirv-tools/libspirv.h; do
        found=
        for inc in /usr/include /usr/local/include; do [ -f "$inc/$h" ] && found=1; done
        [ -n "$found" ] || missing="$missing <$h>"
      done
      # rsx_vulkan_gpl.h needs headers from 1.3.210 on (Ubuntu 22.04 has 1.3.204, and a glslang too old for the shaders)
      for inc in /usr/include /usr/local/include; do
        [ -f "$inc/vulkan/vulkan_core.h" ] && ! grep -q VK_EXT_graphics_pipeline_library "$inc/vulkan/vulkan_core.h" &&
          fail "the Vulkan headers in $inc are too old (1.3.210 or newer is needed): this needs Ubuntu 24.04, Debian 12 or
  newer, or the build container (docs/LINUX_NATIVE.md)."
      done
      if [ -n "$missing" ]; then
        fail "missing:$missing. Arch: sudo pacman -S clang lld sdl2 glslang spirv-tools vulkan-headers ffmpeg git
  Debian / Ubuntu: sudo apt install clang lld libsdl2-dev glslang-dev glslang-tools spirv-tools libvulkan-dev libavcodec-dev git
  Fedora: sudo dnf install clang lld SDL2-devel glslang-devel spirv-tools-devel vulkan-loader-devel ffmpeg-free-devel git
  (with RPM Fusion's FFmpeg: ffmpeg-devel instead of ffmpeg-free-devel)
  (CMake, Ninja and Python come portable into this folder.) On SteamOS: make the build container once
  (docs/LINUX_NATIVE.md) and run this again."
      fi
      [ -n "$(ffmpeg_dir)" ] ||
        echo "  no FFmpeg headers (libavcodec): the game runs, but its movies are skipped"
      echo "  $(clang --version | head -n 1)${PY:+, $($PY --version 2>&1)} (CMake and Ninja: the venv step)"
    fi ;;
  venv)
    say "venv (the Python environment)"
    # no Python 3.10+, or one without venv (Debian's python3-venv): the portable one, nothing installed
    if [ -z "$PY" ] || ! "$PY" -c 'import sys, venv, ensurepip; assert sys.version_info >= (3, 10)' >/dev/null 2>&1; then
      PY=$(bash "$here/get_python.sh" "$DES_ROOT") || fail "no Python 3.10 or newer with venv, and the portable one could not be downloaded"
    fi
    req=$(sha256sum setup/requirements.txt | cut -c1-16)
    # (a moved folder: cmake and ninja in the environment still start with the old path of Python)
    if [ -x "$DES_VENV/bin/cmake" ] && ! "$DES_VENV/bin/cmake" --version >/dev/null 2>&1; then rm -rf "$DES_VENV"; fi
    if [ "$(cat "$DES_VENV/.des-ready" 2>/dev/null)" != "$req" ] ||
       ! "$VPY" -c 'import sys, Crypto, cryptography; assert sys.version_info >= (3, 10)' >/dev/null 2>&1; then
      # (a system Python update -- SteamOS 3.13 -> 3.14 -- leaves the old environment without pip: make it anew)
      if ! "$VPY" -c 'import sys; assert sys.version_info >= (3, 10)' >/dev/null 2>&1 ||
         ! "$VPY" -m pip --version >/dev/null 2>&1; then
        rm -rf "$DES_VENV"
        "$PY" -m venv "$DES_VENV" || fail "could not make the Python environment in $DES_VENV"
      fi
      "$VPY" -m pip install --quiet --no-cache-dir --disable-pip-version-check -r setup/requirements.txt pycryptodome ||
        fail "could not install the Python packages (pip). Check the internet connection and run this again."
      echo "$req" >"$DES_VENV/.des-ready"
    fi
    echo "  $("$VPY" --version 2>&1) in $DES_VENV" ;;
  game)
    say "game (the game files from your disc image)"
    need_venv
    "$VPY" -u "$DES_ROOT/mac/setup_steps.py" game "${DES_ISO:-}" --key "${DES_KEY:-}" ;;
  decrypt)
    say "decrypt (EBOOT.BIN -> EBOOT.elf)"
    need_venv
    if [ ! -f "$DES_ELF" ]; then
      [ -f "$DES_USRDIR/EBOOT.BIN" ] || fail "no game/PS3_GAME/USRDIR/EBOOT.BIN: run the game step first"
      keys=$("$VPY" "$DES_ROOT/tools/fetch_keys.py" --out "$DES_KEYS") ||
        fail "could not get the decryption keys (they are downloaded once from RPCS3's source on GitHub). Check the internet connection and run this again."
      rm -f "$DES_ELF.partial"
      "$VPY" "$DES_ROOT/tools/decrypt_self.py" "$DES_USRDIR/EBOOT.BIN" -o "$DES_ELF.partial" --keys "$keys" ||
        { rm -f "$DES_ELF.partial"; fail "could not decrypt game/PS3_GAME/USRDIR/EBOOT.BIN (is it Demon's Souls, BLUS-30443 or BLES-00932?)"; }
      mv "$DES_ELF.partial" "$DES_ELF"
    fi
    "$VPY" "$DES_ROOT/mac/setup_steps.py" check-elf ${DES_ANY_EBOOT:+--any} ;;
  toolkit)
    say "toolkit (ps3recomp at the tested commit, with this port's patch)"
    need_venv
    command -v git >/dev/null || fail "git is missing"
    "$VPY" -u "$DES_ROOT/mac/setup_steps.py" toolkit ;;
  lift)
    say "lift (the game's PPU and SPU code to C/C++)"
    need_venv
    "$VPY" -u "$DES_ROOT/mac/setup_steps.py" lift ;;
  build)
    say "build (cmake + ninja: ${DES_BUILD#$DES_ROOT/})"
    [ -f "$DES_ROOT/port/.lifted" ] || fail "nothing lifted yet (port/recompiled): run the lift step first"
    mkdir -p "$DES_ROOT/hdd0" "$DES_ROOT/hdd1" "$DES_ROOT/no_flash" "$DES_ROOT/logs"
    if [ -n "$BOX" ]; then
      echo "  compiling in the distrobox container '$BOX'"
      distrobox enter "$BOX" -- env DES_DISTROBOX= DES_BUILD="$DES_BUILD" DES_LTO="${DES_LTO:-}" DES_PGO="${DES_PGO:-}" DES_PGO_GEN="${DES_PGO_GEN:-}" DES_LIFT_OPT="${DES_LIFT_OPT:-}" \
        JOBS="${JOBS:-}" DES_NESTED=1 bash "$here/build.sh" build | grep --line-buffered -v '^==> ' || exit 1
      echo "$BOX" >"$DES_BUILD/.distrobox"
    else
      command -v clang >/dev/null || fail "clang is missing: run the deps step for what to install"
      # CMake and Ninja: the venv's (setup/requirements.txt), after anything on PATH
      case ":$PATH:" in *":$DES_VENV/bin:"*) ;; *) PATH="$PATH:$DES_VENV/bin" ;; esac
      command -v cmake >/dev/null && command -v ninja >/dev/null || fail "cmake / ninja missing: run the venv step"
      flags=
      lflags="-fuse-ld=lld"
      if [ "${DES_LTO:-0}" = 1 ]; then
        flags="-flto=thin"
        lflags="$lflags -flto=thin -Wl,--thinlto-cache-dir=$DES_BUILD/ltocache"
      fi
      if [ -n "${DES_PGO:-}" ]; then
        [ -f "$DES_PGO" ] || fail "DES_PGO=$DES_PGO: no such profile"
        flags="$flags -fprofile-use=$DES_PGO -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date -Wno-backend-plugin"
      fi
      # DES_PGO_GEN=<dir>: an instrumented build that records a profile (run it with
      # LLVM_PROFILE_FILE="<dir>/%m%c.profraw", the %c writes it continuously so even a killed game keeps it, then
      # llvm-profdata merge -o port/pgo/des.profdata <dir>/*.profraw). Not for playing: it is slower.
      if [ -n "${DES_PGO_GEN:-}" ]; then
        flags="$flags -fprofile-instr-generate"; lflags="$lflags -fprofile-instr-generate"
      fi
      # DS_AVX2: the SPU and VMX helpers' AVX2 / FMA paths, on CPUs that have them (every x86-64 since ~2013;
      # the Steam Deck's too). DES_AVX2=0 builds for an older CPU.
      avx=ON; [ "${DES_AVX2:-1}" = 0 ] && avx=OFF
      grep -q '^flags' /proc/cpuinfo && ! grep -qw avx2 /proc/cpuinfo && avx=OFF
      # x86-64-v3 (BMI2 shifts, LZCNT, MOVBE, ...) on a CPU that has all of it -- every AVX2 CPU in practice:
      # +3.7% in Boletaria on the Deck. -ffp-contract=off keeps FMA from fusing a multiply and an add the
      # game does separately (the PPU code already had it; this covers the SPU code too). DES_MARCH=0: off.
      if [ "$avx" = ON ] && [ "${DES_MARCH:-1}" != 0 ]; then
        v3=1; for f in avx2 bmi1 bmi2 f16c fma abm movbe; do grep -qw "$f" /proc/cpuinfo || v3=0; done
        [ "$v3" = 1 ] && flags="$flags -march=x86-64-v3 -ffp-contract=off"
      fi
      # CMake refuses a build folder that was made at another place (the game's folder was moved or renamed)
      was=$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$DES_BUILD/CMakeCache.txt" 2>/dev/null || true)
      if [ -n "$was" ] && [ "$was" != "$DES_ROOT/project" ]; then
        echo "  this folder was moved ($was before): everything compiles once more"
        rm -rf "$DES_BUILD/CMakeCache.txt" "$DES_BUILD/CMakeFiles"
      fi
      # ninja goes by dates, and a release ZIP dates its files a day back: a source whose contents are not those of
      # the last build gets today's date. No record of that build in a ZIP copy: all of them, once
      if [ -f "$DES_BUILD/.sources" ]; then
        source_sums | { grep -vxFf "$DES_BUILD/.sources" || true; } | cut -c67- | while IFS= read -r f; do touch "$f"; done
      elif [ -f "$DES_ROOT/VERSION" ]; then
        source_sums | cut -c67- | while IFS= read -r f; do touch "$f"; done
      fi
      ff=$(ffmpeg_dir)
      cmake -S "$DES_ROOT/project" -B "$DES_BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Fast \
            -DCMAKE_C_COMPILER="$(command -v clang)" -DCMAKE_CXX_COMPILER="$(command -v clang++)" \
            -DCMAKE_C_FLAGS="$flags" -DCMAKE_CXX_FLAGS="$flags" -DCMAKE_EXE_LINKER_FLAGS="$lflags" \
            -DDS_LIFT_OPT=$([ "${DES_LIFT_OPT:-1}" = 0 ] && echo OFF || echo ON) \
            -DDS_AVX2=$avx -DDS_BOOT_HARNESS=ON -DPS3RECOMP_BUILD_TESTS=OFF \
            -DPS3RECOMP_FFMPEG_RUNTIME=$([ -n "$ff" ] && echo ON || echo OFF) ${ff:+-DPS3RECOMP_FFMPEG_INCLUDE_DIR="$ff"} \
            -DPS3RECOMP_RSX_VULKAN=ON \
            -DPS3RECOMP_DIR="$DES_ROOT/deps/ps3recomp" -DRECOMP_DIR="$DES_ROOT/port/recompiled" \
            -DSPU_DIR="$DES_ROOT/port/spu" ||
        fail "cmake could not configure the build (see the lines above)"
      # ninja's own choice is the CPU's threads + 2. With little memory for that: one job per 1.5 GB, at least 2
      # (the Steam Deck's 16 GB keep its 10 jobs)
      jobs=; n=$(( $(nproc) + 2 ))
      if [ -n "${JOBS:-}" ] && [ "$JOBS" != 0 ]; then jobs="-j $JOBS"
      else
        fit=$(awk '/^MemTotal:/ {print int($2 / 1024 / 1024 / 1.5 + 0.5)}' /proc/meminfo 2>/dev/null || true)
        [ -n "$fit" ] && [ "$fit" -lt 2 ] && fit=2
        if [ -n "$fit" ] && [ "$fit" -lt "$n" ]; then
          jobs="-j $fit"; echo "  $fit compile jobs at a time, because of this PC's memory (JOBS=<n> sets another number)"
        fi
      fi
      # shellcheck disable=SC2086
      ninja -C "$DES_BUILD" $jobs DemonsSoulsRecomp ||
        fail "the build failed (see the lines above). If a compiler was killed, the memory was full: run it again with JOBS=2"
      [ -x "$DES_BUILD/DemonsSoulsRecomp" ] || fail "the build ended without $DES_BUILD/DemonsSoulsRecomp"
      source_sums >"$DES_BUILD/.sources"
      in_container || rm -f "$DES_BUILD/.distrobox"
      echo "  built: $DES_BUILD/DemonsSoulsRecomp"
    fi
    if [ -z "${DES_NESTED:-}" ]; then
      # What this build was made from: play.sh and the launcher compare it and say when an update is not built yet
      mkdir -p "$DES_BUILD/built"
      cp "$DES_ROOT"/patches/ps3recomp-local.patch "$DES_ROOT"/patches/lifted-code*.patch "$DES_BUILD/built/"
      updated=; if [ -f "$DES_ROOT/port/.update_pending" ]; then updated=1; fi
      rm -f "$DES_ROOT/port/.update_pending" "$DES_ROOT/update_pending.txt"   # the second one is setup/run.py's
    fi
    # The keyboard / mouse button icons, from this copy of the game (NOTES fixes 91, 134). Never stops the
    # build: without them the game shows the PS3 buttons.
    if [ -z "${DES_NESTED:-}" ] && [ -x "$VPY" ]; then
      "$VPY" "$DES_ROOT/tools/kbm_icons.py" "$DES_USRDIR" "$DES_ROOT/textures/kbm" --if-stale ||
        echo "  keyboard / mouse button icons not made; the game shows the PS3 buttons"
      # the mod menu's item list, from this copy of the game (setup/setup.py step_item_catalog does it on Windows)
      "$VPY" "$DES_ROOT/tools/make_item_catalog.py" --game "$DES_ROOT/game" \
        --gamedata "${PS3_GAMEDATA_ROOT:-$DES_ROOT/gamedata}" ||
        echo "  mod menu item list not made; its Items page stays empty, the game is not affected"
      # the launcher window's program (DemonsSoulsLauncher.AppImage), from the newest release: a git clone has none, and
      # git pull brings no newer one. Never stops the build: launcher.py has its own window.
      "$VPY" "$DES_ROOT/setup/update.py" --launcher ${updated:+--newest} || true
      # what only the setup needed goes; the compiler, the venv, deps/ps3recomp and port/ stay for updates
      "$VPY" "$DES_ROOT/setup/cleanup.py" || true
    fi ;;
  esac
done
say "done"
