# Co-op (EXPERIMENTAL, incomplete, branch `coop`)

> **Status (2026-11-19): an experiment, not confirmed complete.** Nothing here is in a release, on `main`, or in
> a launcher. It has only run as two copies of the game on one machine (macOS), against the local test server,
> at 30 fps, mostly with scripted tests and one short play test by hand. Not tested: two machines, the internet,
> Windows and Linux builds of the changed network code, 60 fps, most of the game's areas and bosses. Expect
> things to break; the "known problems" below are the ones found so far, not all of them.

The goal is co-op like the "seamless co-op" mods for the later Souls games: friends join your world without soul
signs, stay through boss fights, and follow you between areas. It is built on the game's own white-phantom summon
and session code. FROM's servers are gone, so nothing here talks to them. Everything below is **developer-only and
untested end to end**.

**Run game tests for this on the RTX 3070 / 5800X PC.** On the 4090 PC, test runs keep tripping the power supply
(NOTES fixes 203 / 207). Never use the player's own install or saves: the runner copies a save into its own folders.

## How step 1 works

Goal: two copies of the game on one PC, where one summons the other.

- **Login.** With `DES_COOP` set, login state 6 (func_00199EF8) skips StartLogin and the "Logging into the server"
  box and goes straight to state 0x14 (logged in, online mode on). IsLoggedIn (func_00568400) answers yes and logs
  each caller once. The HTTP request queue's own gate (I+0x19C) stays shut, so the game sends no HTTP.
- **Host.** The per-step hook (func_0001B8D0 -> des_coop_step in `patches/lifted-code.patch`, ppu_recomp_011.cpp)
  does two things. First, with no session yet (netmgr+8 == 0), it calls func_00540D90(netmgr, f1 = *(TOC table -
  0x7F90)), the same call the sign-touch handler makes at 0x3A1218. Second, once the session key is valid
  (func_0052C2D8 -> func_00E00D10 -> func_00DFE110), it serialises the key exactly as the host branch of
  func_003A1700 does (join type -1, then func_00DFE2F0) and writes it to `<mailbox>\host_key.bin`
  (project/ds_coop.cpp).
- **Guest.** The same hook reads that file and runs the guest branch of func_003A1700:
  - a reader over the bytes (func_00A8B770 / func_00A8B580) reads the s32 join type;
  - SetJoinType func_002107B8;
  - func_00DFE9F8 + func_00DFF0D0 rebuild the key;
  - func_0053CFE8(netmgr, key) joins;
  - func_00DFE768 frees the key.
- **The network manager pointer** is `*(*(*(TOC - 0x79AC) - 0x7F98))`.
- **Rooms and P2P** go through the runtime's sceNpMatching2-over-psnr client to **our own test server**,
  `tools/coop/mini_psnr.py`. It handles rooms, members, room data, messages and members' P2P endpoints, written
  from our client code. `psnr_selftest.py` (57 checks) proves the byte layouts.
- **Switches:**
  - `DES_COOP=host|guest`
  - `DES_COOP_AUTO=1`: the host writes its key every second; the guest joins when a new key appears and retries
    every 3 s.
  - `DES_COOP_MAILBOX=<folder>`
  - F6 (host) / F7 (guest) do the same by hand.
  - The usual `PS3_NET_ONLINE=1 PSNR_SERVER=127.0.0.1 PS3_NP_ONLINE_ID=<unique> PS3_NET_P2P_PORT=<unique>`.

## Where it stands (2026-11-15, 4090 PC; runs cut short by power cuts)

- **Checked in a host-only run:**
  - the login is skipped, with no server box and no Offline Mode box;
  - the network comes up (cellNetCtl IPObtained, NP ONLINE, Matching2 context);
  - the copy says HELLO to mini_psnr;
  - the game loads and plays at 30 fps;
  - netmgr was found (0x11110870 in that run).
- **IsLoggedIn callers:** 0x0053E904, 0x0053E5E0, 0x0052E3F0, 0x003A5CC0, 0x0052E008.
- **The host had no session** (netmgr+8 = 0, state 0). That fits the original game, where the host only creates
  a session when it touches a sign. This is what the func_00540D90 call above is for. It is **built but never run**:
  the build that included it lost the edit, and the next run ended in a power cut.

## Step 1 works (2026-11-16, MacBook M2 Pro, two copies on one Mac)

`tools/coop/run_coop_test.sh <work> both 185 <a copy of gamedata>` (the macOS runner; same switches as the
PowerShell one, `COOP_FRAME_DUMP=1` keeps each copy's last picture): the host sees a blue phantom "Guest1" beside
it, the guest sees "Host1", each with name plate and health bar, and both stay in the room until the run ends.
Three things were missing:

- **P2P vports (runtime, libs/network/sysNet.c).** The game binds three SOCK_DGRAM_P2P sockets (vports 6001,
  6002 and one more) on the one P2P port. The runtime gave each its own UDP socket on that port, so the second
  bind failed, and the game left its room 20 ms after creating it, once a second (CREATE_ROOM / LEAVE_ROOM pairs
  in psnr.log, "host key not valid yet" for ever). Now one host UDP socket per copy (the "hub") owns the P2P
  port; datagrams go out as `dst vport | src vport | payload`, and a thread forwards what arrives to the guest
  socket bound to that vport (each has a loopback port of its own, so poll / select / nonblocking reads are
  unchanged). psnr's own probes and punches are taken out first, as before. Both ends must run this build.
  **Not built or run on Windows**: the thread and socket calls have `_WIN32` branches written blind.
- **Session creation** (func_00540D90, already on the branch) does return 1 once the sockets bind:
  `[coop] host create session -> 1`, `host key valid`, `host key written: 169 bytes`.
- **Where the guest arrives.** The join ran the game's own sequence on the guest (Lua: OnJoinMutiplay,
  OnBeJoinStart_White, SummonReloadStart, OnBeSummoned_White; then the map's scripts again as a client), but
  the reload put it at the map's origin, (0, 1.5, 0), outside the level: a real summon arrives at its sign, and
  this join has none. The host now writes its block and position to `<mailbox>/host_pos.txt` four times a second
  (coop_host_pos); a guest within 3 m of the origin while a join is under way is put 1 m beside it
  (des_player_place, in des_coop_step). It fires several times around the reload (15 in one run), until the
  guest is in the level.

Seen in the logs on the way, harmless so far: before both copies are in the game the guest joins and both leave
again three or four times (rooms 1-5 in psnr.log); the room made once both are in 1-1 is the one that stays.
The host's own Lua prints nothing for the join (no SummonSuccess_White).

Not checked: anything past standing next to each other -- movement and attacks as seen by the other side,
enemies, damage, death, a boss, leaving the area, 60 fps, two machines, a character other than a copy of the
same save in both copies (both loaded the user's first slot, body form; the guest became a phantom anyway).

## The seamless rules: a script module (2026-11-16, MacBook)

The user's goal: the player who joins is an equal player, not a phantom, and a boss killed together counts in both
saves. The game's multiplayer rules are all in its event scripts (global_event.lua), so they are changed there, the
way boss rush changes them: `tools/make_coop.py` builds `game_coop/` (hard links to game/) with
`tools/coop/coop.lua` appended to global_event.lua in every map's script bundle; the last definition of a Lua global
wins. Run it with `COOP_GAME=game_coop` in front of the test runner.

- **A. Body form (works).** InGameStart is wrapped: a client that arrives as a white phantom gets
  `proxy:SetChrType(10000, CHR_TYPE_LivePlayer)`. Both screens then show the guest in body form with a full HP bar
  (soul-form effect 101 is no longer applied), and the scripts' IsWhiteGhost() branches no longer apply to it.
- **B. Everybody stays after a boss (works).** BlockClear2_1 is replaced: no rating menu, no LeaveSession, no walk
  home; a soul-form player is revived as the lone-player version does, and after 3 s everyone takes
  GetSoloClearBonus and the death / reload locks are released. Tested with
  `COOP_TEST_KILL=800:50` (make_coop.py --test-kill: the host ForceDeads Phalanx 50 s after the guest is in its
  party, from the 1-1 start): OnEvent_4096 and BlockClear2 ran on both copies, souls 4102 -> 6384 on the host and
  -> 5738 on the guest, the host (soul form in this save) came back to body form, no LEAVE_ROOM in psnr.log, and
  both still saw each other 70 s later. If the kill comes while the guest is still loading in, its picture was
  black at the end of that run (one run, not looked into).
- **C. The kill in the guest's own save (works).** While in the host's world the guest's event flags are the
  session's, and the game's ways home roll them back (`proxy:SetFlagInitState(2)`, applied during the next map
  load). Those ways home only fire for phantoms: OnIrregularLeaveSession_1 and OnRoomDisappeared return at once
  for a live player, which the guest now is, so it would have stayed in a copy of the host's world. coop.lua's
  COOP_GoHome is the guest's way home (hooked into both; the host going away arrives as OnRoomDisappeared): note
  the boss kill flags set now that were not set when it arrived, roll back, SetSummonedPos / SetDefaultMapUid(-1)
  / WarpNextStageKick as the game does; the first g_Initialize at home sets those flags before the map's scripts
  read them.
  - Nothing in the scripts lives through that load: globals are gone after every load, and no event flag
    survives the rollback (tried 4131, 4999, 7999 ... 19999). So the notes are kept by the port:
    `print("COOPQ set <name> <n>")` / `print("COOPQ get <name>")`, answered by coop_lua_query in ds_coop.cpp; the
    scripts' print (func_00C02C78) pushes the answer with lua_pushnumber (func_00C9E5B0; lua_pushboolean is
    func_00C9E5D0, lua_pushnil func_00C9E590) and returns 1. In memory only.
  - Tested (`COOP_TEST_KILL=800:30 COOP_STOP_HOST_AT=160`, 250 s): arrival "bosses already dead in the host's
    world: none"; Phalanx killed; the host stopped; guest: "goes home (the host's room is gone); bosses killed
    together: 1", then at home "boss flag 4096 set in the guest's own world", at its old position, in body form
    with the 5738 souls. Then the guest's copy started again alone from its own save: "boss flags: 4096".
  - Open: a game closed while still in the session (the notes are in memory, and what that save holds is not
    known); the guest's own form if no boss died (it goes home in body form either way now); the demon's soul
    item; bosses with more flags than the kill flag (BR_B's clr lists); a guest that leaves by the menu.
- **D. The guest follows the host to another map (works for a warp).** What happened without it: the host's
  room disappears on its map change, and every join after that failed (OnFailedJoinSession on the guest, the host
  re-creating its room each time, 37 rooms in a run). Two causes:
  - A join only works with both players in the same map. The port now knows both (the guest's block from the
    step hook, the host's from host_pos.txt, fresh for 4 s) and the guest does not try to join while they
    differ. coop.lua asks `COOP_Get("follow")` from a check registered at every load on its own: 1 = the host is
    in another map, and the guest goes there by itself (`proxy:WarpNextStage(area, block, 0, 0, point)`, point
    999 for a world's first map, 998 - block otherwise: the archstone after that block's boss); then the join
    brings it to the host as before.
  - The summon only takes a player in soul form: after the first session the guest is a live player (step A),
    and the join failed even in the same map. A guest on its own between two of the host's maps is put back in
    soul form (COOP_Joinable); arriving makes it a live player again. At home it gets the form it had before
    the first join, or body form if a boss died.
  - OnRoomDisappeared therefore no longer sends the guest home at once: it notes the bosses killed together so
    far, waits, follows; `follow` = 2 (no fresh host position for a minute) sends it home with the credit.
  - A summoned player is a white phantom at InGameStart whether or not IsClient() is true yet (it was false in
    one run, and the "alone" branch then broke the session): arrival is IsWhiteGhost(), alone is "not white and
    not in a party".
  - Tested with `COOP_ENV_A="DES_WARP_AT=125:3,1,999"` (the host warps from 1-1 to the Shrine of Storms with
    the guest in its party): "following the host to map 3,1, point 999", one join, no failed join, both screens
    show both players in the Shrine. The boss test (kill, host stops) still ends with the flag in the guest's
    world, now after the one-minute wait, and "home after a boss: body form".
  - Known problems: (1) the guest's screen showed "Host1 has left." (event text 20001020), a box that waits
    for OK, at every host map change. It is not opened by the scripts (OnLeavePlayer and LeaveMessage never run;
    the id is not built as a constant anywhere in the lifted code either) and `proxy:CloseMenu()` leaves it up
    although IsShowMenu_InfoMenu() sees it. Worked around: while the guest waits for the host, and at 1 / 3 / 6 /
    10 s after it arrives, an info box on screen makes the port press OK (coop.lua COOP_CloseLeaveBox ->
    `COOP_Set("press_ok", 1)` -> coop_pad_inject holds CROSS for 6 steps through g_ps3_pad_inject). In the follow
    test it pressed three times while waiting and the box was gone on arrival. Any other info box that happens
    to be open at those moments gets the same press.
    (2) The guest's
    souls went up at the load it makes by itself on the way to the host (4102 -> 6361 or 8611; the step hook
    now logs every change, "[coop] souls a -> b"): once, natively, between the map's Second_Initialize and
    g_second_Initialize, with no script of ours in between, with or without the switch to soul form and with or
    without ResetSummonParam. g_Initialize's `proxy:AddBlockClearBonus()` ("souls not obtained yet") is the
    suspect; the cause is not known. Worked around: coop.lua says `souls_keep` 1 before that warp and 2 at the
    next InGameStart, and the step hook puts the count back ("[coop] souls put back: 6361 -> 4102",
    coop_souls_fix in ds_coop.cpp). The real rewards are untouched: with Phalanx killed the guest's log reads
    4102 -> 4786 -> 5738 and the host's 4102 -> 5432 -> 6384, and going home adds nothing.
    (3) The guest goes to the host's map in its own world first:
    with the boss of that block alive in its world, the archstone point is inside the arena for the seconds
    until the join. (4) Walking into another block of the same world, a fog gate and the Nexus are not tested.
- **A guest that dies** (first seen in the user's own play test, then with `COOP_ENV_B="COOP_TEST_DIE=25"` and
  `COOP_GOD=0`): the game's death handling runs (OnEvent_4000, souls 4102 -> 0), the guest drops out of the
  session, and the follow logic brings it back by itself about 5 s later, beside the host, in body form. The host
  got "Guest1 has left." each time; it now has a watch of its own (COOP_HostWatch, registered at every load):
  for a few seconds after its party empties, an info box gets the same OK press. Checked: no box on the host
  after the guest's death and return.
- **The guest stays in the session when it goes down** (coop.lua step E). The drop was the death's own map load
  (SoloPlayDeath_2: WarpNextStageKick), and a map load takes a client out of the session. Tried first: no load,
  and the dead guest brought back in place (SetAlive, SetHp, RequestFullRecover, animation 6100). The session
  held and IsAlive was true again, but the character could not move any more (a walk scripted with
  PAD_STICK_SEQ and logged with DES_WHERE=2: 5 m before the death, 0 m after). What works is not dying: an
  arriving guest is put in the game's own dead mode (`SetDeadMode(10000, true)`, the tutorial's: health stops
  at 1), a check every few steps (`GetHpRate(10000) <= 0.004`; `OnCharacterHP(.., 0.0)` never ran) starts
  COOP_GuestDown: "YOU DIED", DisableMove + EnableInvincible for 4 s (`COOP_DOWN_SECS` in the copy's
  environment changes it), then `set regroup 1` (the step hook puts the guest next to the host:
  coop_guest_host_pos returns 2), full health, the stand-up animation, and the check again. Tested with
  `COOP_GOD=0 COOP_ENV_B="COOP_TEST_DIE=25 DES_WHERE=2 PAD_STICK_SEQ=..."` (the test sets the health to 0, as
  damage does): down at 15.9, 67.9, 89.2, held there through a scripted walk, up at the host's 11.9, 67.9, 86.7
  with a full bar, walking again afterwards (to 17.3), souls 4102 throughout, and no LEAVE_ROOM / JOIN_ROOM in
  psnr.log after the first join. Not tested: real damage from an enemy, a fall (a kill plane may get past dead
  mode: then it is the game's death as before, out and back in; `COOP_TEST_FORCE=1` tests that path), the guest
  going down in a boss fight. The guest loses nothing when it goes down: no souls, no body form. That is a
  choice, not a limit (there is no bloodstain it could go back to).
- **The host dies** (`COOP_ENV_A="COOP_TEST_DIE=160"`): the game's own death, with its reload. The guest gets
  HostDead, the room is made again, and the follow logic brings the guest back by itself; in the one test it
  took two rounds (rooms 5 -> 6 -> 7 in psnr.log, about 10 s) and the host's OK press ran 14 times in between.
  At the end both stood at the archstone, the host in soul form with 0 souls, the guest with its 4102.
- Not looked at yet: the session lock BlockClear2 sets (LockSession: it may refuse a new join after a boss),
  black phantoms, a guest in body form joining for the first time.

## The Windows build, under Proton (2026-11-23, RTX 3070 PC, Linux)

The 4090 PC cannot run two copies (its power supply cuts out), so the Windows build was tested on the 3070 PC,
which runs Linux: the same DemonsSoulsRecomp.exe through Proton (UMU-Proton 11, Wine's Winsock). That runs the
`_WIN32` branches of the P2P hub in sysNet.c for the first time; real Windows is still not tested.

- **Runner.** Proton starts one launch at a time (a second `umu-run` waits until the first ends: the guest only
  started as the host was stopped), so one launch runs a master batch file that starts the host's batch, waits
  70 s (`ping -n 71 127.0.0.1`; Wine's `choice /t` does not wait) and starts the guest's. Each copy's settings are
  `set` lines in its own batch. The runner is a dev script kept outside the repo, like coop_run.ps1.
- **The save.** The sandbox save's first slot is a character in the tutorial (m08). Scripted d-pad presses on the
  profile list did not work (the first DOWN moved the cursor up, from slot 1 to 4; later presses were ignored;
  the stick did nothing), so both copies load slot 1 and `DES_WARP_AT=70:2,0,999` takes them to 1-1.
- **Fix: a guest in body form never got in.** Both copies arrived in 1-1 in body form. Every join reached the
  server (JOIN_ROOM, MEMBER_JOINED) and failed 1.2 s later (OnJoinMutiplay -> OnFailedJoinSession on the guest,
  LEAVE_ROOM), every 6 s to the end of the run. COOP_Joinable (back to soul form) only ran after a first session.
  coop.lua now also calls it on the guest's first time alone at home, after noting its form (`orig`), which going
  home restores. With that the guest joins and stays.
- **Checked (all with that fix, 30 fps, god mode, the host and guest from the same save):**
  - join: one JOIN_ROOM once both are in 1-1 and no LEAVE_ROOM after it until the run ends (3 min); OnBeSummoned_White,
    "white phantom -> live player", "guest arrived"; the host's screen shows "Guest1" beside it in body form with
    its health bar, the guest's shows "Host1". The P2P hub's Windows branches work under Wine.
  - stay after a boss (`make_coop.py --test-kill 800:50`): Phalanx killed, OnEvent_4096 / BlockClear2 on both,
    "BlockClear2_1: boss 800 dead, staying together", souls 0 -> 2282 (host) and 0 -> 1636 (guest), still together.
  - follow (`DES_WARP_AT=...;230:3,1,999` for the host): "following the host to map 3,1, point 999", one JOIN_ROOM
    13 s after the host's warp, both screens in the Shrine of Storms with each other.
  - the guest goes down (`COOP_TEST_DIE=25 DES_GOD=0` for the guest): "the guest is down: it stays with the host",
    "the guest gets up (alive true, in party true)" beside the host, no LEAVE_ROOM.
- Still seen: before both copies are in 1-1 the guest joins and leaves two or three times (it joins while still
  in the title screen or the tutorial); "the 'has left' box is up: OK pressed" many times on the guest meanwhile.
  Not tested here: real Windows, two machines, real enemy damage, the host's death.
- **Both copies at 60 fps (2026-11-25; DES_FPS=60 DES_60FPS=1 PS3_VBLANK_HZ=120 PS3_CLOCK_SCALE=200, as PLAY.bat):**
  the same four tests pass the same way (one join that holds, both stay after Phalanx with the same souls,
  follow to the Shrine 11 s after the host's warp, the guest down and up in the party). Two copies on one PC did
  not hold 60: 48-51 fps in Boletaria (dips to ~40), 56-58 in the Shrine (from the frame dumps' times; 29.7 at 30
  fps), so the games ran a little slow -- what a player whose PC cannot hold 60 would get. Not tested: one copy at
  60 and the other at 30, and how the other player's movement looks (nobody moves in these tests).

## Next steps

1. Host alone: `tools\coop\run_coop_test.ps1 -Work C:\coop_test -Who host -Save <a copy of a gamedata folder>`.
   Look for `[coop] host create session -> 1`, CREATE_ROOM in psnr.log, then `host key written: N bytes`.
   - If func_00540D90 returns 0, it stopped at func_00E43640 (online check) or func_00DFC008(netmgr+8). Trace
     which one.
2. Both copies, `-Who both`. The host should be in body form and the guest in soul form (only a soul can be a
   white phantom), both in the same world, e.g. 1-1. The default PAD_SCRIPT only loads the first save slot; drive
   the menus or pick the save so the two copies load different characters.
   - **Guest log:** `guest join: key N bytes`, then `join call returned 1`.
   - **psnr.log:** JOIN_ROOM, with MEMBER_JOINED pushed to the host.
   - **Lua prints:** OnBeSummoned_White / SummonSuccess_White.
3. Then the seamless rules, one at a time:
   - summon without a sign or soul-form limits;
   - stay after a boss;
   - re-summon automatically after the host changes area.
4. Then a launcher Host / Join, two real PCs (NAT; relay?), and separate co-op saves.

**Risks:**
- The guest may already hold an NR2 handle (func_0053CFE8 refuses then); see the refusal checks at 0x53D0BC-0x53D0F4.
- The Lua summon handlers may expect sign-server fields filled in (this+0x50 / +0x60).
- 60 fps sync: test at 30 fps first.

## Editing the lifted code: the order matters

1. `python tools\coop\lifted_patch_tool.py pristine ppu_recomp_NNN.cpp` saves the file as lifted.
2. Edit `port\recompiled\ppu_recomp_NNN.cpp`.
3. `python tools\coop\lifted_patch_tool.py regen ppu_recomp_NNN.cpp` writes the section into
   patches/lifted-code.patch and checks it.
4. BUILD.bat.

Do step 3 **before** building. When the patch differs from what was applied, BUILD re-applies it and overwrites
any edit that is not in it. That is how the session-create edit was lost once. Run the tool from the repo root;
its working files (lifted game code) are git-ignored and must never be committed.

## Host / Join from the launcher (2026-11-28)

The player-facing guide is [COOP.md](COOP.md). The launcher's *Co-op: Host / Join* sets `DES_COOP=host|join` and,
for join, `DES_COOP_JOIN=<address>[:port]`; PLAY.bat, linux/play.sh, linux/native/play.sh and mac/play.sh turn
that into the switches
above (game_coop from make_coop.py, saves in `coop/gamedata` copied from `gamedata/` the first time,
`PS3_NET_ONLINE=1 DES_COOP_AUTO=1`, `PSNR_SERVER` = 127.0.0.1 for the host or the join address,
`PS3_NP_ONLINE_ID` from the launcher's name, no `PS3_NP_STRICT_OFFLINE`). Boss rush wins when both are set.

- **Net mode = `DES_COOP_MAILBOX` unset.** That is what the play scripts do; the dev runners set it and keep the
  mailbox files and mini_psnr.py as before. In net mode (ds_coop.cpp, `g_net`) the host's game is the server and
  the key and position go over the network, so the two players need no shared folder and nothing but the game.
  The server has to listen before the runtime's own psnr client connects during boot, so it is started from a
  static constructor (`NetStart`) when the program starts, on port 36100 or the port in `PSNR_SERVER`; the guest
  starts its client to `PSNR_SERVER` there too. `DES_COOP_AUTO` is forced on.
- **project/ds_coop_server.cpp** is a C++ port of tools/coop/mini_psnr.py (HELLO, heartbeats, UDP probes, rooms,
  members, room data and messages; no scores or relay), running in threads inside the host's game, plus one
  message for co-op:
  - `COOP_GET` (0x40): `req u32`
  - `COOP_INFO` (0xC0): `req u32 | key version u32 | key len u16 | key | have pos u8 | block s32 | x f32 | y f32 |
    z f32 | pos age ms u32 | host name blob`, all big-endian, floats as their IEEE bits. The host name is the
    online name the host's own game said HELLO with, empty until it has. The key version starts at a random
    number in each run of the host's game (so a restarted host's session cannot look like the old one); 0 means
    no key yet.

  The host's port hands its key and position to the server in memory (`ds_coop_server_set_key` / `_set_pos`) where
  the dev runs wrote host_key.bin / host_pos.txt. The guest's client thread asks four times a second and keeps the
  last answer; a position is only used while it is under 4 s old, as with the file.
- **Names.** Before main, the guest asks the host's name (COOP_INFO, up to 2 s) and adds `-2` to its own (cut to
  14 characters) when they match, or when the host's game is not up yet. Name rule as np_psnr.c: 3-16 letters,
  digits, `-`, `_`, starting with a letter; else the OS user name; else `PS3Player`.
- **Character names.** The game labels a remote player with its NP online name: the session update (func_005277C0,
  every tick, copy at loc_00527B04) writes it into that player's PlayerGameData +0x90, which the name plate, the
  "<name> has left." texts (func_0090EB88 + 0x90) and the game's own joined/left bookkeeping (wide strcmp,
  func_00571748 / func_00571358) all read. So the swap is made right after that copy (lifted-code.patch,
  ppu_recomp_036.cpp: `coop_name_map`, co-op phantoms only, +0x8C 0 or 1): every write of +0x90 is the character
  name, and every reader sees one name. (A first try overwrote +0x90 once per step from the step hook; the review
  found the per-tick copy puts the online name back in between, so the bookkeeping could store one name and look
  up the other.) The own name is PlayerGameData +0x90 of GameDataMan `[[[TOC-0x788C]-0x8000]]` +8 (UTF-16BE, 16
  units; "RooRoo" in the test save); the step hook passes it to `coop_my_name`, which publishes it keyed by the
  online name (the host's straight into its server's table, a guest's with each COOP_GET; COOP_INFO lists them,
  the host's first). The NpId, Matching2 and the server's member names are untouched. Tested 2026-11-28 (online
  names Host1 / Guest1, both copies the RooRoo save, the guest put down 25 s after arriving): both plates read
  "RooRoo" before and after, the guest got up in the party, the join held. Not covered: a key under a name the
  server renamed (three or more players with one name).
- **Start-up never waits on the server.** In co-op ds_coop.cpp sets `PSNR_RECONNECT=1` (host and guest): the
  runtime's psnr client makes its first connection on a background thread and keeps retrying, so a guest started
  before the host boots normally and joins once the host's game is up.
- **The host at 127.0.0.1.** The host reaches its own server over loopback, so the server records, and hands the
  guest, the host's P2P endpoint as 127.0.0.1. `np_psnr_fix_peer_ip` (ps3recomp libs/network/np_psnr.c), called
  from `parse_member` in sceNpMatching2.c, replaces a 127.x peer address with the server address this client
  connected to, which for the guest is the host's real address. Two copies on one PC (both 127.0.0.1) are left
  as they are.
- **Ports.** The host needs TCP + UDP 36100 (the server) and UDP 3658 (the game's P2P port) reachable; the guest
  only connects out. LAN works as it is; over the internet the host's game asks the router for them (next
  bullet), else a port forward by hand or a VPN such as Tailscale.
- **The relay.** ds_coop_server.cpp forwards psnr relay datagrams ("PSNR" 03 | from | token | to | payload from a
  P2P socket, out as "PSNR" 03 | from | payload to the other player's probed P2P endpoint), and in co-op both games
  send every game datagram through it from the first one (`PSNR_FORCE_RELAY=1`, set by ds_coop.cpp at start;
  np_psnr.c marks a peer relay-only when Matching2 names it). The server is the host's game, so it costs one
  loopback hop. Why from the first datagram: from a phone hotspot (carrier NAT; the host's router also rewrote the
  guest's address to its own 192.168.1.1) the guest joined the room, but its first packets came directly from the
  router's port 59018 and the rest through the relay as its member address :3658 -- two peers to the host's game,
  and the summon never finished ("being summoned", then nothing). With the relay from the start: a join from that
  hotspot held (2026-11-29, ~1,500 / 500 datagrams in the first 30 s, until the player quit); two copies on one PC
  ~14,000 datagrams, 0 dropped. The server logs relayed counts and drops every 30 s; np_psnr logs what it passes on.
- **A host's key copy leaked** (fixed 2026-11-29): the host branch of des_coop_step copies the session key
  (func_00E00D10, into the game's 1 MB network heap at 0x18A00000) once a second to export it and never freed it, so
  after ~30 minutes the heap ran out ("[Dantelion2 Panic] ... OUT OF MEMORY"), the game created and left a room every
  second and then stalled. It now calls func_00DFE768 on it, as the guest branch does.
- **Router ports by themselves: project/ds_upnp.cpp** (ds_upnp.h). `ds_upnp_open` finds the router by UPnP IGD
  (SSDP M-SEARCH, the description at LOCATION, its WANIPConnection / WANPPPConnection control URL) and sends the
  SOAP actions `GetExternalIPAddress`, `GetSpecificPortMappingEntry` (a port already forwarded to another device is
  reported, never taken over; one forwarded here by hand is used and left alone), `AddPortMapping` and
  `DeletePortMapping`; without an IGD it falls back to NAT-PMP (RFC 6886, UDP 5351 on the default gateway). A
  background thread renews each mapping at half its lease; `ds_upnp_close` (atexit) deletes only what it added,
  after checking it still points here. The result line warns when the router's outside address is 100.64/10
  (CGNAT) or private (double NAT): open ports do not help then. The host side of ds_coop.cpp
  (`open_router_ports`) calls it on its own thread once the server listens: TCP 36100 (or `PSNR_SERVER`'s port),
  UDP 36100 and UDP `PS3_NET_P2P_PORT` (3658), a 30-minute lease, asked again every 10 minutes (2 after a failure),
  so a game killed outright leaves nothing open for long; `[coop] router ports ...` in the log says how it went.
  `DES_COOP_UPNP=0` turns it off (ports forwarded by hand, or a VPN). A native test:

  ```
  clang++ -std=c++17 -DDS_UPNP_MAIN project/ds_upnp.cpp -lpthread -o /tmp/ds_upnp
  /tmp/ds_upnp --info     # only reads: the IGD, public / CGNAT / private, existing forwardings, the co-op ports
  /tmp/ds_upnp --open     # adds the three co-op mappings, removes them at Enter
  /tmp/ds_upnp --close    # removes ours left behind by a run that died
  ```

  `--info` never prints the public address itself (its output may go into a bug report). The launchers show the
  router's outside address as a join code for the friend to type (linux/native/launcher.py asks it in Python, the same SSDP +
  description + `GetExternalIPAddress` steps, else NAT-PMP, on a thread). Tested (2026-11-28, one home router
  with UPnP IGD WANIPConnection:1 and no NAT-PMP) read-only: `--info` and the native launcher's query find the IGD
  and a public address in under a second, and list the forwardings. With the owner's OK, on the same router:
  `--open` added TCP 36100, UDP 36100 and UDP 3658 to this machine ("DemonsSouls coop", lease 3600 s) and Enter
  removed them, the router's two other forwardings untouched; a hosted game under Proton logged "Opened 3 ports on
  the router (UPnP)" within a minute (Wine's sockets carry the SSDP search). Killed by the test runner (no exit
  handlers), it left them with the rest of its 1800 s lease, and `--close` removed them. Not tested: a friend
  joining from outside the LAN, NAT-PMP, a router with UPnP off, CGNAT.
- **Join codes: project/ds_joincode.cpp** (ds_joincode.h). A code is the host's public IPv4 as four words, one per
  byte (`a.b.c.d` -> `WORDS[a]-WORDS[b]-WORDS[c]-WORDS[d]`), from a fixed list of 256 words, each with its own first
  three letters. No server: the code is the address, so it changes when the host's address does and is not a
  secret. **The list must never be reordered or changed**: a code from one version has to mean the same address in
  every other. linux/native/launcher.py has the same list in Python (`JOIN_WORDS`, with `joincode_encode` /
  `joincode_decode`); keep the two equal. `ds_joincode_decode` is forgiving: any case; words separated by `-`,
  space, `_`, `,` or tab; a word may be its first three letters or more (a prefix of the word). It returns 1
  for a code, 0 for anything that is not one (a digit, `.` or `:` anywhere, not four words, a word over 15
  letters, or four words of which fewer than three are code words: an address or a host name such as
  `my-pc.example.com` or `big-red-gaming-pc`, used as it is), -1 when three of the four words are code words and
  one is not (a typo; the launchers say so before Play). The Windows / Mac launcher (coop.rs join_problem) and the native Linux
  one (launcher.py coop_problem) also refuse a code with words missing or too many. The launchers pass the Join box's text through as `DES_COOP_JOIN`; the game
  decodes it at start-up in ds_coop.cpp, before the runtime's psnr client reads `PSNR_SERVER`
  (`[coop] join code "..." -> the host's address` in the log). The launchers show `Join code: ...` only for a
  public outside address (ds_upnp's classes); no router answer, CGNAT or a private outside address shows the
  role swap ("Your connection can't host over the internet. Ask your friend to host, ..."). A code carries no
  port, so a host that needs another outside port gives its address. Self-test (every byte round-trips, prefixes,
  separators, addresses left alone):

  ```
  clang++ -std=c++17 -DDS_JOINCODE_MAIN project/ds_joincode.cpp -o /tmp/ds_joincode && /tmp/ds_joincode
  ```

  It prints `PASS (amber-tiger-lake-moon = 6.244.144.163)` (2026-11-29, Linux); the Python list was compared with
  the C one word by word, and the Python decode with the C one on 20,000 generated inputs (no difference).
- **Merged with main (2026-11-29):** the EU lift gets the co-op hooks too (patches/lifted-code-eu.patch regenerated
  with tools/port_patch_eu.py from the merged lifted-code.patch: 224 hunks ported, 0 rejected; applies to an
  unpatched EU lift); co-op on the European disc has not been run. Main's Easy mode (fix 164) uses F7, which was
  the dev "guest joins now" key: in Host / Join the F6 / F7 dev keys are off (joining is automatic there); dev
  runs with DES_COOP_MAILBOX keep them.
- **Self-test.** The same checks as mini_psnr.py, plus COOP_GET, against a native build of the server:

  ```
  clang++ -std=c++17 -DDS_COOP_SERVER_MAIN project/ds_coop_server.cpp -lpthread -o /tmp/ds_coop_server
  PSNR_SELFTEST_CMD=/tmp/ds_coop_server python3 tools/coop/psnr_selftest.py
  ```

  It should end with `PASS: 60 checks` (2026-11-28, Linux). `/tmp/ds_coop_server --client host[:port]` prints
  what a running host's game answers to COOP_GET, for checking a connection by hand.
- **The host's game is always user 1** on its server (the first HELLO from 127.0.0.1), whoever connects first;
  others count from 2. `COOP_TEST_HOST_ID=<n>` (dev) changes that.
- **Tested (2026-11-28, RTX 3070 PC, two copies of the Windows build through Proton, headless, 60 fps, a copy of
  one save in each):** net mode only, the guest joining through the PC's LAN address (so the 127.0.0.1 fix is
  used), 330-390 s per run. Before both copies are in 1-1 the guest joins and leaves a few times, as with the
  mailbox; then:
  - host first, names Host1 / Guest1: one join that holds to the end, Guest1 in body form beside the host (frame dump);
  - guest started 60 s before the host: its first connection waits in the background, connects when the host's
    game is up, and the join holds;
  - both named Slayer, host first: the guest asks, joins as `Slayer-2`, holds; guest first: joins as `Slayer-2`
    without asking, holds;
  - the host forced to user 2 (`COOP_TEST_HOST_ID=2`), host first: holds.
  - Two runs that did not hold, both before fixes now in: same names before the `-2` rule (the guest's own game
    still called itself Slayer while the server said "Slayer 2": joined and left every 15 s), and one run with the
    guest first, as user 1, named Slayer-2 against Slayer (joined and left every 6 s to the end; the same setup
    held in a later run, and the guest can no longer be user 1). Not explained: no Lua prints in that run.

  Before this mode, the mailbox build was tested between this PC (host) and a MacBook (guest) on the LAN: join,
  stay and follow to the Shrine of Storms. Not tested yet: net mode between two machines, real Windows, the
  internet (port forward or VPN), the native Linux build, any launcher's window (the Windows launcher compiles and
  links; the Mac one has not been built).

  **The macOS launcher (2026-11-29, MacBook M2 Pro).** mac/launcher_native/launcher.m is built and checked with
  its `--snapshot` mode (which now waits up to 6 s for the router's answer; `DES_SNAPSHOT_WAIT_MS=0` draws at
  once). Host: "On your network: <LAN IPv4s>" beside the popup, and in the hint's two lines "Your join code: ..."
  with a Copy button, "asking the router...", or the role swap text; the window keeps its height. Join: a box for
  a join code or an address (runs of spaces become one `-`), a code with a misspelt word is turned away before
  the game starts. build.sh links project/ds_upnp.cpp and project/ds_joincode.cpp. The no-router, CGNAT and
  double-NAT texts were only drawn with a scratch build that fakes the router's answer. Tested by playing: a join
  from a phone hotspot to the 3070's host, typed as an address. Not tested: the Copy button, the misspelt-code
  alert, hosting from the Mac.
