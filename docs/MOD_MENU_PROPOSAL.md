# In-game mod menu (GTA-style): proposal

Status: the original research and proposal (2026-12-13), kept for the record. A menu has been built since, for native Linux and the USA disc (README; docs/NOTES.md fixes 251-256). The facts come from four read-only investigations of
the code (cheats and hooks, overlay and input, the mods system, what is known about the game's memory) and a critic that
re-checked their claims. Where something was only read and never run, it says so.

## What you would get

A menu the player opens with a key or a controller chord while playing. It draws over the game, and the player toggles
and adjusts things live: god mode, Easy mode (damage taken), mana regeneration, game speed, warp to a stage, teleport,
add souls, full heal; later event flags, items, picture filters, and a read-only list of the installed mods.

## What already exists (so the menu is mostly plumbing)

- **One hook point does all the live work today.** `func_0001B8D0`, the game's per-step function, is patched at its top
  (`patches/lifted-code*.patch`, six regional copies). It already runs god mode, Easy mode, mana regen, souls injection
  (boss rush), warp, teleport, co-op glue, and writes the game's time-step float. It runs on the main game thread, so
  reading and writing game memory from there is safe.
- **But almost every switch is latched at start** in function-local statics fed by `DES_*` environment variables. The
  only live toggles are F9 (god) and F7 (Easy), and those hotkeys are stubs on Linux, macOS and Android
  (`ps3_host_hotkey` returns 0 off Windows).
- **Verified (run, US disc):** player HP / MP / stamina and the "does not die" flag word, souls (`PlayerGameData + 0x78`),
  stage manager warp (map id, spawn point, request byte), position read / teleport, the step float, the menu-open mask.
- **Read but never run:** the event-flag bitmap. **Unknown:** inventory writes. Regional verification is thin: the
  1.04 and Asia / Japan builds are hand ports.
- **Drawing:** one overlay path exists on D3D12, Vulkan and Metal, `ps3_overlay_image`: a premultiplied RGBA picture up to
  2048x512, placed by fractions of the screen. The boss rush timer already owns that single slot. The text overlay
  (`ps3_overlay_set`, 5x7 font) is a no-op on macOS and opaque, so it is not usable. There is no UI library, and no
  TTF in the repo.
- **Input:** everything funnels through `libs/input/cellPad.c` (`cellPadGetData`), where `g_ps3_pad_inject` is already
  OR-ed into port 0. Nothing can *mask* the pad yet. Android's touch controls have no menu button.
- **Mods:** "mods" are launch-time only (game-file overlays, Lua event scripts, C features behind env vars, texture
  replacement). There is no plugin interface and no per-mod switch in any launcher. A menu can list them, not toggle them live.

## Proposed architecture (minimal, one patch line)

1. **`project/ds_modmenu.cpp`**, shared by every platform and region. A plain struct of live settings (toggles,
   numeric steppers, one-shot requests), initialised from the existing `DES_*` variables so launchers, `play.sh` and
   tests keep working. It also holds the menu state machine and a small CPU rasteriser with a built-in bitmap font
   (it must not depend on `timer_font.bin`, which exists only in boss-rush copies).
2. **One hook line**, `dsmod_step(ctx)`, next to `br_step()` / `des_coop_step()` at the top of `func_0001B8D0`. All guest
   reads and writes happen there. The god / Easy / mana blocks change to read the struct instead of their statics:
   the only hunk that has to be mirrored by hand in the six regional patches. A per-disc address table lives in the
   module; an unknown build fails closed (the menu opens with game-state pages greyed out).
3. **Input in `cellPadGetData`**, after the `g_ps3_pad_inject` block: detect an open chord from the raw state (keyboard:
   a free key such as F10; pad: Select+L3 or Select+Start held; Android: a touch MENU button or the same chord). While
   open, zero port 0's buttons and sticks, hold "stale until released" on open and close so nothing sticks, and feed
   d-pad / cross / circle edges to the menu. The same code gives Linux, macOS and Android the F7 / F9 keys they lack.
4. **Drawing through `ps3_overlay_image` only**, a panel of about 900x512, redrawn only when something changes. Phase 1
   disables the menu when boss rush is on, which avoids sharing the one slot with the timer.
5. **Gating and safety:** hard-disable (or hide the game-state pages) when co-op is on or boss rush is on; show an
   "altered session" marker after a persistent edit; snapshot the save folder before the first persistent write
   (`make_mods`' `mod_backups` copy is the precedent); persistent edits (souls, items, flags) are opt-in.

## Phases

| Phase | What | Why this order |
|---|---|---|
| 0 (about a day) | **Spike on native Linux, US disc only:** the chord and pad swallow in `cellPadGetData`, three rows (God, Easy %, Mana regen) drawn through the overlay, god and Easy reading the new struct. Test with `PAD_FILE` / `PAD_SCRIPT`, plus by hand: open and close mid-roll, mid-sprint, inside a game menu. | Proves the riskiest part: taking the controller and drawing over a running game, with the world still running. |
| 1 | The same on Windows, Linux, macOS and Android; the hook line in all six regional patches; the F7 / F9 fix; gating rules; English-only text; a small settings file the launchers can also write. | Everything in it already works from env today, so it adds no new guest addresses. |
| 2 | Actions that call or write new game state: warp through the game's own warp function (not the raw writes), teleport and "where am I" readout, add souls (with the cap), full heal, a game-speed multiplier (needs a test: a tiny positive step as "pause"; zero has never been tried), mana rate. Region by region, each action disabled where unverified. | These need a "safe to act" check (player exists, game menu mask is 0): a warp during a save load never settles. |
| 3 | Event-flag page, item grants, a read-only mod list with "restart to apply", live picture-filter setters in the three renderers, composing the menu with the boss rush timer. | Each needs a new verification (flag bitmap layout, item function, renderer changes). |

## Risks and things to know

- **Saves:** anything written to HP, souls, flags or items reaches the game's next autosave (262,144-byte slot files that
  nothing here parses or validates). Hence the snapshot and the opt-in rule.
- **Co-op and boss rush:** co-op drives the game's own session code and boss rush is a timed, scored mode: the menu is off in
  both. The online servers are gone, so anti-cheat is not a concern, but the menu should still say when a session is altered.
- **No pause:** Demon's Souls never pauses for its own menus, so with the menu open the world keeps running and enemies keep
  hitting. Phase 1 accepts that (god mode is a menu entry); a "slow-mo while open" option needs the step float tested.
- **Patch burden:** every new hook hunk is six patch regenerations. That is why the design is one call plus a table.
- **Input per platform:** Windows needs focus gating; Steam Deck's Steam Input may remap Back / Guide / paddles, so the chord
  must use only buttons the game actually receives; macOS eats F11; Android needs a touch button or the chord. The input
  pollers run on several threads, so the swallow needs one owner for the "menu open" flag.
- **Text:** English-only ASCII in the built-in font for phase 1; a size scale and high contrast; legible at 720p and on a Deck.
- **Cost when closed must be zero:** one volatile read per step.
- **Resolution and picture filters are not live** (true when this was written; the Settings menu changes them while the game
  runs since NOTES 497 and 512).

## Decisions for you

1. Are God / Easy / Mana / speed / warp / souls the right first features, or is something else the main point (item spawner,
   boss select, NPC states)?
2. Open chord: F10 on keyboard and Select+L3 on pad. OK, or something else?
3. English-only for now?
4. Co-op and boss rush: menu off entirely (proposed), or only the game-state pages?
5. Should the launcher get an "enable mod menu" checkbox (off by default), or always on?

---

## Update 2026-12-13: the full GTA-style menu (spawning, teleports, noclip, items, debug tools)

The goal grew from three toggles to a full menu. A second round of read-only research (spawning, teleport / noclip / debug,
the Lua command bridge, the menu UI) changed the plan in four ways.

1. **Backbone = host pokes, not Lua.** The game's Lua bindings (item grant, event flags, warp, teleport, set HP...) are plain
   lifted C++ functions that ignore the Lua state and load their managers from the TOC. The host can call them directly
   from the step hook (save the PPU context, set r3..r8, call, restore: the pattern `des_chr_where` already uses). That works
   on the stock game with no script changes. A Lua bridge (the game embeds **Lua 5.0.2**, not 5.1) is only needed for
   Lua-side machinery (timers, dialogs, effects) and means a rebuilt script tree, so it is a later, optional channel.
2. **Spawning is the hard part, and it splits in two.** The game has no free-form "spawn enemy" function: every enemy and NPC
   is a map-placed part that exists as a character from block load and is only enabled, disabled, moved or flagged by
   event scripts. So:
   - **Realistic now:** *bring a placed enemy to me* (enable it, put it at the player, make it target the player, optionally
     make it an ally), *kill nearby / kill all non-boss*, *boss rematch* (clear kill flags + warp: boss rush already does
     this), *NPC unlock*, and **items**.
   - **Hard, later:** brand-new instances of arbitrary models (needs a build-time map patch with parked spare enemy parts, or
     finding the character constructor: the named `readable/` copy of the enemy manager mentioned in NOTES is not in this checkout).
3. **Items work, with names.** `AddInventoryItem` (func_00447748, type + id + quantity) is a plain call; the popup is
   func_0043FC58. A local tool can read the player's own disc (`gameparamna.parambnd` + `item.msgbnd`, FMG 10-14) into a
   catalogue (2,120 rows found: 1,838 weapons, 118 armour, 28 rings, 136 goods, English names) and a per-map enemy table
   (935 addressable placed enemies). Nothing from the disc is committed; the menu builds its tables locally.
4. **UI needs a bigger canvas:** the single overlay picture is capped at 2048x512; a scrolling list menu with a description
   box wants 2048x1024 (a one-constant change in each of the three renderers, regenerated into `ps3recomp-local.patch`).

### Feature catalogue (phase in brackets)

| Feature | Mechanism | Feasibility |
|---|---|---|
| God mode, infinite souls, set souls, position / block / speed readout [1] | existing per-step pokes | ready |
| Warp to any archstone / world, teleport to boss fog / presets / saved slots [1] | game's own warp function, then place after the map settles | ready; host call not yet run |
| Safe-to-act check + settle hold (no player, loading, game menu open, 2 s after a load) [1] | player + stage manager + menu mask | easy |
| Noclip / fly [1 spike, 2 ship] | collision / gravity bits in the player flags, fallback: write position each step | moderate, bits unproven |
| **Give item** (weapons, armour, rings, goods; real names, quantity, search) [1 spike, 2 ship] | AddInventoryItem + popup | ready (read, not run); weight / limit branch unchecked |
| Bring placed enemy to me / ally, wake, kill nearby, kill all non-boss [2] | enable + copy position + target / team, ForceDead | easy-moderate |
| One-hit kills, damage multiplier [2] | edit the existing Easy-mode hunk (six patch regenerations) | easy |
| Game speed [2] | the time-step float (zero never tried; the adaptive block overwrites it) | moderate |
| Event flag viewer / setter, boss rematch, NPC unlock [2-3] | flag functions, boss-rush recipe | easy |
| Saved teleports, favourites, settings file, launcher "enable mod menu" box [2] | `modmenu/` folder, launcher checkbox | easy |
| Spells, FFX, level / stat editing, world tendency [3] | proxy calls, unverified fields | moderate |
| New enemy instances, other-world enemy models, free camera, time of day, weather, hitbox draw [later] | not located / build-time patches | hard |

### Phases

- **0 (running now):** the spike on native Linux: opt-in `DES_MODMENU=1`, open chord, pad swallow, overlay panel, God / Easy / Mana.
- **0b (1-2 days):** the riskiest host-call spike: a `guest_call` helper + safe-to-act predicate, then `give_item`, "bring one placed enemy
  to me and remove it again", a real warp then teleport to a boss fog with no floor drop. Exit: the item appears with the right quantity and
  survives a save reload; the enemy appears and attacks within 2 s.
- **1 (about a week):** widget toolkit (pages, scrolling lists, auto-repeat), 2048x1024 canvas, Teleport page, God / souls / readouts, noclip.
- **2:** Spawn page (items with names, bring / ally / kill), flag viewer, speed, damage hunk, persistence, launcher checkbox, save snapshot rule.
- **3 / later:** Lua tier, stats, spells; new-instance spawning; free camera; time and weather.

### Risks

Save corruption (items, flags, souls and NPC states persist at the next autosave: snapshot the save folder before the first persistent
edit, show an "altered session" marker, only give catalogue ids); crashes on missing resources and warps during loads; co-op and boss
rush (the menu stays disabled there, they own the overlay slot and the print channel); everything is US-disc-only until the other five
regional patches get their address tables; input per platform (no L3 on Android, Steam Deck chord untested).

### Questions for you

1. v1 = US disc, Linux first: OK? 2. Enemy spawning: is "bring placed enemies to me, hostile or ally" enough for v1, or do you want
arbitrary new enemies (a much bigger project: map patching or reverse-engineering the constructor)? 3. Mandatory save backup before the first
item / flag edit, or a separate cheat save slot? 4. Allowed in co-op and boss rush later (needs a second overlay slot)? 5. May the menu build its item and
enemy lists locally from the player's own disc files (nothing committed)? 6. Chord: F10 / Select+L3 (as in the spike)?

### Decisions (user, 2026-12-13)

1. **Scope:** US disc first; Windows and Linux first. macOS and Android both come after the menu is working.
2. **Spawning:** the menu should be able to spawn ANY NPC or enemy, as friendly or as an ally (enemies included). This rules out the
   "bring placed enemies to me" shortcut as the whole answer: it needs real runtime character creation (or a build-time map patch
   with parked spare parts as the fallback). Research and a spike are queued.
3. **Saves:** a backup of the save folder before the first persistent edit is mandatory (plus the "altered session" marker).
4. **Co-op and boss rush:** menu disabled there for now, until tested more.
5. **Local catalogues:** the item / enemy / NPC lists are built from the player's own game files at setup and again when the
   kit is updated (a tool run by SETUP / BUILD, output not committed).
6. **Chord:** F10 on the keyboard, SELECT+L3 on the pad.
