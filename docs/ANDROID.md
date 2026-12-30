# Android (arm64) — experimental

The game built as an arm64-v8a Android shared library (`libmain.so`) and run by SDL2's `SDLActivity`,
drawn by the same Vulkan backend as the native Linux build ([LINUX_NATIVE.md](LINUX_NATIVE.md)). Built
on a Linux PC, a Mac or a Windows PC with the NDK; the APK is made from your own disc and stays on your machines, debug-signed.
(You can also build the game on the Android device itself, with no computer: see below.)
**Never publish the APK**: it contains the game's lifted code.

**Status (2026-12-09):** runs in game on a Pixel 10 Pro XL at a steady 30 fps, with no hitches walking through the
tutorial (once its pipeline cache is warm: see Performance), and on an AYN Thor Max (Adreno 740) at 30 fps with its
built-in controls.

## AYN Thor Max (2026-12-09)

Snapdragon 8 Gen 2, Adreno 740, Android 13 (API 33), 16 GB, 4 KB pages, a fan. Qualcomm Vulkan driver 676.53
(12/27/23), Vulkan 1.3.128. The APK built on Windows (below), the game data and a PC save pushed by adb.

- The driver reports everything the backend asks for: `textureCompressionBC` (BC1-7 all sampleable), depthBounds,
  independentBlend, occlusionQueryPrecise, shaderClipDistance, 16x anisotropy; depth D32S8.
- First launch: PRESS START at 30.0 fps. The built-in controls are SDL's "Odin Controller", a game controller on the
  game's pad port 0 (the touch controls hide).
- In game it first ran at 7.5 fps, GPU-bound: the shaders cleared their register arrays with a loop, and without
  SPIRV-Tools (Android's glslang) Qualcomm's compiler kept those arrays in scratch memory. On Android the decompilers
  now write the clears out (NOTES fix 219): **30.0 fps locked in the Nexus**, game time 1.000 s per real second, the
  GPU 16-19% busy at its 401 MHz step, the process ~250% CPU, thermal status 0, VmHWM ~900 MB.
- `DES_FPS=60` in des.ini: 59.5 fps standing, 29-53 when the scene fills up (CPU-bound there, ~440% CPU). Not the
  default. No thread is pinned to a core.
- Audio on arm64 (NOTES fix 221): synth2's native resampler and mixer, x86-only before, now run on NEON / FPCR
  round-toward-zero (checked bit for bit against the lifted code in the game): the process uses ~9% less CPU.
- Breaking destructibles hitches (NOTES fix 222): Havok's physics (SPU images 6-8 and its PPU thread) costs 2-3x in
  those frames; no hot spot to fix. The window asks for the panel's 120 Hz mode so a late frame is shown 1/120 s
  after its deadline rather than 1/60 s (`DES_DISPLAY_HZ=0` in des.ini turns that off).
- The Thor's pad is Nintendo-laid-out; the built-in "Odin Controller" gets A<->B and X<->Y swapped, so the buttons
  are where a PlayStation pad has them (PS3_PAD_NINTENDO=0 / 1 forces it off / on for every pad).
- Hitches in Boletaria (NOTES fix 220): Qualcomm's driver keeps no disk cache of compiled pipelines either, so
  the Pixel's pipeline cache and direct present (Performance, below) are what the Thor needed too; they are in this
  tree (an earlier copy of the same two fixes made on the Thor was dropped when the branches met). Left: frames of
  40-50 ms now and then in busy 1-1 views, where the game's own step runs over 33 ms on these cores.

## First device run: Pixel 10 Pro XL

Tensor G5, Android 17 (API 37), 16 GB, 4 KB pages. PowerVR D-Series DXT-48-1536 MC1, Vulkan 1.4.317,
driver "PowerVR D-Series Vulkan Driver" 25.3@6908880 (conformance 1.4.5.0).

- Boots to the title screen ("PRESS START BUTTON", textures and fonts right) at a steady 30.0 fps, game
  time 1.000 s per real second; sound at its rate, no underruns. No driver crash, no signal trouble.
- `[vm] guest memory at 0x7a20000000` (the 3.5 GB MAP_NORESERVE reservation works under bionic).
- Peak memory at the title screen: VmHWM 604-609 MB. (Native Linux x86-64, same settings, RTX 3070: about
  1,970 MB at the title and 2,280 MB at most in game -- a save loaded, warps to Boletaria, Latria and the
  Valley -- figures that include what the NVIDIA driver maps into the process.)
- `textureCompressionBC` is false, BC1/2/3 are sampleable per format: DXT textures on. No depthBounds.
- A chip without BC1/2/3 (Mali): the textures are unpacked on the CPU into RGBA8 (NOTES fix 491; before that they were pink).
  `PS3_VK_BC_MB` (768) limits the memory they keep. Run on the Thor with `PS3_VK_BC=0`, not yet on a Mali phone.
- In game (a save pushed from the PC, loaded through the menus; the Tutorial, Boletaria's tunnel, standing):
  29.2-30.0 fps over 2 minutes, 240-290 draws a frame, game time 0.97-1.00 s per real second; VmHWM 712 MB
  (733 MB in an earlier run). Every hitch of 100 ms or more was a one-draw loading-screen frame. Thermal
  status 0, battery 27 C, no fan.
- Background and back (home key, 20 s, back): the same process carries on, the surface and swapchain made
  again, sound back at its normal queue (~31 ms), 30 fps.
- The game folder pushed by adb: 7.9 GB in 2 min 47 s (USB, ~49 MB/s).
- Found and fixed on the device: files adb pushes are the shell user's (folders drwxrws---), which the app
  cannot open (push_game.sh now opens them up); SDL asked for any orientation (the window is resizable;
  now landscape only, SDL_HINT_ORIENTATIONS); the picture came out turned 90 degrees with preTransform =
  currentTransform (now IDENTITY on Android, the compositor rotates; VK_SUBOPTIMAL_KHR at present is
  expected then and no longer rebuilds the swapchain every frame); the app's own folders were its uid's
  alone, so adb could neither push a save in nor read the logs (android_main.cpp now opens them up).
- Added after the first run: a letterbox (on by default on Android, `PS3RECOMP_VK_LETTERBOX=0` stretches;
  `=1` turns it on elsewhere), and background / foreground handling: an SDL event watch releases the
  swapchain and VkSurface on SDL_APP_WILLENTERBACKGROUND and makes them again on DIDENTERFOREGROUND, and
  cellAudio drops what it mixes meanwhile and clears SDL's queue on the way back.

## Performance: the tutorial walk (2026-12-05, Pixel 10 Pro XL)

The test: load the tutorial save (RooRoo), then hold the left stick forward for 60 s (injected touches on the
on-screen stick: `adb shell input motionevent DOWN/MOVE/UP`); the narration scene and its light pillar come in
the second half. `HITCH_MS=100` and the 5 s `[fps]` lines, read from the game log.

| 60 s walk | Average fps | Worst 5 s | Hitches of 100 ms+ | Time lost to them |
|---|---|---|---|---|
| Before | 24.8 | 21.4 | 21 (worst 1,096 ms) | 7.4 s |
| + the pipeline cache on disk | 27.0 | 23.6 | 2 (worst 119 ms) | 0.2 s |
| + the direct present | **29.9** | **28.8** | **0** | **0** |

1. **Pipelines compiled again every launch.** PowerVR's driver keeps no disk cache of compiled pipelines
   (Mesa's and NVIDIA's do, on Linux): each one took 58 ms (worst 129 ms) every launch, as hitches while
   walking, and vk-warm rebuilt its 245 recorded pipelines at every start (8.4 s of CPU) for nothing. Now the
   backend keeps its own VkPipelineCache in `cache/spirv/vkpipelines.<vendor>-<device>-<driver>.bin`, saved
   every 10 s while it grows, when the app leaves the screen and at exit (`RSX_VK_PIPELINE_CACHE`; on by
   default on Android). A cached pipeline builds in 0.2 ms; vk-warm's probe then finds them warm and stops.
   The first launch after an install or a driver update still compiles (vk-warm fills the cache then).
2. **Every frame waited for the GPU.** The game presents through `rsx_vulkan_backend_present()`, which was
   the split present (begin + finish): the frame copied out to a read-back buffer and the GPU waited for
   (14 ms a frame on average, worst 31 ms), then blitted to the window. Frames came in 20 ms / 62 ms pairs
   (2 frames every 5 vblanks: ~24 fps where it should be 30). On Android the one-call present now takes the
   engine's direct present (straight into the swapchain image, no wait): frames even at ~33 ms.
   `VK_PRESENT_DIRECT=0` brings the old present back. Linux has the same wait (2 ms a frame on an RTX 3070,
   title screen; `VK_SYNC_STATS=1` prints it as `[vk-present]`), not changed there: untried on the Deck.

### Frame rates above 30 (`DES_FPS` in `files/des.ini`)

`DES_FPS=60`, `unlimited`, or a whole number 31-240 (as PLAY.bat / mac/play.sh: vblanks at twice the rate, the
game's clock scaled). For 60 and a custom rate the window tells Android its frame rate (`ANativeWindow_setFrameRate`,
fixed source), so the panel runs at a multiple of it: Android otherwise holds a game at 60 Hz
(`ro.surface_flinger.game_default_frame_rate_override=60` on the Pixel), where 40 fps would alternate one and two
refreshes a frame; with the hint the Pixel's panel runs at 120 Hz, three refreshes a frame.

| Tutorial walk, Pixel 10 Pro XL | Tunnel | The light-pillar scene (~300 draws a frame) |
|---|---|---|
| `DES_FPS=30` (default) | 30.0 | 29.5-30.1 |
| `DES_FPS=40` | 39.9-40.0 | 39.4-40.0 (36-38 on the way in) |
| `DES_FPS=60` | 59.5-60.1 | 49-59 at first; 42-47 standing in it for 4 minutes |

At 60 the heavy scene is GPU-bound: the GPU clock sat at its 1,094 MHz top for half the samples, and the render
thread waited for frame slots (4.3 ms a frame) and for the deferred exposure read-back (2.4 ms, ~60 a second).
4 minutes at 60: battery 28.9 -> 31.2 C, thermal status 0, no clock caps. No hitches of 100 ms+ at any rate.

Also measured: the game's own code uses about 2.5 cores in this walk (simpleperf, user-space samples:
`adb shell simpleperf record --app io.github.timboat.desrecomp -e cpu-clock:u`); no thread is near a full
core, the busiest being the SPU sound synthesis (0.64), mostly on the mid cores. Thermal status 0 throughout.

## The shell APK: an app without the game (experimental)

`android/build_apk.sh shell` makes `app-shell.apk`: the Java side and SDL2, no `libmain.so`, nothing from a disc.
It loads a `libmain.so` built elsewhere (`android/build_so.sh` on a computer, or clang in Termux on the device),
looked for in this order:

1. `/sdcard/Android/data/<the app's id>/files/lib/` (adb can write there, other apps cannot);
2. `/sdcard/DemonsSoulsRecomp/lib/`, once the app has "All files access" (Settings > Special app access).
   Whoever can write that folder can run code in this app. Tested on the Thor (2026-12-17).

A `libc++_shared.so` beside it is loaded first (a Termux-built library needs Termux's; the NDK build does not).
`library_version` beside it is a copy of `android/library_version` of the source it was built from. Without it, or with a
lower number than the app's own, the first screen offers to build again. Raise the number in the repository when the app
needs a newer library or a release should be built again.
Both are copied into the app's private storage and made read-only; a source with another size or time is copied
again. The game files go where they always do. The shell APK is its own app, `io.github.timboat.desrecomp.shell`:
it installs beside an APK you built yourself (a different signature, so it could not replace it) and keeps its own
saves. `DES_APP_SUFFIX=.name` picks another id; android/setup.sh, build_apk.sh, push_game.sh and push_bossrush.sh all
read it, so a whole setup can run under that id (tested 2026-12-17 on the Thor) without touching the usual app.

### Build on the handheld, no PC (experimental)

You need a 64-bit ARM device with Android 11 or newer and Vulkan, about 14 GB of free storage, and your own disc
image (`.iso` or Redump `.zip`, with its `.dkey` beside it if it is encrypted) on the device.

1. Install `DemonsSouls-android-shell.apk` from the release and open it. The app shows five steps, one at a
   time, and ticks each by itself. You type nothing.
2. **Allow access to your files.** The button opens the right Android page: switch on "Allow access to manage
   all files" and go back.
3. **Your disc image.** The app looks in Download, ROMs, Documents and the first levels of shared storage for a
   Demon's Souls `.iso` or `.zip` (or a dumped disc folder) and shows what it found, with the `.dkey` file
   beside it. If it finds nothing, or the wrong one, use the button to choose the file in Android's file
   picker. Nothing is copied.
4. **Get Termux.** If [Termux](https://termux.dev) is missing, the button opens its F-Droid page: tap
   "Download APK", open the file to install it, and come back.
5. **Build the game.** The button copies one command and opens Termux. The first time, Termux sets itself up for a
   moment: wait for the `$` sign. Then press and hold on the screen, tap Paste, press Enter. Allow Termux file access and the battery question if it asks. The build takes about
   20 minutes; keep it on the charger. The app shows the step and the time left. It downloads the Termux
   packages, the key file that decrypts the game, and the 1.04 update, and asks nothing else. If it stops,
   press the button and paste again: it goes on where it was.

**If the keys cannot be downloaded** (very slow or blocked network): run the same command again on a good Wi-Fi,
or open the two links the script prints in the phone's browser, save both files to Download, and run the command
again. The script finds them there and checks them before use.

When `libmain.so` appears in `/sdcard/DemonsSoulsRecomp/lib` the app shows the usual first screen with PLAY, and
the script brings the app to the front by itself.

The command is one line (the app adds `DES_APP_ID=<its own id>`, the app to bring back at the end):

```sh
DES_GUIDED=1 bash <(curl -fsSL https://github.com/timboat/demons-souls-recomp/releases/latest/download/termux_build.sh)
```

Without the app's guide, get the script first and run it. It finds the disc image on its own, or takes its path:

```sh
curl -fLO https://github.com/timboat/demons-souls-recomp/releases/latest/download/termux_build.sh
bash termux_build.sh                                    # or: bash termux_build.sh /sdcard/Download/yourdisc.iso
```

**Updating.** Install the new APK over the old one; it keeps your saves and settings. The game itself was built on the
device, so it stays the old one until it is built again: the app's first screen then shows a **Game build** row.
**Build again** copies the same command and opens Termux; paste it there and press Enter. It fetches the new release and
builds only what changed; when a header changed that all of the game's code uses, that is nearly everything (so from
v2026.12.17 to the next release). Until then the game plays as before, without the new version's fixes.

`termux_build.sh` is a file of each release from 2026-12-17 on, so these lines get the newest release's script and
that release's source.

Why the clipboard and not a button that runs it: Termux accepts a command from another app only after
`allow-external-apps=true` is written to `~/.termux/termux.properties` and the app is granted Termux's
`RUN_COMMAND` permission, which means typing in Termux first. Paste is the fewest steps without that.

The game files and `libmain.so` are in `/sdcard/DemonsSoulsRecomp`; saves stay in the app's own folder. Any other
app that may write shared storage could change that library and so run code inside this app: give that right only
to apps you trust. Both are made from your disc: never share them.

On an AYN Thor (Snapdragon 8 Gen 2, 16 GB; 2026-12-16) one run from an encrypted USA disc image took 21
minutes (game files and recompiling about 7, SDL2 and glslang 2, the library 12), the extracted files matched a
Windows PC's byte for byte, and the library ran at 30 fps in Boletaria. On 2026-12-17 the real network paths were
run on the same device in a Termux with the build packages removed first, through a PC proxy (the device's Wi-Fi
would not connect): the script from `raw.githubusercontent.com`, the Termux packages, the key file, the ps3recomp
clone, and the SDL2 and glslang sources all downloaded, and the script ended with exit 0 and a `libmain.so` in
15 minutes. To try code that is in no release yet, set `DES_SRC_ARCHIVE` to a source `.tar.gz` of the branch. Without
the app's guide the script asks before the key download, which needs a terminal (`DS_ASSUME_YES=1` answers it when the
script runs in the background). The app reading the library and the game from `/sdcard/DemonsSoulsRecomp` with "All files access" on was run
too (2026-12-17: it copied the library, loaded the game files and reached the title screen at about 31 fps).
**Not tested yet:** the release workflow with a real signing key, a `.zip`, European, Asian or Japanese disc, and
devices with less memory.

**For the maintainer:** `release.yml` attaches the script to each release, and the shell APK once the repository
has a signing key (secrets `ANDROID_KEYSTORE_BASE64`, `ANDROID_KEYSTORE_PASSWORD`, `ANDROID_KEY_ALIAS`,
`ANDROID_KEY_PASSWORD`). Keep that key: an update signed with another one cannot be installed over the app
without removing it, saves included. The app's id is `io.github.timboat.desrecomp.shell`.

## The first screen

The app opens on a screen of its own (`LauncherActivity`), not the game: the choices of the desktop launchers
that make sense on a phone or a handheld, then PLAY. A D-pad or stick moves, A chooses, Start plays from any
row; touch works on every choice.

| Row | Choices | Sets |
|---|---|---|
| Game | Normal, Boss rush | `DES_BOSS_RUSH=1` (below) |
| Frame rate | 30, 40, 60 | `DES_FPS` |
| Resolution | 360p, 480p, 1x, 1.5x, 2x | `DES_RES_SCALE` (1x = 1280x720, the default) |
| Anti-aliasing | Off, FXAA, SMAA | `PS3_AA` |
| Sharpen | Off, Light, Strong | `PS3_SHARPEN` 0.3 / 0.6 |
| Texture filtering | Game's, 4x, 16x | `PS3_ANISO` |
| Screen | 120 Hz, System | `DES_DISPLAY_HZ=0` for System |
| Touch controls | Auto, On | `DES_TOUCH=1` (Auto hides them while a controller is connected; a handheld's own buttons count as one) |
| Mod menu | Off, On | `DES_MODMENU=1` (below) |
| Performance recording | Off, On | `DES_PERF_REC=1` ("Recording a performance run") |
| Graphics driver (Adreno devices only) | System, Custom, Choose file | `DES_GPU_DRIVER=custom` (below) |

The choices are kept in `files/launcher.ini` (KEY=VALUE lines; a default writes no line). `android_main.cpp`
applies it first and `files/des.ini` after it, so a des.ini still decides everything it names; the screen says
which rows a des.ini on the device overrides. The game cannot be started twice in one process (SDL's native
side stays loaded), so while it runs the app's icon goes straight back to it: to change a choice, close the game
from the recent-apps list and open it again. `adb shell am start -n io.github.timboat.desrecomp/.DeSActivity`
starts the game without the screen, with the choices last saved.

Not on it: the colour
grades and film effects of the desktop launchers (they work when set in des.ini: `PS3_VIBRANCE`, `PS3_LUT_PRESET`,
...), co-op.

### Settings menu

The MENU button of the touch controls (or SELECT held on a controller) opens the game's Settings menu. While it is open
the touch controls show only CLOSE, and a tap chooses what it touches; Back goes back or closes it. The game does not
pause. The choices are kept in `files/menu_settings.ini`, which is read between `launcher.ini` and `des.ini`; the first
screen takes over the ones it has a row for at the next start of the app. `DES_SETTINGS_MENU=0` in `des.ini` turns the
menu off.

### Mod menu (USA disc)

With **Mod menu** on, hold SELECT and L3 for a moment to open it in the game; the same again, or Circle, closes it. The
touch controls have no L3, so they get a MOD button under MENU. The D-pad moves, left and right change a value,
Cross runs a row, L1 / R1 change the page. The game does not pause while it is open. It does nothing with another
region's disc or in boss rush.

The panel is drawn a third larger than on a desktop (`DES_MODMENU_SCALE=135`, a percentage; put another number in
des.ini). It is cut to the size of the picture, so no value runs off the screen. While the touch controls show, it sits
in the middle; on a 16:9 screen its edges reach under the two stick circles and R3. With a controller it is at the left as
on the desktop. Seen on the Thor with its own controls (2026-12-23), not yet with the touch controls. Its font comes with the app
(`files/fonts/modmenu`), and `push_game.sh` puts the Items page's list on the device (`files/gamedata/modmenu/items.tsv`).

### Boss rush

```sh
android/push_bossrush.sh       # after push_game.sh; ~30 files, 9 MB
```

makes `game_bossrush/` on the computer (`tools/make_boss_rush.py`, as PLAY.bat and play.sh do), picks out the
files that differ from `game/` and puts them in `files/game_bossrush`, with the run timer's font in
`files/bossrush`. With Game = Boss rush the game reads those files over `files/game`
(`PS3_GAME_OVERLAY` / `PS3_GAME_OVERLAY_FROM`, `runtime/syscalls/sys_fs.c`: a path under the game folder is
served from the overlay folder when the same file exists there, so the phone needs no second 8 GB copy) and
keeps its saves in `files/bossrush/gamedata`; the normal saves are not read or written. Without the files on
the device the choice is greyed out, and `DES_BOSS_RUSH=1` in an ini starts the normal game with a log line.
The log's first `[vfs] overlay:` lines show it in use. Run the script again after a change of the game files
or of the tool.

## Performance on the Thor: 40 and 60 fps (2026-12-10/11)

Walking Boletaria 1-1 from a save (450-650 draws a frame), 60 s windows, the Mac-built APK:

| | fps | CPU cores used | frames >= 40 ms in 60 s |
|---|---|---|---|
| `DES_FPS=30` | 29.9 | 2.9-3.2 | 10-38 |
| `DES_FPS=40` | **40.0** (one 5 s window at 36.2) | 3.4 | - |
| `DES_FPS=48` | 44-48 | 3.9 | - |
| `DES_FPS=60`, before the two changes below | 41.6 / 42.2 mean | 3.5-4.2 | - |
| `DES_FPS=60`, NEON | 45.6 / 44.4 | | |
| `DES_FPS=60`, NEON + profile | 49.4 / 48.9 | | |

So 40 holds where 60 does not, and the first screen offers it. At 60 the game is CPU-bound, and not on one thread:
the frame is a chain of game threads taking turns (the RSX thread waits for FIFO work 54% of the time, the main
thread for the character manager 51%; a wake-up costs 40-85 us; the cores sit near their top clock). What was
tried and did nothing here: the descriptor-set reuse (`VK_EB_SET_REUSE`, default on; it is for drivers where
`vkAllocateDescriptorSets` is slow), ADPF performance hints (`DES_PERF_HINT=0` turns them off), pinning
(`DES_PIN`, off unless set), SPU dispatcher and usleep spins, 21 more lifted units at -O2. What helped:

- **NEON for the lifted AltiVec float ops** (`runtime/ppu/ppu_vmx.h`, every arm64 build): `vmaddfp`,
  `vnmsubfp`, `vaddfp`, `vsubfp` ran as four scalar fmaf calls; the fast path now is one `vfmaq_f32` with the
  same NaN / denormal checks as the x86 FMA path (`PPU_VMX_FAST=0` turns it off; since NOTES fix 447 only in a
  build with `-DVMX_FAST_SWITCH`). 20 M random vectors per op
  against the scalar code, with and without non-Java mode: no differences. `vmx_vmaddfp` alone was 5-7% of the
  three busiest game threads.
- **A profile for the compiler** (`port/pgo/android.profdata`, not in git: it is made from the game's code).
  `DES_PGO_GEN=1 android/build_so.sh` builds an instrumented library that writes `files/pgo/des.profraw` every
  20 s (19-30 fps while it records); play, pull the file, merge it with the NDK's `llvm-profdata merge -o
  port/pgo/android.profdata`, and a plain `android/build_so.sh` uses it (`DES_PGO=0`: none; `DES_PGO=<file>`:
  another). Without the file the build is as before.

Battery 28 C at most and thermal status 0 in all of these, plugged in. Not measured: the draw on battery, the
Pixel on these builds.

## A custom graphics driver (Adreno only, experimental)

On devices with Adreno graphics (Snapdragon, the AYN Thor for example) the game can use a Vulkan driver you choose
instead of the device's own, such as Mesa's Turnip. It is off by default and no driver comes with the app. The app
with this option was run on the Thor with the device's own driver; no other driver has been tried (NOTES fixes 365, 430). Do not expect more frames from it on the Thor: the processor is the limit there. It
is meant for devices whose own driver is old or faulty.

1. Get a driver package for your Adreno generation: a `.zip` with a `meta.json` and the driver's `.so` at its top, the
   format emulators use (libadrenotools). A driver is code that runs inside the app, so take it only from a source you
   trust. This project does not provide or recommend any.
2. On the first screen, in the row Graphics driver, take **Choose file** and pick the `.zip`. The app checks it, copies
   it into its own storage and switches to **Custom**. If something is wrong with the file, the screen says what.
3. Press PLAY. **System** goes back to the device's driver at any time.

The app uses the device's own driver, and says why, when the driver does not load or finds no graphics device, or when
the last start with it did not get as far as the picture (a crash, a hang, a graphics device that was lost, or the app
closed before it). The first screen then goes back to System; choosing Custom tries it once more. The app cannot tell
a wrong or black picture from a right one, and a crash later in the game does not switch it back: choose System
yourself.

It does not work on Android 17 or newer (the library that loads the driver crashes there), and devices with other
graphics (the Pixel 10's PowerVR, Mali, Xclipse) do not show the row. With the game built in Termux, both the app and
the game library have to be from a version that has the option; an older library ignores it. In a bug report, say
which driver was used; the game log has it in the lines `[android] graphics driver:` and `driver:`.

**How it works.** `android/build_deps.sh` fetches libadrenotools and liblinkernsbypass (BSD-2-Clause, licences in
`docs/third_party` and in the APK), pinned by commit and sha256, and builds `libadrenotools.so` and its hook libraries;
without them the APK is built all the same and only System can be chosen. `GpuDriver.java` and `DriverPackage.java`
check and install the package under the app's private `files/gpu_driver`, the driver itself with `gpu_driver.` in front
of its name; `android/gpu_driver.cpp` hands the Vulkan renderer another loader before the instance is made.
`libadrenotools.so` is only opened when a driver is about to be used. The pipeline cache of a custom driver has a file
of its own.

## Performance on the Thor: 60 fps, round two (2026-12-15, NOTES fix 240)

Standing in Boletaria 1-1 at `DES_FPS=60`: ~42 fps on main before, ~52 after. What changed:

- **`tools/lift_opt.py` on Android** (on by default in `android/build_so.sh`; `DES_LIFT_OPT=0` off): the lifted
  PPU code rewritten before it is compiled, about a third less arm64 code in the hot units. Four more passes are
  Android's default (`vscr`, `vbyte`, `nan`, `tail`; `DES_LIFT_OPT_PASSES=` picks). A profile made before this
  does not match the new code: make a new one (above).
- **Runtime:** the indirect-call dispatcher and the SPU channel path take one thread-local lookup instead of
  several (a dlopen'd library pays a resolver call for each), the render thread caches descriptor sets and copies
  only changed shader constants, and the lifted units are built without stack cookies.

What the frame waits on now (scheduler trace, `atrace sched`): the SPU command dispatcher and the game's own main /
character / Havok threads in turn; the render thread is mostly off that chain. Pinning threads to cores and
spinning short sleeps did not help.

## Recording a performance run

For a stutter or a slow area that someone has to look at, the app can write a timing log of a run. It is off
for normal play.

1. On the app's first screen, set **Performance recording** to **On**, then PLAY. The game says "Recording" for a
   few seconds. (It is the `DES_PERF_REC=1` line of `files/launcher.ini`; a `des.ini` line wins as for the other rows.)
2. Play the part that stutters. When it happens, **hold L3 + R3 together for half a second**: "MARK n" shows at the
   top of the screen for a second. With the touch controls there is a MARK button beside START. A few marks (one per
   stutter, not one per frame) are the most useful thing in the log. (SELECT + L3 is the mod menu.)
3. To stop, keep holding L3 + R3 or MARK for **3 seconds**: "Recording stopped". A recording also ends after 60
   minutes (`DES_PERF_REC_MINUTES`) and when the app is closed. While the app is in the background nothing is
   recorded, and that time does not count as a stutter.
4. Close the app from the recent-apps list and open it again. The first screen shows the last recording with a
   **SHARE RECORDING** button. It makes `DemonsSouls-perf-<date>-<time>.zip` in the Download folder and opens
   Android's share menu. No permission is needed. The file stays in Download, so it can also be attached later.
5. Say which frame rate (30 / 40 / 60) and which area you were in.

The zip holds the files below and the game's log of that run. Look before you post it in public: `info.txt` lists the
device's model, Android's version, the installed app and all its settings. Values of settings that name a co-op
address, an online name, a console id, a typed name, a password, a key or a token are left out of it; the game's log is as it is.

On the device a run is in `files/logs/perf/<date>-<time>/`, about 0.5 MB a minute. The newest eight are kept; older
ones are deleted when a new recording starts. Turn the row off again when you are done: it stays on for every run.

With a computer: connect the device over USB (USB debugging on) and run **`PULL_ANDROID_PERF.bat`** (Windows) or
`android/pull_perf.sh` (anywhere with bash). It pulls the newest run into `perf_runs/<run>/`, writes `report.md` there
and makes `perf_runs/<run>.zip`. `android/pull_perf.sh all` pulls every run on the device. `DES_APP_SUFFIX=.name` picks
a test app.

What is in the folder:

| File | What |
|---|---|
| `frames.csv` | one line per presented frame: time, frame number, frame time, draws, guest steps, guest vblanks, flips, pipeline builds / shader translations / texture uploads and creations (count, ms) counted in that frame, GPU fence waits, SPU dispatcher wait, the presenting thread's CPU time, area, block and position |
| `system.jsonl` | every second: each busy thread's CPU time, time waiting for a core, state and core (and the share of its run time on the little / mid / prime cores), every core's clock and its cap, the GPU clock, busy percent and power level, the CPU / GPU temperature sensors, battery temperature, thermal status and headroom, memory (resident, peak, available, pressure), the performance hint's target and measured time |
| `hitches.jsonl` | every frame over 1.5x the target time: what each busy thread did in that window, from a 20 Hz ring of thread samples |
| `marks.jsonl` | each mark: the same for the 2 s before it, with the position |
| `events.csv` | the game's own notes (step lines, position, slow file reads), thermal status changes and marks |
| `info.txt` | app, device, Android, display modes, the settings in force, which clusters and sensors the app could read |

`tools/android_perf_report.py <run folder or zip>` turns it into text: the frame rate and percentiles per area, the stalls
and what was counted in each, the worst hitches with the thread that ran, and a ranked list of likely causes
(CPU-bound and which thread, GPU-bound, thermal, memory, pipeline builds) with the numbers behind each.
`tools/tests/test_android_perf_report.py` tests it on made-up runs.

Where it hooks in (`android/perf_recorder.cpp`, NOTES fix 364): the game's present, its perf notes and a few waits and
builds in the Vulkan backend look at one pointer, `g_ps3_perf_hooks` (`include/ps3emu/perf_hooks.h` in the ps3recomp
patch). It is null unless a recording runs, so with the row off each place costs one load and one branch, no clock is
read and no thread runs. During a recording a hook takes a clock reading and a slot in a bounded ring and returns. A writer
thread and a sampler thread, both on the little cores at low priority, do the files, /proc and /sys. A full ring
drops the entry and counts it (`dropped` in `system.jsonl`); no game thread ever waits for the disk. If a file cannot be
opened, the recording ends and the game says so.

### The test route (to compare runs by hand or by script)

Runs only compare when the route is the same. This one never walks far, so it cannot leave the map: it stands at the
wooden scaffolding of Boletarian Palace 1-1 (`-88.37, 59.50, -62.08`; 330-770 draws, a heavy spot of the PC notes) and turns
slowly on the spot, and it is put back on the spot every 15 s. The player is alive and controllable, with god mode on.

By hand: warp to Boletarian Palace 1-1, stand on the scaffolding, and for 2-3 minutes turn the camera one full
circle slowly (8 s), rest 7 s, repeat. Run it at 60 and at 30.

By script (a test copy of the app; its `des.ini`):

```
DES_GOD=1
DES_WARP_AT=85:2,0,999
DES_TELEPORT_AT=105:-88.37,59.50,-62.08;120:-88.37,59.50,-62.08;...        (13 entries, every 15 s; up to 16 are allowed)
PAD_STICK_SEQ=107:115:128,128,200,128;122:130:128,128,200,128;...         (the slow turn, 2 s after each teleport)
```

The warp needs a profile that is already in the world (a fresh one is made by pad presses; the tutorial is where it
starts). `PAD_SCRIPT` presses START twice and then Cross every 4 s until the world is up.

What this route measured, with the recorder on and off (its first version, 2026-12-17; Thor, 60 / 30 fps, runs of 4.5 minutes, 53 [fps] lines each):
60: 58.84 vs 58.85 fps, 3.87 vs 3.91 cores; 30: 29.92 vs 29.94 fps, 2.32 vs 2.28 cores. It holds 58-59 at 60 and 30.0 at
30 there, so it does not reach the user's 31-46 fps places (the stairs and the fire): those are not on this route.

## Build

### The short way: one step

From a folder that has been through the normal setup (SETUP.bat, the Mac app or `mac/install.sh`,
`linux/native/install.sh`), with the phone or handheld connected by USB and USB debugging on:

| | |
|---|---|
| Windows | double-click `ANDROID.bat` (uses Git for Windows' bash; without it, its portable build is downloaded into `deps\portablegit`) |
| macOS | double-click `android/setup.command`, or `android/setup.sh` in a terminal |
| Linux | `android/setup.sh` |

On Windows the launcher has an Android page that does the same with one button, "Install on my phone": it
shows the phone when the cable is connected, asks once before the first download (about 1.5 GB of Android
tools, Google's SDK licence) and shows the progress. It runs `setup/run.py android`, which runs
`android/setup.sh` with `DS_GUI=1` (no questions; step, progress and error events as `@@DS` lines from
`android/gui.sh`). `ANDROID.bat` stays as the console way.

`android/setup.sh` does everything below in order and skips what is done: it looks for a JDK 17, the Android
SDK packages, CMake and Ninja, lists what is missing and, after a yes, downloads it into `deps/android` in the
game folder (a pinned Temurin JDK 17 checked against its sha256, Google's command-line tools checked against
Google's sha1, the SDK packages: ~1.5 GB; Gradle's downloads go to `deps/android/gradle`; CMake and Ninja come
from the setup's `.venv`; nothing is installed system-wide; Google's SDK licences are a second question). An SDK
you set up yourself (`ANDROID_HOME`, or one an earlier setup made in Android Studio's place with the tested NDK)
is used as it is and never cleaned up. At the end `setup/cleanup.py --android` deletes what only the setup needed
(sdkmanager, the SDL2 / glslang sources, Gradle's zip, the APK's build files) and keeps the NDK, the JDK, Gradle and
`port/build_android`, so the rebuild after an update needs no download (`DS_KEEP_SETUP_TOOLS=1` keeps it all). Then SDL2 + glslang, the game's code (compile jobs
chosen by the computer's memory, about one per 2.5 GB), the APK, and with a device connected the install, the
game files (8 GB) and boss rush's files. Without a device it stops after the APK and says how to switch on USB
debugging; run it again with the device plugged in. `--yes`, `--no-device`, `--no-bossrush`; `--help` lists them.

The APK it builds holds code made from your own disc. It is for your own devices; there is no download of it
and it must not be shared.

Checked on the MacBook (2026-12-11) with the tools already there: a second run goes through every step in
under two minutes and stops at "No device found" with the Thor unplugged. With an empty SDK folder, no Java
and no cmake / ninja / sdkmanager on the PATH (the installed NDK reused): it downloaded the JDK (17.0.21),
the command-line tools, platform-tools, build-tools 34 and 35, android-35 and cmake 3.22.1 (1.1 GB on disk
without the NDK), built SDL2 and glslang with them and compiled 192 of the game's 328 steps before it was
stopped; build_apk.sh then made the APK with that JDK and SDK alone. **Not run yet: the NDK's own download,
and ANDROID.bat on Windows.**

### Step by step

Needs: a checkout that went through `linux/native/build.sh venv game decrypt toolkit lift` (on macOS:
`mac/rebuild.sh venv game decrypt toolkit lift`), the Android SDK in `deps/android/sdk` (`ANDROID_HOME` names
another place; android/env.sh) with cmdline-tools, `ndk;28.2.13676358`,
`platform-tools`, `build-tools;35.0.0` and `platforms;android-35`, a JDK 17, and:

```sh
android/build_deps.sh          # SDL2 2.30.12 + glslang 15.4.0 + libadrenotools for arm64 -> deps/android/prefix-arm64
android/build_so.sh            # the game -> port/build_android/libmain.so
android/build_apk.sh install   # the APK (debug-signed), adb install on the connected phone
android/push_game.sh           # game/ -> /sdcard/Android/data/io.github.timboat.desrecomp/files/game
```

`android/env.sh` holds what differs between systems (the SDK's place, the NDK's host tools, the JDK on
macOS) and is read by all four scripts; its header lists the settings.

### On macOS (Apple silicon)

Built on a MacBook (M2 Pro, 16 GB) on 2026-11-17: the APK comes out (322 MB, 16 KB aligned; 180 MB with the
debug info stripped), and since 2026-12-10 the Thor runs Mac-built APKs. With Homebrew, cmake and ninja
(`mac/rebuild.sh deps` checks them):

```sh
brew install openjdk@17                        # the JDK (no password; env.sh finds it)
brew install --cask android-commandlinetools   # Google's sdkmanager
export JAVA_HOME=/opt/homebrew/opt/openjdk@17  # for sdkmanager, in this shell
yes | sdkmanager --sdk_root=$HOME/Library/Android/sdk --licenses    # accepts Google's SDK licences
sdkmanager --sdk_root=$HOME/Library/Android/sdk "ndk;28.2.13676358" platform-tools \
           "build-tools;35.0.0" "platforms;android-35"              # ~1.2 GB down, 3.1 GB on disk
mac/rebuild.sh venv game decrypt toolkit lift  # skip what the Mac build already did
android/build_deps.sh          # -> ~/Library/Android/prefix-arm64 (sources in ~/Library/Android/src)
android/build_so.sh            # 68 min here with ninja's default jobs; try JOBS=6 (NOTES fix 304)
android/build_apk.sh           # "install" with a phone connected, as on Linux
```

Gradle fetches itself (8.9), the Android Gradle plugin and `build-tools;34.0.0` on the first run
(~630 MB in `deps/android/gradle` with the folder's own SDK, else `~/.gradle`). The compile is far slower than on the Linux PC below, likely for lack of memory
(16 GB, 12 jobs); that is a guess, not a measurement.

On Windows the scripts run under Git Bash (the SDK then was in `%LOCALAPPDATA%\Android\Sdk`), from a checkout SETUP.bat
lifted; done on 2026-12-09 for the Thor, with NDK 30.0.14904198, CMake + ninja on the PATH and a JDK 17
(`export JAVA_HOME=...` when it is not set). `JOBS=8 android/build_so.sh`: 328 steps. There is no `gradlew.bat`;
build_apk.sh runs the `gradlew` shell script, which works in Git Bash.

M0, measured on a Ryzen 7 5800X (16 threads, 32 GB), NDK r28c, `CMAKE_BUILD_TYPE=Fast`, no LTO:

| | |
|---|---|
| Full compile + link | 10 min 41 s wall (8,294 s CPU); largest compiler process 2.0 GB |
| Link alone (ld.lld) | 3.2 s, 6.6 GB peak RSS |
| `libmain.so` | 2.12 GB with the NDK's default `-g`; 330 MB with the debug info stripped (`.text` 302 MB) |
| APK | 323 MB; both libraries stored uncompressed, 16 KB aligned (`zipalign -c -P 16`) |

`libmain.so` exports one symbol, `SDL_main`; its LOAD segments are 16 KB aligned (`-z max-page-size=16384`).

## Controls

- **A controller** (Bluetooth or USB): SDL's game controller, on the game's pad port 0. Tested: an Xbox
  Series X pad over Bluetooth on the Pixel (no rumble: Android gives SDL none for it there).
- **Touch** (`android/app/src/main/java/io/github/timboat/desrecomp/TouchControls.java`), drawn over the
  game while no controller is connected: a floating left stick (a thumb anywhere in the lower left), the
  camera (a drag anywhere on the right half that is not a button), ✕ ○ □ △ and R3 (lock on) at the lower
  right, L1 / L2 and R1 / R2 in the top corners, a D-pad on the left, SELECT / START at the top, MENU (the
  Settings menu) beside them, and MOD with the mod menu on. Its state
  goes to cellPad's port 0 (`ps3_pad_touch_set`, merged after the keyboard as the keyboard is with a pad),
  so touch, a controller and a keyboard can be used together. Tested on the Pixel.
- **Keys** (a keyboard, or adb): `input.toml`'s layout; `adb shell input keyevent --longpress KEYCODE_ENTER`
  is START (a plain keyevent is down and up within one event pump: the game never sees it).

## Icon

`build_apk.sh` makes the launcher icon from your disc's `PS3_GAME/PIC1.PNG` and `ICON0.PNG` (`android/make_icon.py`,
needs Python with Pillow; `DES_GAME` names another game folder) into `android/app/build/game-res`, an adaptive icon
the launcher masks to its own shape. Without them the APK keeps SDL's icon. Like the APK, it is never committed.

## Run

Saves: `files/gamedata/dev_hdd0/home/00000001/savedata/BLUS30443DEMONSS005`. To bring one from the PC:
`adb push <gamedata>/dev_hdd0/home/00000001/savedata/BLUS30443DEMONSS005 <files>/gamedata/dev_hdd0/home/00000001/savedata/`
with the game stopped (`adb shell am force-stop io.github.timboat.desrecomp`).
On Android 13 (the Thor) adb cannot write into the app's own folders ("remote fchown failed"): run the game once
(it makes and opens up the folders), stop it, push the save to `/sdcard/.desrecomp_stage/` and copy it in with the
phone's shell (`adb shell cp -r /sdcard/.desrecomp_stage/BLUS30443DEMONSS005 <files>/gamedata/dev_hdd0/home/00000001/savedata/`).
Start the game twice first: a start opens up what the one before it made. Move the game's own fresh save folder aside if it made one. `push_game.sh` stages the game the same way:
adb push cannot make folders under Android/data there ("remote secure_mkdirs failed").

`android/android_main.cpp` does what `linux/native/play.sh` does: the environment (the drives under the
app's external files folder, the HDD1 cache wiped, the Vulkan renderer's settings), the logs in
`files/logs/last_run_out.txt` / `last_run_err.txt` (unbuffered), then the boot harness on
`files/game/PS3_GAME/USRDIR/EBOOT.elf`. Defaults: 30 fps, no movies (`PS3_NO_SAIL=1`: no FFmpeg on Android
yet), straight to the title screen (`DES_SKIP_INTRO=1`), full screen. `files/des.ini` (KEY=VALUE lines,
pushed by `push_game.sh` from `android/des.ini`) overrides any of them and the first screen's `files/launcher.ini`;
`KEY=` with nothing unsets one.
Every 10 s the game log and logcat (tag `DeS`) get the process's peak and current memory (`[mem] VmHWM`).

```sh
adb logcat -s DeS
adb shell cat /sdcard/Android/data/io.github.timboat.desrecomp/files/logs/last_run_err.txt
```

## What differs from the Linux build

- `project/CMakeLists.txt`: on `ANDROID`, a shared library named `main` (what SDLActivity loads) with
  `android/android_main.cpp`; the boot harness's `main` is compiled as `ds_boot_main`; hidden visibility;
  SDL2, libandroid and liblog; `-z max-page-size=16384`. The 64-byte code alignment applies as on Linux.
- `patches/ps3recomp-local.patch` (all `__ANDROID__`-guarded):
  - `boot_main.cpp`: the main guest thread gets its own 256 MB stack (as on macOS, without the run loop):
    SDL_main runs on a Java thread with a small stack.
  - `win32_compat.c`: thread affinity through `sched_setaffinity(pthread_gettid_np())` (bionic has
    `pthread_setaffinity_np` only from API 36).
  - `cellFiber.c`: no fibers (bionic has no ucontext routines); CreateFiber fails. Demon's Souls does not
    use libfiber.
  - `rsx_vulkan_backend.c`: BC1-3 (DXT) textures when the device can sample those three formats, even if
    it reports `textureCompressionBC` false (PowerVR); a Vulkan 1.1 instance on Android, and the device's
    vendor / device id and driver name / version string in the log (the driver line on Android only); the
    pipeline cache on disk and the direct one-call present (Performance, above).
  - The toolkit's CMake stops when glslang is missing on Android (the game would draw black).
- `timespec_get` needs API 29, the minimum here (`ANDROID_PLATFORM=29`).

## Known open points

- The aarch64 Linux signal / context code in `win32_compat.c` has never run; on Android its handlers sit
  behind ART's libsigchain, and the thread-park signal (`SIGRTMIN + 4`) may clash with one ART uses.
- SDL's window and event pump run on the vblank ticker thread, not SDL_main's.
- In the background the game waits (SDL blocks the thread that pumps its events) but its other threads
  keep their state; Android may still end the process if it needs the memory.
- The boss rush timer (image overlay) and its text lines are placed inside the letterboxed picture, not over the bars (since the window-shape work, NOTES fix 249).
- The compositor rotates every frame (preTransform IDENTITY); pre-rotating in the backend would save that.
- After SDL_main returns, the app's process stays (SDLActivity); `adb shell am force-stop` before a new run.
  For the same reason the first screen cannot restart the game with new choices: the app has to be closed.
