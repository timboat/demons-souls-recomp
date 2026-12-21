# The launcher's backend: setup/run.py and progress protocol v1

The Tauri launcher (mac/launcher) runs setup, builds, updates and the cleanup on Windows through one entry point,
`setup/run.py`, and reads its progress as JSON events. SETUP.bat and BUILD.bat call the same entry point in text
mode, so a console run and a launcher run do the same steps. This page is the contract between the two; the backend
owns it (setup/progress.py, setup/run.py, setup/runstate.py, setup/setup_checks.py).

## Starting it

```
deps\python\tools\python.exe -I -X utf8 -u setup\run.py <op> [options] --progress jsonl
```

- `-I` ignores `PYTHON*` variables, so UTF-8 and unbuffered output are on the command line.
- cwd = the kit folder, stdin = null, no window (`CREATE_NO_WINDOW`), inside a job object with
  `KILL_ON_JOB_CLOSE` (and `BELOW_NORMAL_PRIORITY_CLASS` for "leave this PC usable").
- Environment: `DS_GUI=1` (never a question), `DS_PROGRESS=jsonl` (same as `--progress jsonl`), `DS_PARENT_PID`
  (the launcher's pid: on Unix the run cancels itself when it is gone), `DS_DISC_KEY` only when the player typed a
  key (never on the command line).
- The portable Python and MinGit come from `setup/deps.json` (the launcher downloads them before run.py exists).

| op | options | what it does |
|---|---|---|
| `check` | `--image P [--target D]` | read-only: the disc, space, compiler, what is done. One `status` event (+ `error` when the image is not usable). No lock. |
| `install` | `--image P` `--key-env` `--key-file F` `--update yes\|no` `--jobs N` `--low-priority` `--target D` `--accept-microsoft-license` `--dry-run` | checks, then venv, game, decrypt, toolkit, lift, patch, compiler, build, launcher, cleanup. SETUP.bat's arguments also work (image, `--key`, `--rpcs3`, `--no-update`, `--with-update`, `--update PKG`). |
| `build` | `--plan-only` `--jobs N` `--accept-microsoft-license` `--dry-run` `[ninja targets]` | venv, patches (patch_sync), compiler, build, cleanup. `--plan-only`: configure + `buildplan`, compiles nothing. |
| `update` | `--check` / `--install` `--dry-run` | `--check`: one `update` event. `--install`: download, apply, patches, launcher. **Never builds**: `done` carries `rebuild`, and the launcher starts `build` as a new process. |
| `status` | | one `status` event (below). No lock. |
| `cleanup` | `--deep` `--dry-run` | one `cleanup` event. `--deep` also deletes the compiler and build objects; refused while the game runs. |
| `image` | `--trash --token ID [--with-key] [--allow-permanent]` | may the disc image be deleted (setup/disc_cleanup.py)? The first time after an install it proves that nothing needs the image (every step as a no-op with the image forbidden), then one `image` event. `--trash` moves exactly the recorded file to the Recycle Bin: one `trashed` event. No lock (the finished screen asks right before Play). |

Exit codes: 0 ok, 1 error (an `error` event was sent), 2 cancelled, 3 bad arguments.

## Events

Each event is one stdout line: `@@DS ` + one JSON object, UTF-8, `\n`, flushed. Every other line (stdout and stderr
are merged) is log text. Split the stream on `\n` **and** `\r` (CRLF = one break). Every event is also appended,
without the prefix, to `logs/setup_events.jsonl`; the text lines go to `logs/setup_<op>.log` (the last 3 kept).

Common fields: `"v":1`, `"t"` (unix seconds, float), `"ev"`. A field may be `null`.

```jsonc
{"v":1,"t":0,"ev":"hello","op":"install","kit":"v1.8.2","pid":1234,"python":"3.13.17","root":"D:\\Games\\DemonsSouls"}
{"v":1,"t":0,"ev":"plan","op":"install","steps":[{"id":"venv","title":"Python packages","weight":2,"state":"done"}, ...]}
{"v":1,"t":0,"ev":"step","id":"game","state":"start"}          // start | done | skip (+ "why") | fail
{"v":1,"t":0,"ev":"progress","id":"game","done":1203,"total":4410,"unit":"files"}   // files | bytes | objects | chunks
{"v":1,"t":0,"ev":"download","id":"compiler","name":"LLVM 23.1.4","host":"github.com","done":104857600,"total":293601280}
{"v":1,"t":0,"ev":"buildplan","compiles":322,"chunks":129,"spu":6,"steps":330,"total_chunks":129,"minutes":45,"jobs":8,"big":true,"first":true,"text":"..."}
{"v":1,"t":0,"ev":"msg","level":"warn","text":"...","code":"path_long"}    // level info | warn; code / phase optional
{"v":1,"t":0,"ev":"error","step":"game","code":"disk_space","text":"...","hint":"...","need":15032385536,"free":9663676416}
{"v":1,"t":0,"ev":"cleanup","freed":3650722201,"items":[{"path":"deps/xwin-cache","bytes":1200000000,"action":"deleted","why":"a download"}],"deep":false,"dry_run":false}
{"v":1,"t":0,"ev":"update","kind":"zip","current":"v1.8.1","latest":"v1.8.2","notes":"- ...","size":12345678,"available":true,"behind":null,"dirty":false}
{"v":1,"t":0,"ev":"moved","to":"D:\\Games\\DemonsSouls","text":"..."}   // install --target: the kit is now there
{"v":1,"t":0,"ev":"status", ...}                                // check / status, below
{"v":1,"t":0,"ev":"image","eligible":true,"token":"c596…","path":"D:\\discs\\x.iso","name":"x.iso","size":8000000000,"kind":"iso","reasons":[],"sidecar":{"path":"D:\\discs\\x.dkey"}|null, ...}
{"v":1,"t":0,"ev":"trashed","ok":true,"how":"recycle","message":"..."}   // ok false + "code": "need_permanent" (ask again, --allow-permanent) or why not
{"v":1,"t":0,"ev":"done","ok":true,"exit":0}                     // update --install adds "rebuild": bool, "changed": n
```

Rules:
- `hello` first (one per run), then `plan`. `plan` may come again (the worker resends it); the last one wins.
- Exactly one `done`, last. A stream that ends without `done` means a crash. (The supervisor sends `crashed` + `done`
  itself when its worker dies; only a killed supervisor leaves no `done`.)
- `progress` and `download` at most 4 a second per step; the last one (done == total) always. Byte counts are
  integers.
- Step ids are stable lowercase words; titles are English fallbacks. Steps may appear that are not in the plan
  (an update's patches step may relift: `lift`, `patch`). Ids: `venv game decrypt toolkit lift patch compiler build
  launcher cleanup` (install), `venv patches compiler build|plan cleanup` (build), `download apply patches launcher`
  (update --install).
- The text lines may include the console's own `=== [n/6] ...` lines: ignore them once `hello` was seen (the
  adapter for them is for kits older than this protocol).
- `cleanup.items[].action`: `deleted`, `failed` (in use), `would_delete` (dry run), `kept` (+ `kind`: compiler,
  tools, lifted, build, game). `path` is relative to the kit with `/`, except the PS3 keys file (absolute, outside
  the kit).

### `status` of `check`

```jsonc
{"ev":"status",
 "image":{"kind":"iso|zip|folder","title_id":"BLES00932","supported":true,"region":"US|EU|ASIA|JP","serial":"BLES-00932",
          "name":"Europe","encrypted":true,"key_found":"beside|none","update_104":false,"redump_page":"http://..."} | null,
 "space":{"need":15032385536,"free":40000000000,"drive":"D:"},
 "compiler":{"have":"portable|vs|none","needs_licence":true,"vcruntime":"system|python|missing"|null},
 "state":{"game":"done","decrypt":"done","toolkit":"todo","lift":"todo","patch":"todo","compiler":"done","build":"todo"},
 "folder":{"path":"...","problem":null|"path_chars"|"path_unc","warnings":["..."]}}
```

`needs_licence` is false once xwin finished in this folder: `deps/.ms_licence_accepted` (written by
setup/build.py, kept by `cleanup --deep`) remembers that the player accepted Microsoft's licence, so the build
after "Remove everything but the game" fetches the CRT + SDK again without a licence screen.

### `status` of `status`

```jsonc
{"ev":"status","kit":"v1.8.2","built":"v1.8.1"|null,"has_build":true,"stale":true,"region":"EU"|null,
 "state":{"venv":"done","game":"done",...,"launcher":"todo","cleanup":"todo"},
 "lock":{"op":"build","pid":5521}|null,"game_running":false,
 "last":{"op":"install","ok":false,"step":"lift","code":"lift_failed"}|null,"no_rebuild":false}
```

`stale` is PLAY.bat's test (patches/ against port/build_opt/built/) plus `update_pending.txt`. `built` is
port/build_opt/built/VERSION (written by every full build).

## Error codes

`disk_space` (`need`, `free`, `drive`), `path_chars`, `path_long`, `path_unc`, `not_writable`, `image_unreadable`,
`image_missing`, `not_demons_souls` (`title_id`), `disc_key_missing` / `disc_key_wrong` (`page`, `serial`),
`eboot_hash`, `update_missing`, `network` (`host`, maybe `status`), `tls` (`host`), `download_hash` (`host`),
`licence_needed` (`url`), `rpcs3_needs_runtime`, `compiler` (maybe `missing`), `app_control`, `quarantined`
(`path`), `file_in_use` (`path`), `patch_failed`, `lift_failed` (`log`), `build_failed` (`detail`: the first
compiler error line, `log`), `system_packages`, `locked` (`pid`, `op`), `game_running`, `cancelled`, `crashed`
(`exit`), `internal` (bad arguments: `detail_code: "bad_arguments"`). `hint` is an English fallback when there is
something the player can do.

## Cancel, lock, state

- **Cancel:** create `logs/cancel.request`. The run checks it between steps and inside long loops (extract,
  downloads, the lift's tools, ninja), stops its tools and ends with `error{code:"cancelled"}` + `done{exit:2}`.
  Terminate the job after 15 s. The next run deletes a leftover request.
- **Lock:** `logs/setup.lock` = `{"op":..,"pid":..,"start":..}` on one line, created exclusively by install, build,
  update --install and cleanup (SETUP.bat and BUILD.bat too). A lock whose pid is gone (or was reused) is stale.
  PLAY.bat refuses to start while it is live.
- **Game running:** build, update --install and cleanup --deep end with `game_running` while this kit's
  DemonsSoulsRecomp.exe runs.
- **Resume:** run `install` again; done steps are found from disk markers. `logs/setup_state.json` (op, inputs,
  started, finished, ok, step, code, keys_file) is only for the launcher's "Continue?" screen and never holds a
  typed key.
- **Play:** after `status` (and the plan card when `stale`), start PLAY.bat with `DES_LAUNCHER=1` and
  `DES_BUILD_CHECKED=1`: PLAY.bat then skips its own stale test and never opens the rebuild window.
- **Launcher step:** `install` and `update --install` put the newest release's `DemonsSoulsLauncher-Windows.exe`
  in the kit as `DemonsSoulsLauncher.exe` (digest-checked) when it differs; `DES_KEEP_LAUNCHER=1` turns that off.
  The game build makes no launcher. When a `build` ends and the folder has no Tauri launcher (a git clone, or an
  update started by a classic launcher), it fetches the same file; offline it says that PLAY.bat starts the game.
- **The classic launcher** (`DemonsSoulsLauncher-classic.exe`, gone since NOTES fix 347) is deleted by these steps once
  the Tauri one is there. While it is running, or on a PC without WebView2, it stays, with a message.

## The launcher side (mac/launcher, NOTES fix 246)

- `src-tauri/src/proto.rs` reads this protocol, `runner.rs` starts the child (job object, priority, cancel),
  `bootstrap.rs` fetches Python and MinGit from `setup/deps.json` before `run.py` exists, `setup.rs` holds the
  window's commands, `setup_report.rs` the redacted report, `launcher_ini.rs` the shared `launcher.ini`.
- `src/setup/model.ts` is the reducer the screens are drawn from; `src/setup/fixtures/*.jsonl` are real dry-run
  streams (`make_fixtures.py`) plus hand-made failures, replayed by the TS tests and by `tests/fake_backend.py`
  (`DS_BACKEND_CMD` in debug builds).
- The launcher's own bootstrap sends a `plan` with `"boot": true` (steps `python`, `git`) and `download` events in
  the same format; the backend's `plan` keeps those rows in front.
