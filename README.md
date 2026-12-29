# Demon's Souls — native PC port (ps3recomp)

A native PC build of **Demon's Souls** (PS3). The game's PPU and SPU code is statically recompiled to C/C++
with [ps3recomp](https://github.com/sp00nznet/ps3recomp) and runs as a normal x64 program on a PS3 runtime and
a Direct3D 12 renderer (Vulkan on native Linux, Metal on macOS). It is not an emulator.

> **No game files are included.** This repo holds only tools, patches and build scripts. SETUP builds the game
> on your PC from **your own disc image**.

**Discord:** [discord.gg/aNVrZTHdz](https://discord.gg/aNVrZTHdz) for questions, setup help and screenshots.
Bug reports (with a REPORT.bat zip) work best as a GitHub issue. Thanks to MrSuS60 for having me in their
Discord, and a special thanks to zackcage6, who has been an immense help in testing and polishing.

## Status

- **The whole game is playable**, with sound, music and movies, on keyboard + mouse or an Xbox controller.
- **60 fps** is recommended (50 on a 100 Hz screen). 30, uncapped and custom rates work too; above 60 there
  are still known bugs (the sound can drift out of sync).
- **Windows, Linux (native or Proton), Steam Deck and macOS** all play. Android is in an early phase.
- **Four discs:** USA, Europe, Asia and Japan ([supported discs](#supported-discs)).
- **Extras:** boss rush, an item and enemy randomiser, Easy mode, god mode, OmniRoll, mana regen, texture packs, model import, and an Arabic
  translation.
- **HDR10 output (Windows):** on an HDR screen with Windows HDR on, the launcher's **HDR output** setting
  (Play page, More picture options) sends the game in HDR10; dark places stay readable the way Windows HDR shows them.
- **Trophies:** the game's own PS3 trophies pop up in the game when you earn one (icon, grade and name, with
  the Platinum awarded once you have the rest), and the launcher's **Saves & trophies** page lists them all.
- **Seamless co-op (experimental):** two players in one world, hosted from the launcher,
  with no official servers. See [docs/COOP.md](docs/COOP.md).

The full development log is [docs/NOTES.md](docs/NOTES.md).

## Supported discs

SETUP reads which disc it is and picks the matching patch by itself. Use a separate folder for each disc; each
keeps its own saves.

| disc | serial | text | Redump page (disc key) |
|---|---|---|---|
| USA | BLUS-30443 | English | [16199](http://redump.org/disc/16199/) |
| Europe | BLES-00932 | English, French, German, Spanish, Italian | [28776](http://redump.org/disc/28776/) |
| Asia | BCAS-20071 | English, Korean, Traditional Chinese | [63200](http://redump.org/disc/63200/) |
| Japan | BCJS-30022 | Japanese | [59863](http://redump.org/disc/59863/) |

- **Language:** pick it under **Language** in the launcher, or set `PS3_LANG` (`en`, `fr`, `de`, `es`, `it`, `ko`,
  `zh-t`, ...). The Windows and Linux launchers start with English; a game started with `PLAY.bat` or `play.sh` and no
  `PS3_LANG` uses the language of your PC. A language the disc does not have gives English. The
  Japan disc is always Japanese. The [Arabic translation](#arabic-translation) can be chosen on every disc.
- **Europe** is tested through Proton (setup, the tutorial at 30 and 60 fps, the French text). Native macOS: the install
  and a new game into the tutorial (2026-12-05, the version before this one). Not tested yet:
  boss rush, the PC Remaster mod, and the native Linux and Android builds. This version on Windows: one saved character in
  Stonefang Tunnel, with breaking objects and an explosion (2026-12-26).
- **Asia and Japan** are earlier builds of the game, with their own patches (`patches/asia/`, `patches/japan/`).
  Tested through Proton: setup, the tutorial at 30 and 60 fps, the languages, the start of boss rush. Co-op
  works with update 1.04 (below), not on the disc's 1.00. Native macOS, both discs with update 1.04: the install and a new game
  into the tutorial (2026-12-05, the version before this one). Not tested yet: the native Linux and Android builds. This version on Windows, both discs,
  1.00 and 1.04: the same short test as Europe. On Japan, boss rush's prompts are in
  English, and Cross confirms as on the other discs.
- **Update 1.04 (Asia and Japan):** these two discs have an official update, 1.04, that their players use. SETUP
  installs it over the disc's files and builds the updated game: it finds the update's `.pkg` next to the disc
  image, in the `updates` folder or in Downloads (from [rusty-psn](https://github.com/RainbowCookie32/rusty-psn),
  for example), or offers to download it from Sony's own update server (48 MB; it only works with the disc).
  1.04's code is the USA build's, so it gets the USA edits (`patches/asia104/`). `SETUP.bat --no-update` keeps
  the disc's 1.00. The native macOS and Linux installs take it too: their installer windows have an "update
  1.04" box (ticked by default); by hand, `DES_UPDATE=0` keeps 1.00. The boss rush, co-op and PC Remaster
  copies follow the update. Tested through Proton on both discs: setup with the download, the tutorial at 30 and
  60 fps, the languages, the button icons, boss rush, co-op, PRESS ENTER on the title. Native Linux on both discs
  (and DES_UPDATE=0 on Asia). Native macOS on both discs: the install with the
  download and the start of the tutorial, not a `.pkg` you already have or `DES_UPDATE=0`. A "no" to the update is remembered
  (`game/.no_update`); `SETUP.bat --with-update` installs it later.

## What you need

| | Windows | Linux / Steam Deck | macOS |
|---|---|---|---|
| **computer** | Windows 10/11 x64, a Direct3D 12 GPU, a CPU with AVX2 is recommended (Intel Haswell 2013 / AMD Ryzen or newer); older CPUs still build, without it. The optional x86-64-v3 build needs AVX2, BMI1/2, FMA, F16C, LZCNT, MOVBE | x86-64 with a Vulkan driver, or a Steam Deck | Apple silicon |
| **free space** | about 14 GB | about 14 GB (Steam Deck: about 22 GB, with the build container; the Proton build: 25 GB) | about 14 GB |
| **tools** | none: SETUP fetches portable ones | the compiler + libraries from your package manager | Xcode tools + Homebrew libraries |

- **Your disc image** (any of the [four discs](#supported-discs)): a `.iso`, a Redump `.zip`, or a dumped folder
  with `PS3_GAME` in it. An encrypted image also needs its **disc key**: the `.dkey` file from the dump, or the
  "Disc Key" line on the disc's Redump page.
- **An internet connection** the first time, and a plain folder path (no `[ ]` or `&`).
- **What gets downloaded:** everywhere, ps3recomp and the PS3 keys for `EBOOT.BIN` (from
  [RPCS3](https://rpcs3.net)'s public source). On Windows also portable Python, Git and LLVM with Microsoft's SDK
  via [xwin](https://github.com/Jake-Shadle/xwin), checksum-verified, into the game folder's `deps\`. **Nothing is
  installed on your PC** and no admin rights are asked for (an installed Git, or Visual Studio 2022 + LLVM 17+,
  is used when there is one). On Linux the compiler and the libraries the game links come from your package
  manager (CMake, Ninja and Python come portable); on a Mac Xcode's tools and Homebrew's libraries.
- **After the setup and after every update** the setup deletes what only it needed (RPCS3, xwin.exe, downloaded
  archives, the PS3 key file, the lift's staging files) and keeps the compiler and what updates need, so an update
  compiles only what changed and needs no other download. `set DS_KEEP_SETUP_TOOLS=1` (or
  `"keep_setup_tools": true` in `setup\local_config.json`) keeps everything; `setup\cleanup.py --dry-run` lists
  what would go.

Each release has one download per system: `-Windows.zip`, `-Linux.zip` (plus the setup AppImage) and
`-macOS.zip`.

## Install

### Windows

1. Download **`DemonsSoulsRecomp-<version>-Windows.zip`** from the newest
   **[release](https://github.com/timboat/demons-souls-recomp/releases/latest)** and unpack it, e.g. to
   `C:\Games\DemonsSouls`.
2. Start **`DemonsSoulsLauncher.exe`**. The first time, Windows may say "Windows protected your PC" (the launcher
   is not code-signed): press **More info**, then **Run anyway**. It needs Microsoft Edge WebView2, which Windows 11
   and most Windows 10 PCs have; without it the launcher says where to get it, and `PLAY.bat` still starts
   the game.
3. The launcher opens its **Install** screen: keep the folder (or choose another one; the port is copied there),
   then pick your disc image (`.iso`, Redump `.zip` or a dumped folder) or drop it on the window. If the image
   needs its disc key, type the 32 characters from its Redump page (or pick the `.dkey` file).
4. On **Ready**, tick the box for Microsoft's C runtime + Windows SDK licence (the compiler needs them) and press
   **Install**. Everything it downloads goes into the game's folder; nothing is installed on Windows. The steps,
   downloads and time left are shown in the window, and no console window opens.
5. When it says **Ready to play**, press **PLAY**.
6. **Free up the disc image's space (optional).** When the setup has proved that the finished game no longer needs
   your disc image (every step runs again with the image forbidden), that last screen offers to move *that one
   file* to the Recycle Bin. **Keep it** changes nothing. A folder dump is never deleted for you. Keep the image if
   you may want to install again or [repair](#missing-or-damaged-game-files) a damaged `game` folder; the Recycle Bin frees the space only
   once it is emptied, and a file too big for it is only deleted for good after a second question.

If something fails, the window says what and offers **Try again** (finished steps are skipped) and **Copy report**.
Closing the window mid-setup asks first; the next start offers **Continue**. **Updating:** the launcher checks
for updates at start; **Update now** downloads the new version, shows what has to be recompiled and builds it in
the window. Game files, saves and settings (`launcher.ini`) are kept.
The older `DemonsSoulsLauncher-classic.exe` is gone: an update removes it (on a PC without WebView2 it stays,
but is no longer updated), so point a shortcut to it at `DemonsSoulsLauncher.exe` instead.
`SETUP.bat` and `BUILD.bat` still work from a console for those who prefer it, with the same steps.

<details><summary>What SETUP does</summary>

| step | what | time* |
|---|---|---|
| 1 | extracts and decrypts the game files into `game/` | 2–5 min |
| 2 | decrypts `EBOOT.BIN` → `EBOOT.elf` and checks it is the tested version | seconds |
| 3 | fetches ps3recomp at the tested commit and applies this port's runtime patch | < 1 min |
| 4 | recompiles ~94,000 PPU functions + 12 SPU programs into `port/` | 2–4 min |
| 5 | applies this port's edits to the recompiled code | seconds |
| 6 | compiles `DemonsSoulsRecomp.exe` and the launcher | 10–30 min |

\* on a fast 16-core PC.
</details>

### Linux / Steam Deck: native (recommended)

The game as a Linux program drawn with Vulkan, no Proton. On the Steam Deck five of the seven archstones hold
60 fps; the heaviest spots run at 48–56 ([frame rates](docs/LINUX_NATIVE.md#steam-deck-frame-rates)).

1. Open a terminal (Steam Deck: in desktop mode, Konsole) and type
   `git clone https://github.com/timboat/demons-souls-recomp && cd demons-souls-recomp`. Or unpack the release's
   Linux ZIP and `cd` into its folder.
2. In that folder run `linux/native/install.sh` as your regular user. Its window asks for your disc image and disc key, then
   **Install** does the rest: a missing compiler or library comes from your package manager after one password
   prompt (Arch, Debian / Ubuntu, Fedora; on SteamOS a build container); Python with Tk, CMake and Ninja come
   portable into the folder. Then the build. Run it again after a failure. When it is done and the installer has
   proved that the game no longer needs your disc image, it offers (Keep is the default) to move that one file
   to the trash.
3. Play from the applications menu or `python3 linux/native/launcher.py`. The launcher keeps your settings,
   updates and rebuilds, and **Add to Steam** makes a game-mode shortcut. `linux/native/play.sh` starts the game
   directly.

Details: [docs/LINUX_NATIVE.md](docs/LINUX_NATIVE.md).
   **On a Steam Deck, start the game from Steam** (game mode, or the library in desktop mode) after *Add to Steam*.
   Started from the launcher or a terminal in desktop mode, the Deck's own controls act as a mouse and keyboard,
   because Steam uses its desktop layout there.

### Linux / Steam Deck: through Proton

The Windows build under Steam's compatibility layer. Use it if the native build does not work for you.

1. Download `DemonsSoulsRecomp-Setup-x86_64.AppImage` from the newest
   [release](https://github.com/timboat/demons-souls-recomp/releases/latest) and make it executable
   (`chmod +x`, or right-click → Properties → Permissions).
2. Run it. It asks for your disc image and key and builds into `~/DemonsSoulsRecomp` (`DS_HOME=` for another
   folder, e.g. an SD card): 10–30 minutes on a desktop, 1–2 hours on a Steam Deck.
3. It offers to start the game. To play later, run the AppImage again (or `linux/play.sh` in the game's folder).
   To update, download the newest AppImage and run that one: your game files and saves stay.

Steam game mode and troubleshooting: [docs/LINUX.md](docs/LINUX.md).

### macOS (Apple silicon)

A native arm64 build on Metal, by erikomis. It plays smoothly but is behind on some features.

1. `xcode-select --install`, then with [Homebrew](https://brew.sh):
   `brew install sdl2 glslang spirv-cross ffmpeg python@3.12` (CMake and Ninja come with the setup's Python
   environment).
2. Get this repo (`git clone`, or the release's macOS ZIP) and in its folder run
   `DES_ISO="/path/to/image.iso" mac/install.sh` (a Redump image also needs `DES_KEY=<32 hex digits or the .dkey>`).
   After a failure, run it again: it continues where it stopped.
3. Play: open `DemonsSoulsLauncher.app` in the folder (the install builds it), or run `mac/play.sh`. There is
   no on-screen keyboard yet: the launcher's Name box, or `DES_NAME=<name> mac/play.sh`, names your
   character. `mac/launcher/` has a desktop app that does all of this without a terminal. It is not in the
   download as an app: build it once with `cd mac/launcher && npm ci && npm run tauri build` (Node 20+, Rust and
   the Xcode Command Line Tools; the `.app` is in `src-tauri/target/release/bundle/`). Its **Install into**
   picks the folder (another drive, for example; the default is `~/Library/Application Support/demons-souls-recomp`).

Controls and what is still missing: [docs/MACOS.md](docs/MACOS.md).

### Android (experimental)

An arm64 APK you build yourself from your disc, in one step after the normal setup: `ANDROID.bat` on Windows,
`android/setup.command` on a Mac, `android/setup.sh` on Linux, with the phone or handheld connected by USB. It gets
the Android tools it needs (it asks first), builds the app, installs it and copies your game files over. The app
opens on a screen with the frame rate (30 / 40 / 60), boss rush and a few picture choices. It plays at a steady
30 fps on a Pixel 10 Pro XL and an AYN Thor with a controller or touch controls; 40 fps holds on both, and 60 runs
at 60 in lighter areas and the mid-40s in heavy ones. **Never share the APK:** it contains the game's code.
With no computer, the game can also be built on the device itself (Termux, Android 11 or newer, 16 GB tested;
less tested than the computer route). Guide: [docs/ANDROID.md](docs/ANDROID.md).

## Play

**Native Linux:** start *Demon's Souls (native)* from the applications menu; its launcher has its own window. It runs at
30, 60 or unlimited fps, and keys are changed in `linux/native/input.toml`. Texture packs, G-Sync, HDR and the
keyboard / Xbox button icons are not in that build yet ([what is missing](docs/LINUX_NATIVE.md)). The rest of this
section describes the Windows launcher.

Start **`DemonsSoulsLauncher.exe`** and press **PLAY**. The launcher holds every option and saves them in
`launcher.ini`; *Extra variables* (under Troubleshooting) takes any `NAME=value` switch, and `--play` starts the game straight away (for a
shortcut). Without the launcher, set the switches before running `PLAY.bat`.

| launcher option | switch | what it does |
|---|---|---|
| *Frame rate* | `DES_FPS=30\|50\|60\|unlimited\|31-240` | Auto = an even rate for your screen (60 on 60/120/240 Hz, 50 on 100, 72 on 144). Game speed is right at any rate |
| *G-Sync / FreeSync* | `DES_VRR=1` | lets a variable-refresh monitor follow the frames; leave it off on other screens (tearing) |
| *Resolution* | `DES_RES_SCALE=0.5\|0.6667\|1.25\|1.5\|2\|3\|4` | the size the game is drawn at: 360p (`0.5`) and 480p (`0.6667`) below 1280x720 for weak GPUs and handhelds, above it 1.5 = 1080p, 2 = 1440p; *Sharper shadows* = `LD_RES_SCALE_SHADOW=1` (above 1x only). The launcher writes these as numbers, so a game build from before 360p / 480p just stays at 1x |
| *Window size* | `DES_SIZE=<width>x<height>` | the size the window opens at, in real pixels (not changed by Windows display scaling): nothing set = 1280x720 (made larger by the display scaling, as before); the 4:3 sizes 640x480, 800x600, 960x720, 1024x768, 1280x960, 1440x1080, the Steam Deck's 1280x800, and 1600x900, 1920x1080, 2560x1440 |
| *Picture shape* | `DES_ASPECT=letterbox\|stretch\|crop` | what the 16:9 picture does in a window of another shape: nothing set = letterbox on Windows (all of it, black bars; native Linux and the Deck fill the window = stretch, `DES_ASPECT=letterbox` for the bars), stretch fills the window, crop fills it and cuts the edges |
| *Upscale filter* (More picture options) | `DES_UPSCALE=nearest` | how the picture is enlarged to the window: nothing set = smooth, nearest = hard square pixels |
| *Game* | `DES_GAME=game_remaster\|game_mod`, `DES_BOSS_RUSH=1`, `DES_RANDOM=items\|enemies\|both` | the PC Remaster mod, your imported models, [boss rush](#boss-rush) or the [randomiser](#randomiser) |
| *Skip the intro* | `DES_SKIP_INTRO=1` | starts at PRESS START; story movies still play |
| *(Extra settings only)* | `DES_SKIP_NOTICE=1` | the auto-save notice at start is not shown, the logos and the opening movie still are (*Skip the intro* skips the notice too) |
| *(Extra settings only)* | `DES_SPEED=0` | turns off most of the quicker code for breaking objects, explosions and particles (Windows and native Linux, all discs; on by default). Try it if something moves or looks wrong there, and please report it, also when it makes no difference: some of it is chosen when the game is built ([build options](#troubleshooting)) |
| *QoL Fixes: Easy mode* | `DES_EASY=1` | hits take half your HP (F7 in game; `DES_EASY_DAMAGE=1-99` sets the percent) |
| *QoL Fixes: Mana regen* | `DES_MANA_REGEN=1` | 3 MP a second while alive (`DES_MANA_REGEN_RATE` = MP a minute) |
| *QoL Fixes: OmniRoll* | `DES_OMNIROLL=1` | locked on, you roll where the stick points instead of in 4 directions ([mods](#mods)) |
| *Dump textures* | `LD_TEX_DUMP=1` | saves every texture drawn, for texture packs |
| *Smooth GPU power* | `LD_GPU_WARM=2` (1-4) | only if your PC switches off while the port runs: keeps the GPU's power draw steady |
| *Picture filters* (More picture options) | `PS3_AA=fxaa\|smaa`, `PS3_SHARPEN=0-1`, `PS3_VIBRANCE=-1-1`, `PS3_CONTRAST=0.5-1.5`, `PS3_LUT_PRESET=warm\|cool\|film\|vivid`, `PS3_VIGNETTE=0-1`, `PS3_GRAIN=0-1`, `PS3_ANISO=2-16` | anti-aliasing (FXAA or SMAA), sharpening (AMD CAS), colour and texture filtering; the same switches on Windows, Linux and the Mac. Your own ReShade-style LUT: `PS3_LUT=<file.png>` (1024x32), `PS3_LUT_STRENGTH=0-1`; a gamma override: `PS3_DISPLAY_GAMMA=0.5-1.5` |

Window size, picture shape and the upscale filter need a game build that has them; an older build ignores them.
Also: `DES_MOVIES=0` skips movies, `DES_FULLSCREEN=1` starts fullscreen, `DES_CUT_BLEND=0` restores the 30 fps
cutscene camera, `DES_UI_EDGE=off` restores the old sampling of HUD and menu edges above 1x. Saves go to `gamedata/`, logs to `logs/`.

### Controls

An Xbox (XInput) controller works when plugged in. A DualSense or DualShock 4 should work too, with no extra
tool: the build puts SDL2.dll beside the game for this. This is new and not yet tested with a real pad. A
DualShock 3 needs a Windows driver that SDL supports and is untested. Steam Input and DS4Windows work as before. `PS3_PAD_SDL=0` turns the direct PlayStation support off.
Keyboard + mouse work alongside the pad, and whichever you touch last takes over. Vibration stops while the
game window does not have the focus.

| key | action | key | action |
|---|---|---|---|
| WASD | move | mouse (or IJKL) | camera (click to capture) |
| left mouse / Shift | attack / strong attack | right mouse / Ctrl | block / parry |
| Space | roll / dash / back | E | interact / confirm |
| F / R | two-hand / use item | Tab / middle mouse | lock on |
| arrows | switch items | Enter / Backspace | Start / Select |
| Esc or F1 | release the mouse | Alt+Enter / F11 | fullscreen |
| F7 | Easy mode | F9 | god mode |
| F2 (pad: hold Select) | Settings menu | | |

- **Menus:** the mouse is a pointer (not on the Asian and Japanese discs without update 1.04): hover selects, left click confirms or switches a category tab, right click goes back, the wheel scrolls.
- **Settings menu:** F2, or Select held for half a second (in the game's own menus a short press; on Android the MENU button),
  changes the picture, frame rate, sound and QoL options while you play. The game does not pause. What needs a new start
  says so. The choices are kept in `menu_settings.ini`, and the launcher takes them over once the game is closed.
  `DES_SETTINGS_MENU=0` turns the menu off.
- F7, F8 and F9 work in the Windows build (also through Proton). Native Linux: the launcher's Easy mode and God mode boxes.
- **Button icons** (not in the native Linux build) follow what you used last: keys, or Xbox buttons for a controller (`LD_TEX_KBM`, `LD_TEX_PAD`
  to fix one).
- **Keys go by position**, so AZERTY uses ZQSD (`PAD_KEYS_BY_LETTER=1` = by letter). Change any key under
  **Controls** in the launcher; the prompts and the title's *PRESS ENTER KEY* follow.
- Mouse sensitivity: `PAD_MOUSE_LOOK_SENS=0.0012`. The cursor hides after 2 s of play (`DES_CURSOR_IDLE_MS`).

### Boss rush

Pick *Game: Boss rush* in the launcher (`DES_BOSS_RUSH=1` elsewhere) and make a new character. You skip the
tutorial and start in the Nexus in soul form with 7,000 souls, and Boldwin sells every weapon, armour piece, ring
and upgrade material, priced by tier.

- **Each world's archstone** offers its next unbeaten boss and puts you at the fog gate; after a kill it offers
  the next one or *Return to the Nexus?* Dying puts you back at the same fog in body form.
- **The Nexial Binding** takes you back to the Nexus and keeps your souls.
- **The timer** starts at the first fog and pauses on loading screens and cutscenes. Splits and the final time
  go to `bossrush\splits.txt` and `bossrush\results.txt`. The run ends when King Allant dies.
- **Boss rush souls** (2x by default; 3, 5 or 10): every enemy gives that many times its souls, and the timer
  says so.

It has its own saves in `bossrush\` and its own `game_bossrush\` (hard links, no extra space).

### Randomiser

**Randomiser (items):** pick *Game: Randomiser (items)* in the launcher (`DES_RANDOM=items` elsewhere) and make a
new character. Every
item lying in the world (on the ground, on corpses, in chests) and every demon's soul a boss gives -- about 540 in
all -- is swapped with another one: a boss gives whatever landed in its place, and its soul lies somewhere in the
world. Keys stay where they are, so nothing needed to get through is moved. Enemy drops, shops and NPC gifts are as
in the normal game.

- **Starting equipment** is random too: each of the ten classes gets any weapons, bows or shields in its hands,
  random armour, and other spells if it has them. The class can always use them with its stats (some weapons only with
  both hands), has at least one melee weapon, and is not overloaded. Stats, rings and supplies stay. It takes effect when you create a character. `DES_RANDOM_START=own` keeps the normal equipment.

- **Runs:** each playthrough is a run with its own world and saves. Under *Run* in the launcher, pick one to go on
  with it (its mode and enemy HP come back with it) or *New run* for a fresh world. Without the launcher:
  `DES_RANDOM_RUN=2` (a number; default: the last one played, else 1).
- **The seed** of a run is made the first time and kept in `random\runs\<n>\seed.txt`, so its world stays the same
  between sessions. `DES_RANDOM_SEED=<any text>` gives the chosen run that seed (the same text gives the same world
  on every PC); `DES_RANDOM_SEED=new` gives it a new one.
- **Spoilers:** `game_random\RANDOM_SPOILER.txt` lists every place and what it holds now, and what each class starts
  with.

**Randomiser (enemies)** (`DES_RANDOM=enemies`; *items + enemies* is `both`): every ordinary enemy in the worlds and
the tutorial becomes a random enemy type from anywhere in the game -- a Plague Rat where a Dregling stood, a Skeleton
on the Boletarian walls. Bosses, Phalanx's blobs, the dragons, crystal lizards and human characters (NPCs, phantoms)
stay. Each area gets at least six types (or as many as it had), and look-alikes such as the four kinds of Giant Bearbug
count as one, so they do not turn up more often than others. The AI scripts of the
enemies moved in are copied into each world, so they can act there.

- **Enemy HP** (*Matched* by default): a new enemy has the HP of the one it replaced, so an area stays about as hard
  as before. *Their own* (`DES_RANDOM_HP=own`) keeps each enemy's own HP. Souls and drops are the new enemy's own.

Its saves are in `random\runs\<n>\gamedata` (saves made before runs existed become run 1) and it has its own
`game_random\` (hard links, no extra space), rebuilt when you change to a run with another seed or setting.

### Arabic translation

Experimental. Made for this port with **MrSuS60**, **zackcage6** and other native speakers from the Discord:
menus, items, dialogue and subtitles right to left, the title logo and movie. Pick **العربية (Arabic)** under
**Language** in the launcher. The first time, it is built from your own game files, a few minutes with the movie (the
originals are kept in `game/arabic_backup`); English puts them back. Without the launcher:
`.venv\Scripts\python translations\translations.py apply ar` (`apply en` to undo; run it again after an update); on the
European and Asian discs also start the game with `PS3_LANG=en`.
Pictures with text (NOW LOADING, area titles) are still English.

It was made and tested on the USA disc. It is offered on the European, Asian and Japanese discs too, where it takes
the place of English (Japanese on the Japan disc) but has not been tried in the game yet; a few strings those discs
word differently stay as they are. What to look at, on the European disc for example, and how to check a translation:
[translations/README.md](translations/README.md).

## Mods

- **Mods folder:** to install a mod, put its archive as downloaded from Nexus Mods (`.zip`, `.7z` or `.rar`) in
  `mods\` and play the normal game. Nothing else is needed: do not unpack it, and if the mod's page says to
  "replace the files", skip that. The launcher lists the archives in the folder under *Mods / texture packs*.
  Mods are played through `game_mods\`, a hard-link copy of `game\` (your game files are never changed): take an
  archive out to undo it. Archives load in name order, and the later one wins a file both change. Archives with programs in them (randomisers), RPCS3 patches and ReShade presets are not
  used, and the start-up messages say why. `DES_MODS=0` plays without mods. See `mods\README.txt`.
  Your saves are copied to `gamedata\mod_backups\` whenever the set of mods changes.

  **Tested mods** (Nexus Mods, Demon's Souls; USA disc unless said; 2026-12-04):

  | Mod (Nexus mod no.) | Status |
  |---|---|
  | Boletaria Reborn v2.1, all 4 versions (11) | Works (pick one). Also on Asia. Its `.rar` needs 7-Zip or unrar on Linux |
  | Boletaria Reborn v2 Golden Nexus (11) | Works |
  | Disable Depth of Field (1) | Works; replaces Boletaria Reborn's depth-of-field files |
  | Free Leveling (100) | Loads (it makes levelling up cost 0 souls; the level-up screen was not tried); USA / Europe only |
  | Monk's Head Wrapping Shop (15) | Works (Former Royal's Wife sells it); USA / Europe only |
  | Removed Armor Restrictions (77) | Works; also changes how worn armour looks. USA / Europe only |
  | HD Equipment v1.2 (141) | Works (sharper at higher resolutions) |
  | Enhanced Face Textures (112) | Loads |
  | HD Font (7) | Works (sharper text at higher resolutions); USA / Europe only |
  | HemEnv Lighting (70) | Works |
  | Modern Loading Screens (71) | Works |
  | Royal HUD, all 6 versions (57) | Works (pick one); stacks with the other HUD mods. Its art has no L / R / square badges on the item slots and no eye icon beside the area name (checked in Big Status Icons); `DES_MOD_HUD_ICONS=1` draws key / Xbox badges on the slots |
  | Soul values (51) | Works; stacks with the HUD mods |
  | Gray outline removal (8) | Partly: the line around loading screens turns dark instead of going away |
  | Open Nexus Pantheon (18) | Loads |
  | The Nexus Reimagined 0.2.4 WIP (136) | Works; USA / Europe only |
  | Warpmod (32) | Loads (its archstone warps were not tried); `mods\choices.txt` picks the version |
  | DeS Randomiser (22), Demon's Souls Remastered ReShade preset (42) | Not supported (a program / a picture filter) |

  Free Leveling, Monk's and Removed Armor Restrictions all change the same param file: only the last one in name
  order counts.
- **PC Remaster** by fromsoftserve (Nexus Mods, Demon's Souls mod 106): download its zip and run
  `.venv\Scripts\python tools\install_remaster.py "path\to\the mod.zip" --apply`. It makes `game_remaster/`
  from hard links (no extra space); pick it under *Game*.
- **OmniRoll** ("Omnidirectional Roll" by hamzafallahi, mod 192) is built in: tick it in the launcher. The
  backstep, stamina, i-frames and roll speed are the game's own.
- **Texture packs** (not in the native Linux build): tick *Dump textures* and play; files land in `textures\dump\` as `<KEY>_<w>x<h>_<format>.png`.
  Put an edited file whose name starts with the same KEY in `textures\replace\` (`.dds` loads faster than PNG).
  See `textures\README.txt`.
- **Models:** `tools\flver_tool.py export <file>` writes glTF for Blender; `import` writes `game_mod\` (play it
  with *Game: My models*, delete the folder to undo). See `models\README.txt`.

Packs and models are the game's art; share them only where that is allowed.

## Experimental: mod menu (USA disc; Linux, macOS, Windows and Android) and true aspect ratio (all discs)

Set as environment variables for `linux/native/play.sh` (the mod menu also for `mac/play.sh`, or the Mod menu switch
of the Mac's launcher app; on Windows the **Mod menu** box in the launcher, or `DES_MODMENU=1` in Extra settings; on Android the **Mod menu** row of the app's first screen):

- `DES_MODMENU=1`: an in-game menu, opened with **F10** or **Select + L3** (on a keyboard: Backspace + C). Not with
  boss rush or co-op. On Windows F9 / F7 (god / easy mode) then switch the menu's own rows.
  Its Teleport page has a **Developer maps** list: the test maps and leftovers FromSoftware left on the disc. Nothing is
  saved while you are in one. Your save is backed up once per session, before the first such trip or other change from
  the mod menu. Northern Limit 3 has no floor on the disc: you fall.
- `DES_DEBUG_MENU=1` (with the mod menu): **the game's own debug menu, brought back by
  [gibbed](https://github.com/gibbed/DemonsSoulsDebug).** Open it on the mod menu's Player page and close the mod menu.
  D-pad, Cross and Circle use it. SELECT gives the buttons back to the game, SELECT again closes it. It can change your progress: copy your save first. Much of it is
  in Japanese, and some entries do nothing.
- `DES_DEBUG_TITLE=1`: the title debug menu in place of the title screen, with Map Select. Also gibbed's work.
- `DES_SCREEN=4:3` (also `5:4`, `16:10`, `21:9`, `window`): the game draws the world for that shape instead of
  stretching 16:9. Limits: [docs/LINUX_NATIVE.md](docs/LINUX_NATIVE.md).

## Missing or damaged game files

The setup records every file of your disc (size and checksum) in `game/.disc_record.json`. A repair compares the
game folder with that record and reads only the missing or damaged files back from your disc image or dumped folder.
Running SETUP again only warns when files are missing or have the wrong size. The one exception: if `EBOOT.BIN` is
missing, SETUP repairs the bad files itself without asking.

- **Windows:** close the game, then press **Check and repair game files** in the launcher, under Troubleshooting, or
  run **`REPAIR.bat`**. You can drag your disc image onto `REPAIR.bat`.
- **Linux and Mac:** `.venv/bin/python setup/repair.py` in the port's folder. Add `--image PATH` if the image moved.
- **AppImage (Steam Deck / Proton):** run the AppImage with `repair`. Give `--image` a full path.

`check` only reports. `repair` replaces after asking. `--full` also compares the content of every file, which takes a
few minutes and finds damage that keeps the size. Examples: `REPAIR.bat check --full`, `REPAIR.bat repair --full`.

- It needs the disc image only when something has to be replaced. An encrypted image also needs its disc key.
- An image of another disc or with other content is refused before any game file changes.
- Saves, `gamedata`, mods, texture packs and files you added are not touched. A file of the disc that you changed by
  hand counts as damaged. The replaced files are kept in `repair_backup/`, delete it when the game works.
- Files that update 1.04 replaced are checked against the update and repaired from its package (the one in `updates/`,
  or downloaded again). On an older install, `check` needs that package to compare them; `repair` asks to get it.
  Files a translation replaced are only checked for being there.
- An install made before the record existed needs the disc image the first time. It is read once to make the record.
  Use the image you installed from. If it cannot be shown to be that one and installed files differ from it in
  content, it is refused. If you are sure it is good, run `repair --trust-image`.
- If a repair is interrupted, run it again.

## Reporting stutters and crashes

1. **Press F8** right after a stutter. Each press marks that moment.
2. After quitting or a crash, press **Report a problem** in the launcher, under Troubleshooting (or run **`REPORT.bat`**). It packs the
   session into one zip and opens GitHub's *New issue* page.
3. Pick the *Stutter / slowdown* or *Crash / bug* template, drag the zip in, and say where you were.

The zip holds the frame timing, your system info, the end of the game log and Windows' crash record; your
Windows user name is removed. Recording costs nothing visible (`DES_RECORD=0` turns it off).

## Troubleshooting

- **"EBOOT.BIN is not the tested one":** only the four [supported discs](#supported-discs), version 1.00 as on
  the disc (Asia and Japan: or with update 1.04, which SETUP installs itself), work.
- **"could not get the keys … using RPCS3 instead":** the key download failed, so SETUP uses RPCS3 (only on a PC
  that has Microsoft's Visual C++ runtime; SETUP does not install it). If that fails too, retry, close any RPCS3
  window, or decrypt `game\PS3_GAME\USRDIR\EBOOT.BIN` with RPCS3's *Utilities →
  Decrypt PS3 Binaries* and rerun SETUP. In Windows Sandbox or a VM, decrypt on another PC.
- **Build tools not found:** rerun SETUP and allow the portable compiler download (SETUP installs nothing; with
  your own VS 2022 Build Tools (C++) and LLVM 17+ installed it uses those instead).
- **Setup seems stuck:** one file can take a minute; see `logs\build_last.txt`. After many minutes, press Enter.
- **Black window or crash on start:** see the end of `logs\last_run_err.txt`.
- **The game closes with no message:** run `REPORT.bat` right away; it includes Windows' crash record.
- **Uneven frames at 100+ fps:** use 50 or 60. On CPUs with two core complexes the game pins itself to the one
  with the most L3 cache (`DES_AFFINITY=0` turns that off).
- **Something is briefly black the first time you see it:** its shaders are compiling (`LD_PSO_ASYNC=0` waits
  instead).
- **"needs AVX2":** the build came from another PC. Run BUILD.bat on this one. It builds without AVX2 when the CPU
  lacks it (`set DS_AVX2=0` forces that).
- **"needs a CPU with AVX2, BMI1, BMI2, FMA ..." and names what is missing:** the build is the optional x86-64-v3 one
  (`set DES_MARCH=1` before BUILD.bat) and this CPU lacks part of it. It needs AVX2, BMI1/2, FMA, F16C, LZCNT and MOVBE.
  Run BUILD.bat without `DES_MARCH`. v3 was no faster than the default build in tests.
- **Build options (Windows):** the lifted code goes through tools/lift_opt.py by default (passes drain, mem, so, cs, cr,
  vscr, vsse, nan; `noalias` stays off). `set DES_LIFT_OPT=0` before BUILD.bat turns it off. To build without the newer speed work, set
  `DES_SPU_RZ=0`, `DES_SPU_REGIONS=0`, `DES_PPU_HAVOK_O2=0`, `DES_PPU_BREAK_O2=0`, `DES_PPU_DRAW_O2=0` and
  `DES_LIFT_OPT_PASSES=drain,mem,so,cs,cr` before BUILD.bat.
- **Online:** the official servers closed in 2018; the game starts straight in offline mode.

## Repo layout

```
SETUP.bat / BUILD.bat        one-time setup / rebuild
DemonsSoulsLauncher.exe      launcher and setup window (source in mac/launcher/)
PLAY.bat / REPORT.bat        start the game / pack a bug report
REPAIR.bat                   check the game files and repair them from your disc image
setup/                       setup pipeline, disc detection (region.py), toolchain finder
project/                     CMake project
patches/                     runtime patch (ps3recomp-local.patch) and game-code patches per disc
                             (lifted-code.patch = USA, -eu, -asia, -japan; update 1.04: -asia104, -japan104)
tools/                       disc extraction, SPU lifting, region porter, perf report, mod and model tools
translations/arabic/         the Arabic translation: our text, fonts (OFL) and its installer
linux/, mac/, android/       the other systems' builds (docs/LINUX*.md, docs/MACOS.md, docs/ANDROID.md)
docs/TEST_LEVEL.md           our own test level: a field of things that break and explode (developer tool)
docs/NOTES.md                development log: every fix, why, and how it was measured
```

Everything SETUP produces (`game/`, `port/`, `deps/`, `.venv/`, saves, logs) is git-ignored. **Never commit or
share those**: they are the game.

## Credits and license

Everyone who made, tested and reported for the port is in [docs/CREDITS.md](docs/CREDITS.md) (also the
launcher's **Credits** page), with the plans.

- [ps3recomp](https://github.com/sp00nznet/ps3recomp) by Ned Heller / sp00nznet (MIT): the recompiler and runtime.
- [RPCS3](https://rpcs3.net): its public source provides the PS3 keys; it is the decryption fallback and the
  reference for PS3 behaviour.
- erikomis: the macOS build and launcher.
- *PC Remaster* is by fromsoftserve. *Omnidirectional Roll* is by hamzafallahi
  ([DeS-OmniRoll](https://github.com/hamzafallahi/DeS-OmniRoll), MIT,
  [notice](docs/third_party/DeS-OmniRoll-LICENSE.txt)); the port carries its code rebuilt in C.
- The **debug menus** are the work of gibbed
  ([DemonsSoulsDebug](https://github.com/gibbed/DemonsSoulsDebug), zlib licence,
  [notice](docs/third_party/DemonsSoulsDebug-LICENSE.txt)), who found out how to bring them back; the port carries that
  code rebuilt in C++.

This repo's code and patches are MIT-licensed ([LICENSE](LICENSE)). Demon's Souls is © Sony Interactive
Entertainment / FromSoftware. This project is not affiliated with or endorsed by them and contains none of
their files. Buy the game and dump your own disc.
