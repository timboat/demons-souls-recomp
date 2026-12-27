#!/usr/bin/env bash
# Demon's Souls native Linux build: the one-click installer window (linux/native/installer.py).
# When the system's Python has no Tk (tkinter), a portable Python with it is downloaded into deps/python
# (linux/native/get_python.sh): nothing is installed system-wide for it (docs/NOTES.md fix 242).
if (( EUID == 0 )); then
  printf 'Run the installer from your desktop session as your regular user: %q\n' "$0" >&2
  exit 1
fi

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
PY=${PY:-$(command -v python3 || true)}
if [ -z "$PY" ] || ! "$PY" -c 'import tkinter' 2>/dev/null; then
  echo "The installer window needs Python with Tk (tkinter), which this system's Python lacks."
  PY=$(bash "$here/get_python.sh") || { echo "Could not get a portable Python (the reason is above)."; exit 1; }
fi
exec "$PY" "$here/installer.py" "$@"
