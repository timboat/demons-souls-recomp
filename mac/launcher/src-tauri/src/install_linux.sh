#!/bin/bash
# "Install the game" on Linux: the native (Vulkan) build from the player's own disc image. The
# launcher runs this (lib.rs start_install, install.rs command) in its own process group and reads the
# "==> <step>" lines for its progress bar. The work is the repository's linux/native/build.sh (deps
# venv game decrypt toolkit lift build); this only gets the sources first when there is no checkout.
# Pressing Install again after a failure or a Cancel continues where it stopped.
#
# Inputs (environment): DES_SRC, DES_SOURCES_URL, DES_SOURCES_BRANCH, DES_ISO, DES_KEY, DES_UPDATE, JOBS
# (as install.zsh, the macOS one).
set -e
: "${DES_SRC:?}" "${DES_SOURCES_URL:?}" "${DES_SOURCES_BRANCH:?}"
say() { printf '==> %s\n' "$*"; }
fail() { printf 'ERROR: %s\n' "$*"; exit 1; }

say "sources (the port's sources)"
if [ ! -f "$DES_SRC/linux/native/build.sh" ]; then
    command -v git >/dev/null || fail "git is missing: install it with your distribution's package manager"
    if [ -d "$DES_SRC/.git" ]; then
        git -C "$DES_SRC" pull --ff-only || fail "could not update the sources in $DES_SRC (git pull)"
    elif [ -e "$DES_SRC" ] && [ -n "$(ls -A "$DES_SRC" 2>/dev/null)" ]; then
        fail "$DES_SRC is there but is not a checkout of the sources: move it away and press Install again"
    else
        mkdir -p "$(dirname "$DES_SRC")"
        rm -rf "$DES_SRC.partial"
        printf '  git clone --branch %s %s\n' "$DES_SOURCES_BRANCH" "$DES_SOURCES_URL"
        git clone --branch "$DES_SOURCES_BRANCH" "$DES_SOURCES_URL" "$DES_SRC.partial" ||
            fail "could not download the sources from $DES_SOURCES_URL (no internet?)"
        rm -rf "$DES_SRC"
        mv "$DES_SRC.partial" "$DES_SRC"
    fi
    [ -f "$DES_SRC/linux/native/build.sh" ] ||
        fail "the sources ($DES_SOURCES_URL, branch $DES_SOURCES_BRANCH) have no linux/native/build.sh"
fi
printf '  %s (%s)\n' "$DES_SRC" "$(git -C "$DES_SRC" rev-parse --short HEAD 2>/dev/null || echo 'not a git checkout')"
cd "$DES_SRC"
exec /bin/bash linux/native/build.sh deps venv game decrypt toolkit lift build
