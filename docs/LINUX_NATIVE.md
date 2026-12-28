# Native Linux build (Vulkan, no Proton) — experimental

The game built as a Linux program and drawn by ps3recomp's Vulkan backend, instead of the Windows build
through Proton (`linux/play.sh`, [LINUX.md](LINUX.md)). It skips Wine and the D3D12 → Vulkan translation,
and the Steam Deck gets more from its CPU.

**Status:** tested on the Steam Deck (RADV, SteamOS 3, built in an Arch distrobox) and on one PC with a GTX 980
(NVIDIA's driver). Other GPUs and distros should work but are untested. Not there yet compared with the Windows
build:

- texture packs and texture dumps, models, the frame-timing recorder
- custom frame rates (60, 30 and unlimited only)
- the F7, F8 and F9 keys: use the game's Settings menu (F2, or Select held), the launcher's Easy mode and God mode boxes, or start with `DES_MODMENU=1` and press F10
- keyboard and Xbox button icons: the game shows the PlayStation ones

The internal resolution (360p to 4x) and the window's shape (4:3, 16:10, ...) are in, see
[Resolution, window size and picture shape](#resolution-window-size-and-picture-shape); they were tested on one
PC (GTX 980, Wayland) and not yet on a Steam Deck.

## Steam Deck frame rates

Measured 2026-11-15: Steam Deck LCD ("Jupiter"), SteamOS 3.9.5, Mesa/RADV 26.2.7, on AC power,
started with `linux/native/play.sh` and its defaults (full screen 1280x800, GPU clock held at 800 MHz,
shaders compiled in the background, the shader caches warm from an earlier run). The scene is the start of
Boletarian Palace 1-1, the heaviest spot we know: 10 s walking in, then 140 s fighting the soldiers at the
gate. Frame times are the game's own presents (`HITCH_MS=1` logs every one).

| 150 s of play | Average | 1% low | 0.1% low | Median frame | 95th pct | 99th pct | Frames over 50 ms |
|---|---|---|---|---|---|---|---|
| 60 fps (default) | 47.9 fps | 14.7 fps | 7.0 fps | 20.3 ms | 26.4 ms | 31.8 ms | 40 |
| Unlimited | 47.8 fps | 15.2 fps | 8.2 fps | 20.4 ms | 27.2 ms | 31.7 ms | 40 |

- **Walking** (the 10 s before the fight): 49.5 fps average, 1% low 33.0 fps, no frame over 32 ms.
- **The cap isn't the limit here:** unlimited gives the same 48 fps, so this is what the Deck can do in this
  spot. The APU draws 15.0 W on average, the Deck's whole budget.
- **The lows** come from about 40 frames in 150 s, around one every 4 s, that take 50-230 ms during the fight (short
  hitches). Without them, 99% of frames are under 32 ms.
- **Game speed:** when frames run late the game runs slower instead of skipping ahead (0.97 of real time
  in this fight), so nothing jumps.
- **First launch** (empty shader caches, the same scene): 43.9 fps instead of 47.7 in the 5 s averages, and
  12 pauses of 200 ms or more in the fight instead of 4 (the longest 0.7 s). Each new shader is compiled once
  and kept, so this goes away after the first visit to an area.
- **Earlier builds**, in the same spot, uncapped: Proton (the Windows build) 34.5 fps, native 38.0 fps.

### Every world, at its archstone

The same settings, warped to each world's archstone in one run (the port's `DES_WARP_AT` test helper, god
mode). 50 s per stop: standing, a camera pan, a short walk, standing again. Second visit (shaders cached);
a run like this the first time gives about the same averages (within 1 fps) but 2-7 hitches of 50-360 ms per stop while the new
shaders compile.

| 50 s at the archstone | Average | 1% low | Median frame | 99th pct | Worst frame | Frames at 60 fps | APU power |
|---|---|---|---|---|---|---|---|
| The Nexus | 59.7 fps | 37.9 fps | 16.6 ms | 24.7 ms | 32 ms | 95% | 7.6 W |
| Boletarian Palace 1-1 | 56.1 fps | 34.4 fps | 17.4 ms | 27.6 ms | 32 ms | 87% | 15.0 W |
| Shrine of Storms | 59.8 fps | 38.1 fps | 16.5 ms | 24.8 ms | 29 ms | 95% | 8.4 W |
| Tower of Latria (first archstone) | 59.8 fps | 37.2 fps | 16.5 ms | 25.3 ms | 46 ms | 94% | 15.0 W |
| Tower of Latria (second archstone) | 55.1 fps | 34.5 fps | 17.8 ms | 26.9 ms | 45 ms | 83% | 13.6 W |
| Valley of Defilement | 59.7 fps | 37.0 fps | 16.5 ms | 25.2 ms | 34 ms | 94% | 9.4 W |
| Stonefang Tunnel | 59.8 fps | 37.6 fps | 16.5 ms | 25.2 ms | 31 ms | 96% | 7.0 W |

"Frames at 60 fps": frames shown within 20.8 ms (a 60 fps frame plus a quarter). No frame took 50 ms or more at
any stop. Five of the seven hold 60; Boletaria and Latria's second archstone, the two heaviest views on the tour,
run at 55-56 standing and walking; Boletaria drops to around 48 in a fight (above).

**Why the GPU clock is held:** with the automatic clock, the CPU takes the shared 15 W and the GPU sits at
200 MHz (`DES_GPU_CLOCK`, below).

## Install (one click)

Run these commands from a terminal in your desktop session as your regular user.

```sh
git clone https://github.com/timboat/demons-souls-recomp
cd demons-souls-recomp
linux/native/install.sh
```

It needs about 14 GB of free space, on a Steam Deck about 22 GB with the build container.

On a Steam Deck, install in desktop mode: the installer is worked with the pointer, not with the controller's
buttons (right trackpad and right trigger, or the touch screen; Steam + X opens the keyboard). *Find it...* opens the
Redump page of your disc and *Paste* puts the copied key in. The game and its launcher then work with the controller.

The installer window asks for your disc image (an .iso, a Redump .zip, or a dumped disc folder) and its
disc key; **Install** does the rest. The disc key is only for an
encrypted (Redump) image: copy the "Disc Key" line from
Redump's page for your disc ([the README lists them](../README.md#supported-discs); the window has a button for it). The
installer's steps:

- **The build tools:** missing ones are installed through your distribution's package manager after one
  password prompt (Arch, Debian / Ubuntu, Fedora families). On SteamOS, and on Bazzite, Silverblue and Kinoite,
  it makes the `des-build` container instead (below), or completes one that was left half made.
- **The build:** every step of `linux/native/build.sh`, with a checklist and a progress bar.
- **The menu entries:** they go in your applications menu, with an icon cut from your disc's artwork. The
  window then offers Play, the launcher, and **Add to Steam**.

Run it again after a failure or a Cancel: it continues where it stopped. `install.sh` first gets Tk for
Python if it is missing.

## Build (by hand)

You need clang + lld (17 or newer; tested with 23), cmake, ninja, SDL2, glslang, SPIRV-Tools, the Vulkan
headers, Python 3.10+ and git, and FFmpeg's development files for the movies. `linux/native/build.sh deps`
checks them and prints the install line for Arch, Debian / Ubuntu and Fedora.

```sh
linux/native/build.sh                         # every step (below); safe to run again
DES_ISO=/path/to/BLUS30443.iso linux/native/build.sh    # the first time: your disc image
DES_ISO=/path/to/image.iso DES_KEY=<32 hex digits or .dkey> linux/native/build.sh   # a Redump image
```

The steps are `deps venv game decrypt toolkit lift build` (`linux/native/build.sh build` runs only the
compile). The Asian and Japanese discs get their official update 1.04 in the `game` step (downloaded from
Sony's update server, or a `.pkg` in `updates/`; the installer window has a box for it): `DES_UPDATE=0` keeps
the disc's 1.00 and is remembered (`game/.no_update`), `DES_UPDATE=1` installs it after all. The game files come from your own disc image, the EBOOT is decrypted without RPCS3 (the keys are
downloaded once from RPCS3's source), and the build lands in `port/build_linux/DemonsSoulsRecomp`. A
checkout that already went through `linux/setup.sh` (the Proton build) has the game files and the lifted
code; only `build` is new then. The first build takes about an hour on a Steam Deck, less on a desktop.

Options: `DES_LTO=1` (ThinLTO across the whole program: about 3.5% faster on the Deck, a longer link),
`DES_PGO=<profile.profdata>` (profile-guided optimization with an llvm-profdata profile; +10% on the Deck,
see NOTES; `port/pgo/des.profdata` is used when it exists, `DES_PGO=0` turns that off), `JOBS=<n>`
(parallel compile jobs; lower it if the build runs out of memory), `DES_AVX2=0` (a CPU without AVX2).
On a CPU with all of x86-64-v3 (AVX2, BMI1/2, FMA, F16C, LZCNT, MOVBE: every AVX2 CPU in practice) the
build targets it, about 3.7% faster on the Deck; float results are unchanged (`-ffp-contract=off`).
`DES_MARCH=0` builds for plain x86-64 + AVX2 instead.

`DES_LIFT_OPT` (on; `DES_LIFT_OPT=0` turns it off): the build compiles `tools/lift_opt.py`'s rewrite of the lifted
PPU code (a copy under the build folder; `port/recompiled` stays what the lifter and `patches/lifted-code*.patch`
made). The passes are described at the top of that script: the guest memory accesses test one byte of a page table
instead of a per-function snapshot, range compare, watch globals and SPU-reservation bitmap; the call-return drain is
one test of a thread-local pointer; XER.SO (never set) is dropped from every compare; a compare that only feeds a
branch is compared directly and its `cr` store dropped when the field is dead under the PowerPC ABI; dead callee-saved
register spills go; each function takes `ctx` as `__restrict`. About 45% fewer host instructions in a typical lifted
function and ~30% less code. The debug TOC-register check after every call is compiled only with `-DDS_TOC_CHECK`.
`tools/tests/test_lift_opt.py` pins the passes' edge cases (`python3 -m unittest test_lift_opt` in `tools/tests`).
A PGO profile made before this does not match the rewritten code: make a new one (below).

**Making a PGO profile** (the profile is built from the disc's code, 40 MB, so it stays out of the repo): an
instrumented build, one run through the scene you want fast, then the merge.
```sh
DES_BUILD=$PWD/port/build_linux_pgogen DES_PGO_GEN=$PWD/logs/pgo linux/native/build.sh build
# play 2-3 minutes of the scene (tools/bench_native.sh loads a save by scripted button presses) with
#   DES_BUILD=$PWD/port/build_linux_pgogen LLVM_PROFILE_FILE=$PWD/logs/pgo/des_%p.profraw
# then end the game with SIGTERM (not kill -9: the profile is written at exit); it runs at about half speed
mkdir -p port/pgo && llvm-profdata merge -o port/pgo/des.profdata logs/pgo/des_*.profraw
linux/native/build.sh build        # picks port/pgo/des.profdata up by itself
```
On a GTX 980 + i7-7700K the Boletarian Palace 1-1 scene went from 55.0 to 55.6 fps with it (+1%).

### SteamOS: the build container

SteamOS has no compiler, so the compile runs in a distrobox container named `des-build`; `build.sh` finds
it and uses it, and `play.sh` then runs the game there too (its FFmpeg and SDL match the build's). The
installer makes it; by hand, once, in desktop mode:

```sh
distrobox create -n des-build -i archlinux:latest
distrobox enter des-build -- sudo pacman -Syu --noconfirm clang lld cmake ninja sdl2-compat glslang \
    spirv-tools vulkan-headers vulkan-radeon ffmpeg python git
```

On a PC with NVIDIA's driver, a container needs `distrobox create --nvidia ...`; building on the host is
simpler there.

## Play

```sh
python3 linux/native/launcher.py     # the launcher window
linux/native/play.sh                 # or straight into the game, with the settings below
```

The launcher (Python + Tk: the system's when it has Tk, else the portable Python install.sh fetched into
`deps/python`, `deps/python/bin/python3 linux/native/launcher.py`) keeps your settings, rebuilds (for example with ThinLTO), updates the checkout (git pull + rebuild), and **More → Add to the applications menu** adds two entries: the launcher and
"... - play" (straight into the game with the saved settings, `launcher.py --play`). For Steam's game mode,
add one of them with *Games → Add a Non-Steam Game to My Library*.

**Steam:** *Add to Steam* (in the installer, or the launcher's More menu; or `linux/native/steam.py add
--restart-steam`) adds a "Demon's Souls" shortcut that opens the launcher with Play selected
(`launcher.py --steam`); the launcher closes when the game ends, so quitting the game is back in the Steam
library. A controller works the launcher, for game mode: up / down (D-pad or left stick) moves between the
items, left / right changes the selected one, A presses it, B backs out of a menu or a question, Start plays;
A on the character name opens Steam's on-screen keyboard. The arrow keys and Enter do the same. It comes with library artwork cut from your own disc's background picture (`PS3_GAME/PIC1.PNG`):
a portrait and a wide capsule, the hero banner, the logo and an icon, kept in `port/steam_art/`. A shortcut
for the Proton build (`linux/play.sh`) gets the same artwork. Steam rewrites its shortcut list when it exits,
so it closes for a moment and opens again. The first change keeps a copy of the old list
(`shortcuts.vdf.before-demons-souls`).

**The launcher:** with `DemonsSoulsLauncher.AppImage` in the port folder, `linux/native/launcher.py` (the applications menu
and the Steam entry start it) opens that one: the same launcher as on Windows and the Mac (source: `mac/launcher`). It takes over
the older window's settings at its first start. The controller works it: D-pad or left stick to move, A to choose, B back, L1 / R1
for the pages, Start to play. `launcher.py --classic` or `DES_CLASSIC_LAUNCHER=1` opens the older window, which also opens by itself
when the new one cannot start. `DES_LAUNCHER_DATA=<folder>` keeps a second set of launcher settings.

**On a Steam Deck, start the game from Steam** (*Add to Steam*). Started another way, Steam leaves the Deck's controls in its desktop
layout: they act as a mouse and a keyboard.

`linux/native/play.sh` settings (environment): `DES_FPS=60|30|unlimited` (default 60),
`DES_SPEED=0` (turns off the quicker code for breaking objects, physics, particles and drawing; on by default),
`DES_FULLSCREEN=0|1` (default 1 on a Deck), `DES_MOVIES=0|1`, `DES_NAME`, `DES_GAME=game_remaster`,
`DES_BOSS_RUSH=1` and `DES_BR_SOULS`, `DES_SKIP_INTRO=1`, `DES_SKIP_NOTICE=1` (only the auto-save notice), `DES_GOD=1`, `DES_EASY=1` (attacks that hit you take half
as much HP), `DES_OMNIROLL=1` (locked-on rolls follow the stick: the OmniRoll mod, built in), `DES_MANA_REGEN=1` (MP comes back over time), `DES_LOG=1`,
`DES_ASYNC_SHADERS=0|1` (default 1: a shader never seen before is translated in the background and its object
shows a frame or so late instead of the game stalling; the launcher's "Compile new shaders in the background"), and on a Steam Deck
`DES_GPU_CLOCK=<MHz>|auto` (default 800; restored to automatic when the game exits). The saves are in
`gamedata/`, the same folder the Proton build uses. Logs: `logs/last_run_err.txt`.

Present options (GTX 980 + i7-7700K, 1-1 test scene, +2% each, 56.1-56.6 vs 55.1 fps): `PS3RECOMP_VK_ASYNC_PRESENT=1`
(experimental, off by default) finishes each present (GPU wait, window blit) on a thread of its own so the RSX thread goes on to the next frame;
`PS3RECOMP_VK_UNSPLIT_PRESENT` (on by default, except on a Steam Deck; `0` turns it off) uses the direct present the
Android build uses (no copy-out, no wait). The frame rate in that
scene is the same with `DES_FPS=unlimited`: the limit is the game's own thread chain, not the present.

Hot cores (`DES_HOTCORES=0` turns them off; off on the Steam Deck by default): HighGraphics, the SPU command dispatcher and
the RSX thread each run on a CPU of their own, on three different physical cores, and every other thread is kept off those
three CPUs (their SMT siblings stay free for the rest). It needs at least 6 usable CPUs on 4 physical cores. Boletarian
Palace 1-1 on an i7-7700K + GTX 980: 56.8 -> 59.1 fps (3 pairs), frame p95 20.3 -> 18.8 ms. Squeezing everything else onto
two CPUs is worse (47 fps), and idle-class spinner threads to keep the cores awake are far worse (39 fps).

### The Tk launcher compared with the Windows / Mac launcher

The Tk window (`linux/native/launcher.py`) has, besides Play and the settings: **More -> Saves
(backups, restore, .zip)...** (the save slots in `gamedata/`, a backup list, Make a backup, Restore selected, Export .zip,
Import .zip), **Update** (a window that asks `setup/run.py update --check` and installs the newest version),
and **More -> Installed mods...**. The logic is `linux/native/launcher_data.py`, tested headless by
`python3 -m unittest discover -s linux/native/tests`.

- Backups are `tools/make_mods.py`'s own (`gamedata/mod_backups/<date time>/savedata`, the newest 10 kept, a
  `WHY.txt` in each); they are also made when the mods change. A restore and an import back up the saves first.
  The Tauri launcher's backups (`save-backups/`, `backup.json`) are a different folder and are not listed here.
- The .zip is the Tauri launcher's layout (`<save>/<file>` and `demons-souls-saves.json`), so one opens in the
  other. Importing refuses a console's saves (encrypted `PARAM.PFD`) and RPCS3's.
- Update: a git clone installs with `git pull --ff-only`; a release ZIP copy installs with
  `setup/run.py update --install` (which makes the `.venv` the setup's tools use and downloads the release); both
  are followed by the toolkit, lift and build steps. The check is `setup/run.py update --check`.
  The shared launcher window does the same for a release ZIP copy (Updates → Install the new version;
  `mac/launcher/src-tauri/src/release.rs`).

What the Tk launcher does **not** do (the Windows / Mac Tauri launcher does):

- Saves: **no copy to or from RPCS3** (no RPCS3 slot list, no conversion of an RPCS3 save, no read-only RPCS3
  side); no automatic backup before Play (only the mods' backup when the mods change); the saves of the other game
  folders (Boss rush, each Randomiser run, Co-op) are not listed (they are in their own `gamedata` folders, see
  `play.sh`); no per-slot restore or delete, no slot titles / details read from `PARAM.SFO`.
- **No controls editor** (the Tauri launcher's pad and keyboard mapping page): the keyboard and mouse keys are
  edited by hand in `linux/native/input.toml` (More -> Keyboard and mouse keys).
- **No texture-pack list or ordering**: the Tauri launcher lists PNG texture-pack folders and orders them
  (`PS3_MODS_DIR`, `PS3_MODS`). Here the Mods window only lists the mod archives in `mods/` that
  `tools/make_mods.py` builds, read-only; the archive list cannot be reordered or switched off per mod.
- The Update window does not show download progress apart from the log below the settings, has no "skip this
  version", and the release-ZIP install was not run on a real ZIP copy (see fix 308 in NOTES.md).
- A controller works the Saves, Updates, Trophies, Credits and Mods windows too, but not the file windows of Export
  .zip and Import .zip (keyboard and mouse).

### Resolution, window size and picture shape

All set the same way as the other options (environment variables for `linux/native/play.sh`, or the launcher's
Settings: *Resolution*, *Window size*, *Picture shape*, *Upscale filter*). Nothing set means exactly what the build
always did: 1280x720, a 1280x720 window, the picture stretched over the whole window, smooth scaling.

| variable | values | what it does |
|---|---|---|
| `DES_RES_SCALE` | `0.5` / `360p`, `0.6667` / `480p`, `1` (default), `1.25`, `1.5`, `2`, `3`, `4`; also `2/3`, `540p`, `1080p`, ... | the size the game is *drawn* at, in twelfths of 1280x720: 360p = 640x360, 480p = 854x480 (rounded up, so the width is even), 1.5 = 1920x1080. The window shows it scaled to its size. The log names the size (`[RSX vulkan] internal resolution ...`). `LD_RES_SCALE` does the same and wins |
| `DES_RES_SHADOWS` | `1` | above 1x only: the shadow map is drawn finer too (sharper shadows, more GPU work). `LD_RES_SCALE_SHADOW` does the same |
| `DES_SIZE` | `<width>x<height>`, 320x180 up to 8192x8192 | the size the window opens at (e.g. `1024x768` for a 4:3 window). Only the window: the game keeps drawing its 16:9 picture. Not with `DES_FULLSCREEN=1` (that covers the screen); a window you resize afterwards keeps working. Not on Android |
| `DES_ASPECT` | `stretch`, `letterbox`, `crop` | what the 16:9 picture does in a window that is not 16:9. **stretch** (the default here, as before): fills the window, nothing is cut, 16:9 is squeezed (a 4:3 window shows everything, tall and thin; on a Deck's 16:10 screen 11% taller). **letterbox**: all of it, undistorted, black bars (`PS3RECOMP_VK_LETTERBOX=1` did this before; Android letterboxes by default). **crop**: fills the window undistorted and cuts what does not fit (in 4:3 the left and right eighth, HUD corners with them). A bad value is reported in the log and the default is used. `LD_ASPECT` does the same and wins |
| `DES_SCREEN` | `4:3`, `16:10`, `21:9`, `5:4`, `1024x768`, `1.3333`, `window`; unset / `off` = the game as it was | a TRUE picture of that shape: the game itself draws the world for it (its camera code gets the wanted aspect instead of 16:9, so nothing is stretched in the 3D scene), and the window shows the whole picture; in a window of another shape bars (letterbox; `DES_ASPECT` still wins), in a window of that shape it fills it. `window` = the shape of the window (intended to follow a resize live: not verified; the camera aspect is bounded to 1:2..4:1). Use it with `DES_SIZE=1024x768`. The 2D layer (HUD, menus, text, icons) is un-squeezed by the draw engine (`DES_SCREEN_HUD`); the pre-rendered movies (intro, title, ending, ... movies) and the title screen are shown letterboxed in their own 16:9 frame (bars top and bottom in a 4:3 window), in-engine cutscenes stay 4:3 like the world. **Limits:** big 2D art (backdrops, logos, boot logos, loading screens) is still squeezed to 75% width; only the every release's lift has the camera hunks (US, Europe, Asia, Japan and the 1.04 builds). Details: docs/NOTES.md fixes 248 and 250 |
| `DES_SCREEN_HUD` | `fix` (default), `squeeze` / `off` | with `DES_SCREEN`: **fix** draws small HUD / menu quads (icons, text, bars, tabs) undistorted: the draw engine scales each about its own centre (height x A/(16/9), 0.75 in 4:3), so nothing moves and nothing is cut off; **squeeze** leaves the 2D layer as the buffer squeezes it (75% as wide in 4:3). `RSX_ENGINE_UI_FIT=0` also turns the fix off. Docs: NOTES fix 250 |
| `DES_SCREEN_MOVIE_HOLD_MS` | milliseconds, default 60 | (debug) how long the 16:9 movie frame is held after a movie ends |
| `DES_SCREEN_FOV` | `vert` (default), `horplus` | with `DES_SCREEN`: **vert** keeps the vertical field of view (a narrower picture loses the sides of the 16:9 view); **horplus** keeps the 16:9 horizontal field and shows more above and below |
| `DES_ASPECT_LOG` | `1` | (debug) once a second per caller: the fov / aspect / near / far that the game's three camera builders see |
| `DES_UPSCALE` | `smooth` (default), `nearest` | how the picture is enlarged to the window: bilinear, or hard square pixels (best with 360p / 480p at a whole multiple of the window). Reducing a bigger picture always stays smooth; it holds on the split present (the Deck default) too. `LD_UPSCALE` does the same and wins |
| `DES_UI_EDGE` | `clamp` (default), `off`, `texel`, `inset`, `point` | above 1x only: how the edges of HUD and menu pieces are sampled, against thin lines round them; `off` = as before (NOTES fixes 337 and 361) |

The mouse in the game's menus, and the boss rush timer and text overlay, follow the picture where it really is (the
bars of a letterbox are dead for the pointer; the timer keeps its own shape inside the picture). `play.sh` checks
`DES_SIZE` (it stops with a message on a malformed one) and carries `LD_ASPECT` / `LD_UPSCALE` / `LD_RES_SCALE` over as the
`DES_` names, because its container forwarder drops `LD_` ones.

What is not covered at the lower resolutions: only what the 1-1 courtyard, the title screen and the post-game scene show was
compared with 1x; lens flares / occlusion counts, sky and the paths that read the picture back were not reached in a
test (the unit tests cover their arithmetic). Shadow maps stay at the game's size (`DES_RES_SHADOWS=1` above 1x). Frame dump for a test:
`PS3RECOMP_VK_WINDOW_DUMP_AT=<present number>` (with `PS3RECOMP_VK_WINDOW_DUMP=<file.ppm>`) writes the window's own
image of that one present, bars, crop and overlays included (`PS3RECOMP_VK_DUMP` writes the internal picture instead).

**Controls:** a controller through SDL (DualSense, DualShock 4, Xbox, the Deck's own). Keyboard and mouse
use the Windows layout (`linux/native/input.toml`, editable): click in the window to give the mouse to the
camera; Esc releases it and opens the game's menu. **F11** or **Alt+Enter** switches between full screen
and a window (the window can be resized).

## Troubleshooting

- **Black or no window, and the game is slow:** look for `window disabled, continuing headless` in
  `logs/last_run_err.txt`; the line before it says why the Vulkan window could not be made.
  `SDL_VIDEODRIVER=x11 linux/native/play.sh` tries X11 instead of Wayland.
- **No movies:** `[ffmpeg] ... not found` in the log means the FFmpeg the game runs with is not the one
  it was built against (on SteamOS: run it through `play.sh`, which uses the build container).
- **Which GPU:** `PS3RECOMP_VK_DEVICE=<n>` picks another one (the log lists them).
