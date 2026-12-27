#!/bin/bash
# The AppImage started a second time (docs/NOTES.md 489): its tools must be at the same path although it is mounted
# somewhere else, and a build folder configured the first time must still work. No game files needed.
#   linux/appimage/test_second_start.sh DemonsSoulsRecomp-Setup-x86_64.AppImage
set -euo pipefail
img=$(readlink -f "$1")
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
cd "$t"
"$img" --appimage-extract >/dev/null
mv squashfs-root mount1; cp -a mount1 mount2
mkdir toy   # needs no compiler: SteamOS has none
cat > toy/CMakeLists.txt <<'EOF'
cmake_minimum_required(VERSION 3.20)
project(toy NONE)
add_custom_command(OUTPUT made COMMAND ${CMAKE_COMMAND} -E touch made)
add_custom_target(toy ALL DEPENDS made)
EOF

start() {   # what AppRun does before a build, then the build with the tools it hands to setup/build.py
  local m=$t/$1 py kit
  py=$(ls "$m"/opt/python3.*/bin/python3.?? | head -n 1)
  "$py" -I "$m/usr/share/demons-souls-recomp/setup/kit_copy.py" files "$m/usr/share/demons-souls-recomp" "$t/data"
  kit=$("$py" -I "$m/usr/share/demons-souls-recomp/setup/kit_copy.py" tools "$m" "$t/data/deps/kit")
  echo "$kit" >> kits
  rm -rf "$m"      # the mount is gone when that start ends; nothing below may need it
  py=$(ls "$kit"/opt/python3.*/bin/python3.?? | head -n 1)
  "$kit/usr/lib/llvm/bin/clang-cl" --version | head -n 1
  "$py" - "$t/data/setup" "$t/toy" "$t/out" <<'EOF'
import os, subprocess, sys
sys.path.insert(0, sys.argv[1])
import build
cmake, ninja = build.pip_tool('cmake'), build.pip_tool('ninja')
cfg = [cmake, sys.argv[3]]
if not os.path.exists(os.path.join(sys.argv[3], 'build.ninja')):
    cfg = [cmake, '-S', sys.argv[2], '-B', sys.argv[3], '-G', 'Ninja', '-DCMAKE_MAKE_PROGRAM=' + ninja]
subprocess.run(cfg, check=True, stdout=subprocess.DEVNULL)
assert build.lost_tool(os.path.join(sys.argv[3], 'CMakeCache.txt')) is None
print(subprocess.run([ninja, '-C', sys.argv[3]], check=True, capture_output=True, text=True).stdout.strip().splitlines()[-1])
EOF
}
start mount1
find data/project -type f -printf '%p %T@\n' | sort > dates1
start mount2 | tee second
find data/project -type f -printf '%p %T@\n' | sort > dates2
[ "$(sort -u kits | wc -l)" = 1 ] || { echo "the tools' path changed:"; cat kits; exit 1; }
cmp dates1 dates2 || { echo "files that did not change were written again"; exit 1; }
grep -q 'no work to do' second || { echo "the second start compiled again"; exit 1; }
echo "second start: ok"
