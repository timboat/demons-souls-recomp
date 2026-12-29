# Credits

Demon's Souls, natively recompiled for PC, Linux, Steam Deck, macOS and Android, built from your own disc.

## The project

- **timboat** - maintainer: the port, the runtime work, the launchers, releases.
  https://github.com/timboat/demons-souls-recomp

## Code contributors

- **erikomis** - the native macOS version (arm64 / Metal, #30), its internal resolution, MetalFX, window
  modes, LUTs and texture packs (#53), and the Mac launcher app.
- **ziggyziggler** - the crash after many map loads (#82), setup fixes for Linux, Fedora and Android (#83), a
  camera that follows the same at any frame rate (#84), fewer long freezes and less work per frame on Linux
  (#85, #86), and the red title films (#89).
- **jsp244** - two Android faults: the game closing at the end of some music, such as the Phalanx's (#96), and the
  sound that could stop for good (#95).
- **r41d** - Easy mode (#55) and OmniRoll, locked-on rolls that follow the stick (#57).
- **gumbarros** - the native Linux installer's check for running as root (#66).

## Testers

- **zackcage6** - the first tester, and the biggest help since: his reports led to fullscreen, the launcher,
  mouse controls, the keyboard & mouse button icons, AZERTY support, the white-shadow fix, higher resolutions and
  this page. He also helped with the translation and tests every release.
- **FunCatcher** - update 1.04 for the Asian and Japanese discs (#63).
- **neurocontrarian** - the project's recomp.fyi listing (#64).
- **konstantinsenchenkove-a11y** - the Power saving option (#59).
- Everyone in the Discord who tested, reviewed and reported.

## Community

- **MrSuS60** - hosts the Discord where the port is discussed and tested, and helped with the translation.

## Everyone who reported a bug or asked for a feature

adrianlasoga, arcanjo-17, brunfelsia1, CaseySockxxx, dahmi123, depot37985, dimlfp, esahin,
hombrelagartoenemigod, jaazyel26, kaiba121321-ui, konstantinsenchenkove-a11y, Malice27, maytize, mohawkmoe,
neurocontrarian, OtaconRevengeance, r41d, recompsrus, saberhamzaww-cell, saint-james-fr, slenderblak, snekolen,
systemdlul, TipeddZer0, TruePCgamer, Unsung729, Uptodown286, XotheYT, zackcage6.

## The debug menus

- **gibbed** (Rick) - the game's own debug menus. FromSoftware left them in the game but cut the parts that open
  and draw them. gibbed worked out how they fit together, wrote the missing parts and published it all in 2020 as
  **DemonsSoulsDebug**. The debug menu and the title debug menu in this port are gibbed's work: we only rebuilt
  their code in C++ and connected it to the port. Changed from the original, zlib licence:
  [notice](third_party/DemonsSoulsDebug-LICENSE.txt).
  https://github.com/gibbed/DemonsSoulsDebug

## Built on

- **ps3recomp** by Ned Heller / sp00nznet (MIT): the recompiler and PS3 runtime this port is built with.
  https://github.com/sp00nznet/ps3recomp
- **RPCS3**: its public source provides the PS3 keys; it is the decryption fallback and the reference for how
  the PS3 behaves. https://rpcs3.net
- **PC Remaster** by fromsoftserve (Nexus Mods), built in as the PC Remaster option.
- **Omnidirectional Roll** by hamzafallahi (MIT), carried as C code.
  https://github.com/hamzafallahi/DeS-OmniRoll
- **libadrenotools** and **liblinkernsbypass** by Billy Laws (BSD-2-Clause): load the graphics driver a player
  chooses on Adreno devices (Android). https://github.com/bylaws/libadrenotools
- **Tools:** LLVM / clang, xwin (the Windows SDK for the portable build), CMake, Ninja, Python with
  cryptography, zstandard and Pillow, 7-Zip, Git; Tauri for the Windows and Mac launchers; SDL2 (zlib licence) for
  PlayStation pads on Windows and for the Linux, macOS and Android versions.

Demon's Souls is © Sony Interactive Entertainment / FromSoftware. This project is not affiliated with or endorsed
by them and contains none of their files.

## Plans

What is being worked on now. No dates: things ship when they work.

- **More Android optimizations,** for the AYN Thor and other handhelds and phones.
- **General optimizations and bug fixes:** whatever you report (Report a problem below).
- **One launcher across all platforms:** the same launcher on Windows, Linux and macOS.
- **Sensible suggestions:** good ideas from players get added. Open an issue with yours.

## Documentation

- [README](../README.md): setup, controls and options
- Guides: [Linux](LINUX.md), [native Linux and Steam Deck](LINUX_NATIVE.md), [macOS](MACOS.md),
  [Android](ANDROID.md), [co-op](COOP.md)
- [Development log](NOTES.md): how the port was made, fix by fix
- Report a problem: [GitHub issues](https://github.com/timboat/demons-souls-recomp/issues) (attach the zip
  REPORT.bat makes)
