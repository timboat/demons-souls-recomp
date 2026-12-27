#!/usr/bin/env bash
# A portable Python 3.13 (python-build-standalone's install_only build, with Tk) in <port>/deps/python, for the
# installer window (tkinter) and the build's .venv when the system's Python lacks them: nothing is installed
# system-wide, no password is asked for (docs/NOTES.md fix 242). Pinned release, checked against the sha256
# GitHub publishes for it. Prints the path of its python3 and exits 0; exits 1 (with the reason on stderr) when
# it cannot be had.
#
#   linux/native/get_python.sh [port folder]      (default: the checkout this script is in)
set -eo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
ROOT=${1:-$(cd "$here/../.." && pwd)}
REL=20261124
VER=3.13.18
case "$(uname -m)" in
  x86_64|amd64)  arch=x86_64;  sha=86ed5fcc8f99d3d85dad7336af68e914d9ce3559dc760dd6cf1f2d06df6601d5 ;;
  aarch64|arm64) arch=aarch64; sha=5f1318c691661c0d65368c4dbc13cde8cb87757252cbc0c2d6fd828a23b8a522 ;;
  *) echo "no portable Python for $(uname -m)" >&2; exit 1 ;;
esac
dest=$ROOT/deps/python
py=$dest/bin/python3
if [ -x "$py" ] && "$py" -c 'import tkinter, venv' 2>/dev/null; then
  echo "$py"; exit 0
fi
name="cpython-$VER+$REL-$arch-unknown-linux-gnu-install_only.tar.gz"
url="https://github.com/astral-sh/python-build-standalone/releases/download/$REL/${name/+/%2B}"
# curl, else wget, else the system's own Python (a fresh Ubuntu desktop has wget and Python, but no curl)
get() {
  if command -v curl >/dev/null; then curl -fL --retry 3 -o "$2" "$1" >&2
  elif command -v wget >/dev/null; then wget -O "$2" "$1" >&2
  elif command -v python3 >/dev/null; then
    python3 -c 'import sys, urllib.request; urllib.request.urlretrieve(sys.argv[1], sys.argv[2])' "$1" "$2" >&2
  else echo "curl or wget is needed for the download: install one of them and run this again" >&2; return 1; fi
}
echo "downloading a portable Python $VER (about 65 MB) into $dest; nothing is installed system-wide" >&2
mkdir -p "$ROOT/deps"
part=$dest.part
rm -rf "$part"; mkdir -p "$part"
get "$url" "$part/py.tar.gz" ||
  { rm -rf "$part"; echo "the download failed ($url). Check the internet connection and run this again." >&2; exit 1; }
echo "$sha  $part/py.tar.gz" | sha256sum -c --status - ||
  { rm -rf "$part"; echo "the portable Python does not match its checksum ($url)" >&2; exit 1; }
tar xzf "$part/py.tar.gz" -C "$part" && rm -f "$part/py.tar.gz"
[ -x "$part/python/bin/python3" ] || { rm -rf "$part"; echo "unexpected layout in $name" >&2; exit 1; }
rm -rf "$dest"; mv "$part/python" "$dest"; rm -rf "$part"
echo "$py"
