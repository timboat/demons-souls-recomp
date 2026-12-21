Mods folder
===========

To install a mod: put its archive (.zip, .7z or .rar, as downloaded from Nexus Mods) in this folder and start the
normal game. Nothing else is needed. Do not unpack the archive. If the mod's page says to "replace the files" or to
copy them into the game's folder, skip that: the port does it, on a copy. An unpacked mod in this folder is not used.
The window title says "with mods" when mods are in use.
To stop using a mod, take its archive out of this folder. To play without any, start with DES_MODS=0.

What happens: the game files the archives change are put into game_mods/, a copy of game/ made of hard links
(no extra disk space), and the game runs from there. game/ itself is never changed, and nothing in an archive is
ever run -- an archive with a program in it (.exe, .dll, .bat ...) is not used. game_mods/MODS_INSTALLED.txt
lists what came from which archive. The messages at start say when an archive is not used and why;
"python tools/make_mods.py --list" shows them again.

- Order: archives are used in name order, and when two change the same file the later one wins (you are told).
  Rename them (for example 10-..., 20-...) to change the order.
- Several versions in one archive (cheat / no cheat ...): the first is used, and you are told how to pick another
  in choices.txt here, one line per archive:  <archive name without .zip/.7z/.rar> = <version folder>
- Works with file mods: lighting (drawparam), params, models and textures (parts, chr, obj, map, menu, font),
  maps (MSB), text (msg), event scripts. Not with RPCS3 patches, ReShade presets or mod programs (randomisers):
  run such a program yourself on a copy and put what it makes in a .zip here.
- Mods are made for the USA / Europe discs (msg/na_english, gameparamna ...); on the Asia and Japan discs files
  for folders the game does not have are left out, and you are told. A mod whose maps or parts need its own
  gameparamna (new armour, new objects) is not used there at all.
- Button icons: when a mod changes the menu art, the keyboard / mouse and Xbox icons are drawn into the mod's art
  too. A button the mod has drawn its own way or taken off the screen stays as the mod has it (Royal HUD has no
  button badges on the HUD's item slots); DES_MOD_HUD_ICONS=1 draws the badges a mod has taken off.
- Not used with boss rush, co-op, the PC Remaster copy or your imported models.
- Saves: whenever the set of mods changes (one added, one taken out, all taken out), your saves are first copied
  to gamedata/mod_backups/<date time>/ (the newest 10 are kept; WHY.txt says which mods were in and out). A mod
  that adds items or changes params leaves them in your save: if a save made with mods does not load as you
  expect without them, put the mods back, or copy that backup's savedata folder back with the game closed.

.7z and .rar need bsdtar (built into Windows 10 and later as tar.exe, and macOS) or, on Linux, bsdtar
(libarchive-tools) or 7-Zip and unrar. When one cannot read an archive the next is tried; some .rar files (the
Boletaria Reborn ones) need 7-Zip (7-zip.org) or unrar, which is used once installed. .cache/ here holds the unpacked files; it is rebuilt when needed.
