# DemonsSoulsLauncher.app

The plain AppKit launcher window for the macOS build (once the counterpart of the classic Windows launcher).
One file of plain AppKit (`launcher.m`), plus the game's `project/ds_upnp.cpp` for the router's address and
`project/ds_joincode.cpp` for the join codes; nothing to install.

```sh
mac/launcher_native/build.sh        # -> DemonsSoulsLauncher.app in the port's folder
```

`mac/rebuild.sh build` runs that after the game is built.

- Settings are kept in `launcher.ini` in the port's folder, in the Windows launcher's format. Keys only
  the Windows launcher has are left as they are; the Mac-only ones start with `mac_`.
- PLAY sets the variables `mac/play.sh` reads and runs it. A non-zero exit offers a report.
- Co-op (docs/COOP.md): `coop` (0 Off, 1 Host, 2 Join) and `coop_join` (the host's address), the same keys as
  on Windows. PLAY sets `DES_COOP=host` / `join` and `DES_COOP_JOIN`; Host shows this Mac's IPv4 addresses and the
  router's public one (`ds_upnp_external_ip`, asked off the main thread; a CGNAT or double-NAT address is shown
  as "ask your friend to host" instead). Host shows the public address as a join code (four words, with a Copy
  button); Join takes a code or an address, and turns a code with a misspelt word away before the game starts.
  The game itself opens the ports on the router while it hosts (UPnP, else NAT-PMP).
  With Boss rush or the Randomiser as the game the Co-op setting is greyed out and not passed on.
- Randomiser (tools/make_random.py): `game` 4 / 5 / 6 (Items / Enemies / Items + enemies, the row under Game)
  set `DES_RANDOM=items` / `enemies` / `both` and leave `DES_GAME` unset; `random_hp` 1 (Enemy HP: Their own)
  sets `DES_RANDOM_HP=own`. The same keys and numbers as the Windows launcher.
  The Run box (in Boss rush souls' place) picks the run in `random/runs/<n>/` and sets `DES_RANDOM_RUN=<n>`; it is
  not kept in `launcher.ini` (it starts on the last played run, whose mode and enemy HP are restored).
- Controls: `[controls]` in `launcher.ini`, the same action and key names as on Windows, so
  `tools/kbm_icons.py` draws the same button icons. Before each Play they are written as a
  `PS3_INPUT_MAP` file (`cache/launcher_input.toml`); its `[mouse]` section is copied from `mac/input.toml`.
- Check for updates: `git fetch`, then, if you agree and the folder has no changes of its own,
  `git pull --ff-only` and `mac/rebuild.sh toolkit lift build` in Terminal.
- Report a problem: the first and last 400 lines of both logs and this Mac's specs in
  `logs/report_<date>.zip`, with your user name and home folder taken out.

For tests: `DES_LAUNCHER_INI=<file>` moves `launcher.ini`; `--snapshot <png>` and
`--snapshot-controls <png>` draw a window into a file and quit; `--report-only` makes the zip and prints
its path; `--play` starts the game with the saved settings and no window.

`mac/launcher/` is a separate, larger Tauri launcher (install from the disc image, saves, rebuilds).
