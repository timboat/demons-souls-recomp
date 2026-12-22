# The test level

A level of our own for testing the port, map **m99_70_00_00**. Its first section is a field of things that break and
explode. It is a **developer tool**: it is not part of the game, no launcher installs it, and it needs the US disc
(BLUS-30443). `tools/make_test_level.py` makes it from your own game folder; nothing from the disc is in this repository.
Background and evidence: NOTES.md fix 366.

**Saves.** The game saves where you stand, and a normal game folder has no such map. Play the level only with a save
folder of its own, as below, and never copy a save made there into your normal game.

## Make it

```
python tools/make_test_level.py                      game/ -> game_testlevel/ (hard links: no second copy on the disk)
python tools/make_test_level.py --objects large      small 130, medium 300 (default), large 430 objects, or a number from 50 to 450
python tools/make_test_level.py --tiles 3            more empty floor (100 x 100 m each)
python tools/make_test_level.py --check              build nothing, check every reference in game_testlevel
python tools/make_test_level.py <game> --out <dir> --files-only      only the level's 12 files
```

The last thing a run does is the same check. `game_testlevel/TEST_LEVEL.txt` lists what stands where. The same game
files and options always give the same bytes.

## Enter it

On Windows, in the repo's folder (copy a save into the new folder first, or start a new character there):

```
set DES_GAME=game_testlevel
set PS3_GAMEDATA_ROOT=%CD%\testlevel\gamedata
set DES_MODMENU=1
set DES_TEST_LEVEL=go
PLAY.bat
```

- `DES_TEST_LEVEL=1` adds the row **Test level** to the mod menu (F10, Teleport, Worlds). `go` also takes you there by
  itself, once, as soon as the save is loaded. The row is there only when the game folder has the level.
- `DES_WARP_AT=<sec>:99,70,<point>` works without the mod menu, for scripted runs. Points: 999 the start, 101 the middle
  of the crates and pottery, 102 between the powder barrels, 103 the sample row.

## What is in it

You arrive at x 0, z -45 and look along +z; a lane 8 m wide or more stays free. Section 1 at medium size:

| Group | Where (x, z) | Objects | Loose pieces | Purpose |
|---|---|---|---|---|
| Crates and barrels | left, -24 to -5, -38 to -22 | 143 | 3143 | a grid to run through |
| Pottery in close rows | right, 5 to 19, -38 to -30 | 52 | 1222 | many small things in one swing |
| Heavy heap | left, -13 to -5, -14 to -4 | 25 | 1367 | the objects with the most pieces |
| Small powder barrels | left, -16 to -5, 14 | 10 | 250 | a chain, 1.2 m apart (ids 2001-2010) |
| Big powder barrels | left, -27 to -5, 27 | 10 | 500 | a chain, 2.5 m apart (ids 2011-2020) |
| Powder barrels among crates | right, 5 to 13, 12 to 20 | 49, 9 explode | 1354 | the worst case (ids 2023-2031) |
| One of each | -37 to 38, 44 | 16 | 650 | every model used, 5 m apart (ids 2021, 2022) |

Together 305 objects, 31 of them explode, 8,486 pieces. A finished level of the disc has at most 634 breakable objects
and 12,047 pieces, so the tool refuses more than 600 and 12,000. Behind the section is one empty tile.

The powder barrels work like Boletaria's: fire touches one (a fire bomb, a fire spell, another barrel), half a second later
it explodes. A plain hit only breaks it. Leave the level and come back and everything is whole again.

## Set things off at a given second

For scripted runs, seconds from the first game step (US disc):

- `DES_BREAK_AT=110:40:50` breaks the nearest 50 objects within 40 m, in one step (fix 363).
- `DES_BOOM_AT=170:2001` makes an explosion at object 2001; `170:2023-2031` at all nine at once. Then the chain runs by itself.
  `:<behaviour>` and `:<owner>` may follow: 10190 the small explosion (default), 10200 the big one, 400 the level's owner.
- `DES_LUA_PRINT=1` shows the level's script lines ("test level section 1: 31 objects explode").

## Add a section

`SECTIONS` in `tools/make_test_level.py` is a list; "HOW TO ADD A SECTION" above it says what an entry needs. In short: the
next floor tile (100 m further along z; the floor grows by itself), a first entity id (2101, 2201 ...), a first event
flag (13201, 13301 ...), warp points (201, 202 ...) and groups of objects. Objects in `EXPLOSIVE` get their id, their flag and
their script by themselves. New models go into `MODELS` with their number of pieces. Then run
`python tools/tests/test_make_test_level.py`, make the level, and read the result of the check.
