# The test level

A level of our own for testing the port, map **m99_70_00_00**. Its first section is a field of things that break and
explode. It is a **developer tool**: it is not part of the game, no launcher installs it, and it needs the US disc
(BLUS-30443). `tools/make_test_level.py` makes it from your own game folder; nothing from the disc is in this repository.
Background and evidence: NOTES.md fix 366.

**State, 2026-12-22.** Works in the game (US disc, Windows): it loads, you stand on the ground facing the field, all 305
objects are there and breakable. A fire bomb thrown at a powder barrel sets off the whole row, with fire, loose pieces and
the bang. Going back to 1-1 works, and so does walking from one floor tile to the next. The Fireball spell
works like the bomb. Leave and come back, or die, and everything is whole again; death puts you back at the start point.
**Not tested:** other sizes than medium, and the
fallback `--block 60`.

**Saves.** The game saves where you stand, and a normal game folder has no such map. Play the level only with a save
folder of its own, as below, and never copy a save made there into your normal game. Without `PS3_GAMEDATA_ROOT` the
program uses your normal saves; `DES_TEST_LEVEL` then does nothing but say so. **`DES_WARP_AT` has no such guard.**
On Android the app always sets a save folder, so there `des.ini` must name `PS3_GAMEDATA_ROOT` itself, or the switch does
nothing. The level works there (AYN Thor, 2026-12-23, NOTES fix 430). For a test app beside the usual one: the level's 13 files
(`--files-only`) in that app's `files/game`, or `DES_APP_SUFFIX=.next android/push_game.sh game_testlevel`, and in its `des.ini`
`PS3_GAMEDATA_ROOT=testlevel/gamedata` (a folder beside `des.ini`), `DES_MODMENU=1` and `DES_TEST_LEVEL=go`.

## Make it

```
python tools/make_test_level.py                      game/ -> game_testlevel/ (hard links: no second copy on the disk)
python tools/make_test_level.py --objects large      small 130, medium 300 (default), large 430 objects, or a number from 50 to 450
python tools/make_test_level.py --tiles 3            more empty floor (100 x 100 m each)
python tools/make_test_level.py --check              build nothing, check every reference in game_testlevel
python tools/make_test_level.py <game> --out <dir> --files-only      only the level's 14 files
python tools/make_test_level.py --rest-poses off     without the recorded rest poses (below)
python tools/make_test_level.py --out game_testlevel60 --block 60    a fallback: the same level in place of the disc's m99_60_00_00 (warp 99,60,999)
```

The last thing a run does is the same check. `game_testlevel/TEST_LEVEL.txt` lists what stands where. The same game
files and options always give the same bytes.

## Enter it

On Windows, in the repo's folder. The copy of your saves is needed once; without it, start a new character there:

```
xcopy /e /i gamedata testlevel\gamedata
set PS3_GAMEDATA_ROOT=%CD%\testlevel\gamedata
set DES_GAME=game_testlevel
set DES_MODMENU=1
set DES_TEST_LEVEL=go
PLAY.bat
```

- `DES_TEST_LEVEL=1` adds the row **Test level** to the mod menu (F10, Teleport, Worlds). `go` also takes you there by
  itself, once, as soon as the save is loaded. The row is there only when the game folder has the level.
- `DES_WARP_AT=<sec>:99,70,<point>` works without the mod menu, for scripted runs. Points: 999 the start, 101 between
  the crates on both sides, 102 before the powder barrels, 103 before the sample row. At every point you look along +z.

## What is in it

You arrive at x 0, z -45 and look along +z; a lane 8 m wide or more stays free. Section 1 at medium size:

| Group | Where (x, z) | Objects | Loose pieces | Purpose |
|---|---|---|---|---|
| Crates and barrels | left, -24 to -5, -38 to -22 | 143 | 3143 | a grid to run through |
| Crates and barrels in close rows | right, 5 to 19, -38 to -30 | 52 | 1144 | many things in one swing |
| Heavy heap | left, -13 to -5, -14 to -4 | 25 | 1493 | the objects with the most pieces |
| Small powder barrels | left, -16 to -5, 14 | 10 | 250 | a chain, 1.2 m apart (ids 2001-2010) |
| Big powder barrels | left, -27 to -5, 27 | 10 | 500 | a chain, 2.5 m apart (ids 2011-2020) |
| Powder barrels among crates | right, 5 to 13, 12 to 20 | 49, 9 explode | 1354 | the worst case (ids 2023-2031) |
| One of each | -37 to 38, 44 | 16 | 650 | every model used, 5 m apart (ids 2021, 2022) |

Together 305 objects, 31 of them explode, 8,534 pieces. A finished level of the disc has at most 634 breakable objects
and 12,047 pieces, so the tool refuses more than 600 and 12,000. Behind the section is one empty tile.

The powder barrels work like Boletaria's: fire touches one (a fire bomb, a fire spell, another barrel) and it explodes at
once. The next one follows 0.03 s later, so a row of ten is gone in about 0.3 s. To set off a row, stand 8 to 10 m before its end
at the lane (x -5; z 6 for the small barrels, z 17 for the big ones), look along +z and throw. A plain hit only breaks
that one barrel. Leave the level and come back, or die, and everything is whole again.

Fire, smoke and sounds are Boletaria's: area 99 has none of its own. Pottery, metal and stone (o4211, o4215, o4217, o6750,
o6751, o6752) break in silence, their sounds belong to areas 4 and 6, so they stand only in the sample row.

## Rest poses

The real maps come with a recording of where the pieces of every object fall (`MAP/BREAKOBJ`). When a break leaves more than
500 loose pieces, the game puts most of the new ones straight to those places, and they cost nothing more. Up to fix 366 the
test level had no such file, so big breaks were dearer in it than in any real map. Now the tool makes one (NOTES fix 373): every
object gets one of up to eight recordings of its model from the real maps of your game folder, the flattest ones, in turn. 8,032
of the 8,534 pieces rest at once in a big break; the others go on moving, as recorded. **Not yet seen in the game.**
`--rest-poses off` leaves the file out: use that to compare with measurements made before fix 373. The game program
needs fix 373 too (it never asks for the file in area 99 otherwise).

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
their script by themselves. New models go into `MODELS` with their number of pieces, and into `SILENT` when their sounds are in another
area's bank (the check says so). Yaw 0 looks along -z, 180 along +z. Then run
`python tools/tests/test_make_test_level.py`, make the level, and read the result of the check.

Limits, read in the program and not tried: the load list can name at most 4 maps (the event script table made by
func_0050AAA8 has 13 places, 5 fixed and 2 for each map), so add sections to this one map; and a talk file for area 99
(m99.talkesdbnd) is asked for but not on the disc, as for areas 7 and 8, which load without theirs.
