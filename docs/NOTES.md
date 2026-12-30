# Demon's Souls (BLUS-30443) — ps3recomp port notes

> **Development log.** This is the running log of how the port was made, kept as written: fix by fix,
> with the reasoning and measurements. Paths are relative to the original working folder (`port/`,
> `tools/`, `game/` match this repo after SETUP.bat). "scratchpad" scripts are throwaway test
> helpers that are not part of the repo. The *Recipe* section is what `setup/setup.py` automates.


## Inputs
- `../Demon's Souls (USA).zip` — Redump ISO, CRC32 eb51fbeb (matches redump.org/disc/16199).
- Disc key: the one that comes with your dump (Redump page → Metadata → Disc Key, or a .dkey file);
  SETUP.bat asks for it. Not included here.

## Recipe
```bash
# 1. pull + disc-decrypt files straight out of the zip (AES-128-CBC, IV = sector number BE)
MSYS_NO_PATHCONV=1 python -P tools/iso_extract.py "../Demon's Souls (USA).zip" game /PS3_GAME/USRDIR/EBOOT.BIN
# 2. SELF -> ELF (official RPCS3 build in ../deps/rpcs3, no firmware needed)
../deps/rpcs3/rpcs3.exe --decrypt game/PS3_GAME/USRDIR/EBOOT.BIN      # -> EBOOT.elf
# 3. ps3recomp (../deps/ps3recomp @ 4e8f3ca, v0.18.0); run from port/
R=../../deps/ps3recomp
python $R/tools/ppu_loader.py game/EBOOT.ELF -o out/
python $R/tools/gen_imports.py game/EBOOT.ELF -o out/imports_named.json
python $R/tools/ppu_lifter.py game/EBOOT.ELF --functions out/EBOOT.functions.json \
       --hle-stubs out/EBOOT.imports.json --output recompiled/          # \~4 min, 2.4 GB
python $R/tools/extract_spu_images.py game/EBOOT.ELF --output spu/images
python $R/tools/build_spu_workloads.py --images spu/images --lifted spu --out spu/spu_workloads.c --constructor
python $R/tools/gen_hle_nids.py --all --out recompiled_hle_nids.cpp
```
Don't run ps3recomp tools with `-P`/`-I`: they import sibling modules from their own dir.

## First-lift results (2026-10-26)
- ELF: entry 0x124c0, TOC 0x19b5040. Executable range 0x10200–0x16BB5E4 (\~22.7 MB).
  Section names are stripped; use the flags (0x6 = exec).
- 77,283 OPD descriptors → 104,131 lifted functions (incl. 11,136 tail-entry wrappers), 48 chunks, 28.5M lines.
  - 97,930 in exec range: **0 unhandled instructions**, 24k `.word` (inline data/jump tables).
  - 6,201 bogus "functions" in rodata/data (0x16BB5E4+, includes the embedded SPU ELFs): 4.26M `.word` +
    441k junk-insn TODOs. Dead weight — prune before building (most of the 2.4 GB).
- 12 SPU ELFs (858 KB), all lifted (91–94% coverage each):
  0 Edge zlib · 1 FromSoft SpursTaskCommandDispatcher · 2–3 FFX particle movement · 4–5 FFX cluster draw ·
  6–8 Havok physics (solver / narrowphase / collision queries) · 9 Havok anim sampling · 10 synth2 ·
  11 Sony MultiStream (loads DSP modules at runtime → same blocker as the Scott Pilgrim port).
- Imports: 389 across 25 libs; \~308 have an HLE impl. Missing 81: cellSail 25 (movie player),
  online (sys_net/sceNp/cellHttp/Avc2) \~20, cellSpurs queue funcs 5, cellAtrac 5 unnamed, cellAudioSetPortLevel,
  cellFsAioWrite, sys_prx_register_library. List: `port/out/truly_missing.txt`.
- Strings: Dantelion2 (`n:/dantelion2_autobuild/...`), `n:/DemonsSoul/Source/...` assert paths (168 files),
  Havok hk550, FaceGen, Lua. RTTI mostly Havok only.

## Build + boot (2026-10-26)
- Lift with `--code-end 0x16bb5e4 --chunks 128` (no bogus data functions: 94,017 funcs, 445 MB, 53 s).
- Project = ps3recomp template in `port/project` (name DemonsSoulsRecomp). `build.bat [target]` configures
  `port/build` with clang-cl + portable LLVM (no CMAKE_BUILD_TYPE → template's -O1) and runs ninja.
  Full build \~1 min on this machine. `-DDS_BOOT_HARNESS=ON` (currently ON in port/build) swaps in the
  toolkit's instrumented `runtime/ppu/tests/boot_main.cpp` (thread dump at 8 s/15 s, WATCHDOG_AT="a,b").
- Game data: `python -P tools/iso_extract.py <zip> game --all` (all 12,511 files, 8.0 GB, \~1 min).
- Run: see `tools/run_capture.ps1` for the env (PS3_HDD0_ROOT, RSX_LIVE_DRAW=1); don't launch it with
  -ExecutionPolicy Bypass (blocked) — run the same lines directly.

### Fixes so far
1. **ps3recomp lifter bug (deps/ps3recomp/tools/ppu_lifter.py, local edit, upstream-worthy):** `--hle-stubs`
   replaced each import stub with `ps3_hle_call` but dropped the stub's `std r2,40(r1)`. GCC-built callers
   reload r2 from that slot after the bl → TOC 0 on a fresh frame → NULL globals in static ctors.
   Now emits the store when the original stub has it (0xF8410028).
2. **SPURS job binaries:** not ELFs, so extract_spu_images misses them. Run with `SPU_DUMP_MISS=port/spu_miss`,
   then `python tools/lift_spurs_jobs.py ../deps/ps3recomp port/spu_miss port/spu` (wraps at LS 0, lifts,
   writes `spu/jobmods_register.c` keyed by raw fingerprint) and rebuild. One job so far
   (fp BD46853E5ADE5098, 2064 B, lives in the EBOOT at 0x177B600) — runs, returns 0.
- Debug aid: `scratchpad patch_drain.py` adds `ds_toc_check(ctx)` (stubs.cpp) to every chunk's
  DRAIN_TRAMPOLINE; logs the first calls returning with r2 ∉ {19B5040, 19D3BAC, 19C448C}. Re-apply after relift.
- Multi-TOC: TOC1 0x19B5040 (58k funcs), TOC2 0x19D3BAC (15k, SDK/runtime side), 0x19C448C (36);
  linker stubs `std r2,40(r1); addis/addi r2 ±0x1EB6C; b` handle switching and lift fine.

3. **GCM command buffer layout (cellGcmSys.c):** begin was ioAddress; real libgcm (and RPCS3) reserve
   4 KB: begin = ioAddress + 0x1000, put = get = 0x1000. FromSoft's SPU command dispatcher writes `put`
   as (current - begin) + 0x1000, so the walker sat 4 KB behind forever (HighGraphics label wait).
   `GCM_BEGIN_AT_IO=1` restores the old layout.
4. **Real file names (tools/udf_rename.py):** ISO9660 names on the disc are mangled ("DS_FILTER_SHADERBND.DCX",
   31-char cuts). The script reads the UDF 2.50 tree (metadata partition) from the plain head of the image
   and renames all 12,503 files. Run once after iso_extract --all. HDD1 cache lives in `hdd1/` (PS3_HDD1_ROOT);
   wipe `hdd1/cache` if it was written while files were missing.
5. **_cellSpursLFQueuePushBody (cellSpurs.c, new) + faithful _cellSpursLFQueueInitialize:** port of RPCS3's
   cellSyncLFQueue PPU2SPU push (GetPushPointer/CompletePushPointer) under the lock-line lock, waking the
   waiting task via m_hs1[] -> spu_taskset_signal_task. Feeds the Edge zlib inflate tasks (SPU image 1);
   without it every .dcx stayed compressed. `LFQ_OLD_INIT=1` = old init. `LFQ_DBG=1` logs pushes/elements.
6. **SPURS JOBLIST (cellSpurs.c jc_execute):** opcode 6 was skipped ("TODO"). FromSoft uploads shader
   microcode to VRAM via copy jobs in a CellSpursJobList, so every fragment program slot stayed zero.
   Plus a second runtime job binary (fp B1463A6F2DF960AC, 384 B, the DMA-copy job) lifted via lift_spurs_jobs.py.
7. **1D textures (rsx_live_draw.c):** decode rejected dimension 1; now decoded as height-1 2D.
- Debug switches added: LD_PSO_DBG=2/3 (hexdump / distinct FP regs), GCM_SUBCH_LOG=\<n>,
  SPU_PUTWATCH=\<ea>[,len], LFQ_DBG (also dumps flag+0x80/+0x100 when an EF wait blocks).
- All runtime edits: `patches/ps3recomp-local.patch` (re-apply after re-cloning ps3recomp).
- Frame dumps: LD_FRAME_DUMP=\<dir> LD_FRAME_DUMP_EVERY=\<n> (PPM). PrintWindow/screen grabs of the D3D12
  window come out blank -- use the dumps.

8. **Zombie SPURS tasks (spu_workload.c / spu_channels.c / cellSpurs.c):** Shutdown/JoinTaskset were no-ops,
   so tasks of destroyed Edge zlib tasksets kept running; the game reused that memory as its file read buffer
   and the zombies wrote 0x03 bytes into compressed data (one segment in \~26 inflated 3 bytes short -> its
   task skips the counter decrement -> loader waits forever). Now Shutdown marks the taskset, its tasks halt
   at their next lock-line atomic (and are released from WAIT_SIGNAL), JoinTaskset waits until they're gone,
   CreateTaskset at the same EA clears the mark. Found via SPU_ATOM_EAS per-task tracing + Edge zlib's own
   error printf (hand-patched into spu_0000.../spu_recomp.c C1A0, lost on SPU relift).
9. **GCM ring recycle:** `GCM_NO_TITLE_RECYCLE=1` (needed): the runtime's "title overran its ring" rescue
   rewound put/get under FromSoft's SPU dispatcher (it wraps its own 32 KB ring) -> label wait forever.
10. **PSN offline identity:** `PS3_NP_STRICT_OFFLINE=1` (needed): GetNpId/OnlineId/OnlineName return
    SCE_NP_ERROR_OFFLINE when signed out (as RPCS3), + sceNpManagerGetAvatarUrl implemented. With the fake
    "PS3Player" account the game sat on a black pre-title screen forever (17 file opens -> 98+).
11. **cellSpursQueuePopBody** (SPU2PPU LFQueue pop, RPCS3 port). The game's pops hit a dir=0 queue
    (q=0x181C5080, size 16 depth 250, non-blocking) -> currently returns PERM; not yet understood.
- Stale HDD1 cache: runs that hit the bugs above left truncated cache files (ds_flver 393216/752688) ->
  wipe `hdd1/cache` after fixing anything in the load path.
- **RPCS3 as oracle:** firmware 2.76 from the disc's PS3UPDAT.PUP installed in deps/rpcs3
  (`rpcs3 --installfw`). `rpcs3 --no-gui game/PS3_GAME/USRDIR/EBOOT.BIN` boots the game; its log
  (logs/rpcs3_boot1.log) has every sys_fs_open in order -- the reference boot sequence.

12. **SPURS queue layout (SUPERSEDED by 19 -- the LFQueue assumption was wrong):** `_cellSpursQueueInitialize` wrote a CellSyncLFQueue line
    (direction at +0x24, m_bs=-1, eaSignal=taskset). The particle taskset (0x18394800) reports through
    q=0x181C5080 (SPU2PPU, 16 B x 250) and the PPU polls it with cellSpursQueuePopBody -- on the old guessed
    layout the direction read 0 and nothing was popped.
13. **MultiStream / ATRAC:** MultiStream loads Sony's ATRAC decoder from /dev_flash/sys/external/flashATRAC.pic.
    The runtime's default dev_flash is the ps3recomp author's `D:/recomp/...`; `PS3_DEV_FLASH` must point at a
    real tree (deps/rpcs3/dev_flash after `--installfw`). The decoder is copied into LS 0x32890 at run time ->
    "branched into unlifted LS -- ending the job" killed the MultiStream task; `SPU_INTERP_UNLIFTED=1` runs it in
    the SPU interpreter. Even so, ATRAC-on runs stall at the BGM stream (ds_bgm_other.mowb); with no flash tree
    MultiStream just skips ATRAC (silent music) and boot gets further. run_capture.ps1 uses the latter for now.
14. **SPURS task identity race (cellSpurs.c CreateTask / spu_workload.c):** CreateTask stored the new task's
    taskset/id in the shared globals g_ydkj_real_taskset_ea/taskid and spu_workload_dispatch_async read them back.
    Havok's thread and the particle system's thread create tasks at the same time, so a particle task (image 3/4)
    could start with Havok's TaskInfo: its parameter-block DMA used Havok's argument words, the table base came out
    0, it read "\x7FELF" from EA 0 and hit HALT-ASSERT heqi pc=0x05508 (the dt3 run shows image 3 in taskset
    0x179ED800 = Havok's). Now CreateTask and the task-exit restart path name the task per thread
    (spu_workload_set_dispatch_task, thread-local) and dispatch takes it from there. 3 clean runs: no asserts,
    images 3/4 always in their own taskset 0x18394800.
15. **Synthetic job-chain events flood Havok's queues (cellSpurs.c jc_signal_done):** the runtime posts a
    made-up completion event for every job-chain job into EVERY queue attached with
    cellSpursAttachLv2EventQueue (added for Tokyo Jungle). DeS attaches one queue per Havok SPU port (q3..q11 on
    ports 0,2..9, q12 on 10/11); its command-dispatcher chain (0x1065DE00, \~70 jobs/s) filled q5..q12 to their
    capacity of 50 during loading. When a Havok physics task then reported on port 4 (q6) it got EBUSY, the step
    never completed, the Havok PPU thread (tid 11) and the main thread (tid 1, cond 13) waited forever -- the
    "run-to-run stall" at ref pos 74-101. Timing-dependent: a slow (traced) run drained in time and got to 147.
    Fix: `SPURS_JC_EVENTS=0` turns the synthetic events off (DeS's chains send none); run_capture.ps1 sets it.
    3 clean runs: all reach ref pos 148/148 and show the system-data auto-save notice (autosave_notice.png).
    Diagnostics added: the watchdog now prints `in syscall N` per guest thread; SPU_EVT_LOG=1 logs every SPU
    user-event send + result; EVT_PUSHLOG_MAX raises EVT_PUSHLOG's 200-line cap. PS3_EVQSTAT=\<n> (existing)
    showing `pending=50` was the tell.
16. **Input + intro movie -> title screen:** pad input goes through the runtime's existing `PAD_SCRIPT`
    ("\<sec>:\<mask>,...", CROSS 0x4000, START 0x0008; latched, held \~40 polls). Cross at 30 s dismisses the
    auto-save notice; the logos follow (Atlus, SCE, Japan Studio, FromSoftware, Havok). The game then plays
    movie/ds_advertise.pam through cellSail, which ps3recomp only stubs: it reports Boot/OpenStream done but
    plays nothing, and the game never calls Start -- black screen for good (Start doesn't skip it). RPCS3's
    cellSail is unimplemented too. `PS3_NO_SAIL=1` (existing switch) fails cellSailPlayerInitialize2; the game
    retries once, gives up on the movie and goes to the title screen (title_screen.png, \~frame 1900 / 63 s).
    Start there opens NEW GAME / LOAD GAME (title_menu.png). The game's SAIL callback (func_00FD9120) forwards
    every event except Boot-completed to its movie thread via sys_event_port_send (func_00FDF768).
17. **NEW GAME -> Create Profile (cellOskDialog):** after NEW GAME the game says it cannot reach the Demon's
    Souls server (009), then "Start the game in Offline Mode" -- both just need Cross. Create Profile renders
    (character_creation.png). The name comes from the on-screen keyboard, whose stub refused LoadAsync without
    cellOskDialogInit (DeS never imports it) and sent no sysutil callbacks. Now LoadAsync self-initialises, answers
    with `OSK_TEXT` (honouring the field's limit) and posts LOADED/FINISHED (0x0502/0x0503), Unload posts UNLOADED
    (0x0504) to every sysutil slot. Down x4 + Cross on OK creates the profile; it is saved
    (gamedata/dev_hdd0/home/00000001/savedata/BLUS30443DEMONSS005 -- next NEW GAME shows a Profile List,
    profile_saved.png) and the tutorial level m08_00_00_00 starts loading (level_loading.png, "Old King Doran").
18. **Taskset running-set table full (spu_workload.c TS_TRACK):** the runtime tracked running tasks for 8
    tasksets and never released an entry. DeS creates a taskset per batch of Edge zlib work, so its particle
    taskset (0x18394800, created later) got none: ts_running() returned NULL and the exit-time scan that starts
    pending tasks never ran. The particle tasks create child tasks FROM THE SPU (SPU-side cellSpursCreateTask:
    image 3 claims an enabled bit at 0x7918/0x79EC, PUTs the TaskInfo, sets pending at 0x7C2C; image 4 likewise
    -> children elf 0x179CC00/0x17ACD00 = images 5/6). Never started, they held their ids; after \~60 frames all
    128 ids were taken and every later CreateTask failed. Now 64 entries, released on JoinTaskset and reset on
    CreateTaskset; images 3-6 run every frame and no id is ever exhausted.
    Debug added: TS_SLOT_DBG=\<taskset> (each id taken / exit + enabled bitset), LFQ_POPLOG=1 (every element
    cellSpursQueuePopBody returns), SPU_ATOM_FULL=1 also prints the whole line in SPU_ATOM_EAS traces, RETURNED
    lines name taskset/task, start-task lines show the TaskInfo args.
19. **SPURS queue = libsre's layout, not an LFQueue (cellSpurs.c):** the particle system's level-load flush
    (func_014C3958) waits on queue 0x181C5080 for SPU progress reports {stream, count}: object+0 / +0x70 hold
    the two streams' item counts and the flush waits until each progress word reaches count-1. The child task
    (image 5) does push -- but only once there is work (first time: the level load), and it saw the queue as
    FULL because our _cellSpursQueueInitialize wrote a CellSyncLFQueue (my fix 12) and depth (+0x0C) read 0.
    Disassembled the firmware's libsre (dev_flash/sys/external/libsre.sprx -> rpcs3 --decrypt ->
    tools/lift_prx.py relocation -> capstone PPC; script in the tools/dis_sre.py) and ported
    _cellSpursQueueInitialize (0x082BFB09) and cellSpursQueuePopBody (0x91066667, args queue, buffer, isPeek,
    isBlocking) exactly: +0 pop / +4 push index (0..2*depth-1, \~v = in progress), +8 size, +0xC depth, +0x10
    buffer, +0x18 SPU port (-1), +0x1C direction, +0x20..0x5F waiter bytes, +0x60 taskset, +0x68 spurs, +0x70
    lv2 queue. RPCS3 has no HLE for these (it runs libsre LLE). An empty blocking pop polls instead of using
    the lv2 queue Attach would create. Under spu_lockline_lock only raw accesses + ef_line_end: vm_write32
    takes that lock itself -- the first non-empty pop deadlocked the render thread on it.
    Result: 9407 pops in a 320 s run (first {1,5}); the tutorial loads (Mephistopheles card), the opening
    narration plays as subtitles over black, and gameplay starts with the HUD (in_game_hud.png).
    Debug added: SPU_DMATRACE_BYTES / _SKIP / _MAX / _AFTER_WATCH, SPU_DMAWATCH_EA=\<ea>[,\<ea>] (log a GET's
    data when it changes), QUEUE_DBG=1, LFQ_POPLOG=1 now logs SPURS-queue pops too.
20. **Black 3D world = exposure 0** (stopgap REMOVED -- real fix is 21): geometry, textures, lighting and the
    shadow map all work (per-draw dumps: LD_DRAW_DUMP + RSX_DRAW_CSV(_FROM) show the silhouettes being drawn
    in black over the clear colour). Every material shader ends in `saturate(colour * T.x / T.y)` (decoded
    the raw ucode: MUL c.xxxx then DIV c.yyyy -- the decompiler is right). T is FromSoft's GLOBAL shader
    parameter 0x87: each program in shader/ds_flver.shaderbnd carries a table of (param id, ucode offset)
    pairs in front of its ucode (0x87 -> +0x3B0/+0x3D0 for the main scene shader), and the engine keeps a
    float4 table of the globals (x4, one per command context) that its SPU command dispatcher (image 2)
    patches into programs with NV308A inline transfers when a value changes. 0x87 = (exposure, 2, 0, 1); the
    exposure is auto-exposure (ExposureReaderEntity / ShaderConstant_ToneMapEntity, TONE_MAP_BANK key 0.18)
    and here it is 0 and never changes -- the reader never produces a value. Ruled out: semaphore ordering
    (GCM_SEMA_ACQUIRE=1 changes nothing), ZPASS reports (only ZCULL stats 2/3 are read), SPU reads of the
    scene target, NV0039 copies (only inline transfers are used). Most likely it waits on a GPU result that
    the live-draw renderer never writes back to guest memory (no render-target write-back exists).
    STOPGAP: LD_EXPOSURE_STOPGAP=\<f> replaces x of any inline constant that is exactly (0,2,0,1);
    run_capture.ps1 sets 3.0 -> the tutorial corridor and the opening cutscene are visible
    (tutorial_visible.png, opening_cutscene.png; the cutscene looks over-bright). The stopgap is gone (fix 21).
    Tools/debug added: tools/dcx.py (DCX EDGE/DFLT decompressor), LD_FPCONST=\<pso>[,_FROM] (constants,
    ucode words, copies of the program, main+local scan), LD_MEMDUMP=\<dir>, GCM2D_WATCH=\<ea>,\<len>
    [+_EVERY] (inline writes + FIFO address), REPORT_HIST=1, 2D-engine logs now on stderr.
21. **Real auto-exposure (replaces the fix 20 stopgap):** the exposure is a GPU result read back by the CPU.
    Each frame the game reduces scene luminance through F_X32 (SURFACE_FORMAT colour 0xD) targets in local
    memory: 320x180 -> 64x64 log-lum (0x41CDF80) -> 16x16 averages (0x1377DC0, 0x1392440) -> exp2 average
    luminance (0x1392880) -> 16x16 ADAPTED EXPOSURE (0x13AB840: clamp(lum,0.08,0.2)+0.001, 0.18/that, eased
    toward from its own previous value -- the TONE_MAP_BANK row (0.1, 0.08, 0.2, 0.18) is in its constants).
    ExposureReaderEntity's read routine (0x22068, message 0x8041 via 0x22908) reads that float from
    0xC13AB840 into the tone-map constant object (+0x1A8 = x, +0x1AC = 2.0); the per-frame context builder
    (0xBD780 -> 0xB88F8) passes it to 0x6BD38, which stores (x, 2, x, 1) = global shader param 0x87 and
    marks it dirty. Three live-draw bugs broke the chain, all fixed in rsx_live_draw.c:
    a) every non-FP16 render target was RGBA8 -- F_X32 now gets R32_FLOAT, F_W32Z32Y32X32 R32G32B32A32
       (ld_surface_dxgi; the PSO key carries the RTV format as rt_fmt; LD_FP32_RT=0 = old behaviour).
    b) nothing reached guest memory -- small FP32 targets (<= LD_RT_WRITEBACK_MAX texels, default 4096) are
       copied to readback buffers before the present flush and stored big-endian at the guest pitch after
       it (one flip of latency, as on the console). LD_RT_WRITEBACK=0 = off, LD_RT_WRITEBACK_DBG=1 logs.
    c) each of these surfaces also gets an empty RGBA8 twin (same address and size, created from a
       transient surface state). Texture lookup took the first size match (the twin), and the adaptation
       pass's read of its OWN previous value bound the target's twin instead of the feedback copy -- the
       exposure stuck near 0.5 + (2.2-0.5)*0.059 = 0.6. Now: of the size matches the most recently drawn
       wins, and any twin of the current target is skipped so self-reads use surface_feedback_srv.
    Result: exposure ramps from 0 and settles at 2.22 in the dark corridor; the opening cutscene is no
    longer over-bright (auto_exposure.png). 26-29 fps. The RGBA8 twins themselves are still created
    (harmless now; the transient that creates them is not chased).
    How it was found: PPU_RWATCH on 0xC13AB840 (who reads it), PPU_WWATCH on the constant object, a
    temporary print in the lifted func_0006BD38, and decoding the adaptation program's ucode by hand.
    Tools/debug added: tools/dis_eboot.py (EBOOT disassembly with TOC/string annotations),
    LD_TEXBIND_WATCH=\<offset hex> (how a texture at that offset is bound), LD_FPCONST_SURF=\<offset hex>
    (the LD_FPCONST dump for draws into that surface), PPU_WVAL_MAX=\<n>.
22. **Whole frame blurred + fog missing = depth read as a colour texture:** the scene buffer (0x7A0000) is
    sharp, but a full-screen pass (shader cc2a6349..., colour mask 0x01000000 = alpha only) reads the depth
    buffer 0xB50000 as an A8R8G8B8 texture, rebuilds depth as dot(tex.wxy, c) -- the RSX D24S8 word read
    as bytes: A = depth bits 23-16, R = 15-8, G = 7-0, B = stencil -- reprojects with camera matrices and
    writes a blur amount into scene alpha; the DOF/motion-blur pass (4084c3a8...: lerp(scene, 640x360 blur,
    saturate(scene.a * c0.x)) into 0x4260000) then blends by it. The live zeta exists only on the host, so
    the colour read fell through to guest VRAM, alpha came out \~0.9 everywhere and the whole image was the
    640x360 blur. The tutorial's fog volumes (soft particles) read depth the same way and were invisible.
    Fix (rsx_live_draw.c, zdepth_argb): an A8R8G8B8 texture at the address of a zeta with host depth gets
    the R32F depth snapshot repacked into those bytes by a compute pass (once per depth write; RGBA8 host
    texture R = mid, G = low, B = 0, A = high byte). LD_DEPTH_AS_COLOR=0 = old behaviour.
    Result: sharp image and visible fog (sharp_tutorial.png, blur_before_after.png); 26-27 fps.
    Found with LD_DRAW_DUMP + new LD_DRAW_DUMP_FRAMES=\<n> (dump every draw of n consecutive frames): the
    post chain crosses the live-draw frame counter, so one frame never held the whole chain.
23. **Red Create Profile face = fragment source precision modifiers ignored:** the skin shader (ds_flver
    program at 0x388960; table maps its constants to globals 0x5C-0x67, 0x87, 0x8B, 0x9C) ends in a fog
    blend lerp(colour, P67.rgb, fog * P67.w) with the fog factor from the VS ((clip w - 50) * 0.02 from VS
    constant 103). For a character 1.4 units from the camera that factor is -0.97, and the menu's fog
    global 0x67 is (1,1,1,1), so the blend pushed the colour AWAY from white: G/B went to 0 and the skin
    turned dark red. On RSX the instruction reads the factor with src0_prec_mod = 4 (SRC1 bits 19-21:
    src0, 22-24 src1, 25-27 src2; 2 = clamp [-2,2], 3 = [-1,1], 4 = [0,1]) -> 0 -> no fog. Fix
    (rsx_fp_decompiler.c): emit those clamps on every non-branch source (RPCS3 ClampValue). Shader disk
    cache bumped to v3. Result: natural face and body (create_profile_fixed.png); gameplay unchanged or
    better -- the sky through the tutorial arch now shows clouds and the palace (tutorial_sky.png).
    Found with LD_PS_OUT=\<fp offset hex>:\<hlsl expr> (replace one program's colour output with an
    intermediate value), LD_HLSL_DUMP now also writes hlsl_fp\<loc>_\<off>.ps/.vs.txt, LD_FPCONST_VPC=\<n>,\<k>
    (VS constants), vertex attributes in the LD_FPCONST dump, LD_TEXBIND_WATCH prints guest texels.
    Reaching Create Profile needs a first-time start: move gamedata/.../savedata/BLUS30443DEMONSS005 aside
    (then it shows Brightness Setting first; PAD_SCRIPT ...,122:0x4000,140:0x4000 gets past it).
24. **Live input (keyboard + mouse, or an XInput pad):** the runtime already polled XInput (Xbox pads, port
    0..3) with a keyboard fallback on port 0 when no pad is present, but the fallback's layout (arrows,
    Z/X/A/S) had no camera stick. libs/input/cellPad.c adds PAD_KEYMAP=souls: WASD = left stick, mouse
    (recentred each poll while the window has focus; F1 toggles; PAD_MOUSE=0 never; PAD_MOUSE_SENS=\<f>,
    default 6) and IJKL = right stick, LMB R1, Shift R2, RMB L1, Ctrl L2, Space Circle, E Cross,
    F Triangle, R Square, Tab/MMB R3, C L3, arrows d-pad, Enter Start, Backspace Select. Test hook
    PAD_KEY_SCRIPT="\<sec>:\<key>:\<dur>,..." feeds the same mapping without the focus check: walking through
    the arch, camera turn, attack (stamina drops) and roll all reach the game (keyboard_test.png).
    Launcher: PLAY_DEMONS_SOULS.bat (project root) -- same env as run_capture.ps1, no PAD_SCRIPT, no
    timeout, logs to logs/last_run_*.txt; DES_NAME sets the name the OSK stub answers with.
25. **Invisible shield = S1 vertex attributes converted the D3D way:** the player's shield (a rigid
    mesh, 438 source vertices, same skinning VS as the body) stores all-zero bone indices and weights
    (attr7 UB256 = 0, attr1 S1 = 0 -- checked in the raw guest vertex bytes; no other copy exists).
    The VS normalises the weights by their sum (RCP of the sum, MUL), so with exact zeros every
    vertex collapsed to one point. The RSX converts S1 (signed normalised 16-bit) the legacy
    NV/OpenGL way, (2c+1)/65535, so a stored 0 is 1/65535: the four weights normalise to 0.25 each
    of bone 0 and the shield is rigidly attached. live-draw converted c/32767. Fix: one helper
    rsx_s1_to_float() (rsx_vertex_formats.h) used by every CPU-side S1 decode (rsx_vertex_compact.c,
    rsx_vertex_fetch.c, rsx_live_draw.c); PS3_S1_D3D=1 = old behaviour. Result: shield on the arm in
    Create Profile and gameplay (create_profile_shield.png, shield_fixed.png). Weapons/other rigid
    attachments with the same layout are fixed by the same change.
    Found by diffing each draw of the Create Profile body render (draws that change 0 pixels) and new
    debug: LD_VTXDUMP_VERTS=\<n source verts>[,\<c0>,\<count>] (decoded attrs, raw vertex bytes, every
    other copy of vertex 0 in memory, VS constants; needs RSX_DRAW_CSV since it runs in the CSV
    writer), LD_VTXDUMP_SURF=\<offset hex> (vertex counts of the draws into a surface),
    LD_FPCONST_TEX0 / LD_FPCONST_VERTS (only reached when a PSO is built -- get_pso caches).
26. **Audio (superseded -- fixed in 29), two real fixes found on the way:**
    a) cellAudioSetNotifyEventQueue got key 0: MultiStream's mixer thread (higher priority) creates
       the event queue (key 0x8000CAFE02460300) and its creator reads the key before it is written --
       the race the runtime documents in sys_ppu_thread.c. PS3_PRIO_START=1 fixes it (the key
       arrives; the mixer thread then wakes \~187x/s, once per audio block). NOT yet in the launcher.
    b) cellAudioSetPortLevel (NID 0x56DFE179, float level in f1) was unimplemented -> added
       (cellAudio.c audio_register_ctx, registered in ppu_sysprx.cpp).
    With both, MultiStream (SPURS task image 12, "Skipping DSP..." strings) runs every block and
    writes 0x2000-byte blocks to port 0 (0x58000000), but every byte is zero: its stream state
    (16 words of 0xFFFFFFFF = free slots at 0x17B96900; the 0xC40 stream tables are zero) shows that
    no stream is ever opened. The ATRAC decoder (flashATRAC.pic, real dev_flash) loads and runs once;
    the old BGM boot stall is gone (ATRAC on reaches gameplay). The game's sound engine is FromSoft
    MagicOrchestra (MOPS3SoundManager; magicorchestra2.mgs / rpcsetting.rpc / demonsmixer.momd load
    fine) on MultiStream; the break is in that PPU-side code (no symbols). synth2.elf (SPU thread
    image 11) fetches its args once and then spins (100% of a core). Next: find the MagicOrchestra
    play path (MOMainThread / MOStreamingThread are busy) and why it never calls MultiStream's
    stream open. Without dev_flash the game falls back to cellAtrac (PPU), which needs streaming
    (GetStreamDataInfo/AddStreamData, NIDs 0x06DDB53E 0x2BFFF084 0x46CFC013 0x99EFE171 0xBE07F05E
    imported but unnamed here).
    Debug added: AUDIO_MUTE=1 (silence to the device, mix/AUDIO_WAV unchanged), AUDIO_PEAK ring line
    now per port with block peak + level, SPU_DMATRACE_BYTES also shows PUT data (non-zero count).
27. **Frame rate: optimised build (steady 31 fps), 60 not reached yet -- what limits it:**
    - The port was built DEBUG: build.bat's CMake defaulted to CMAKE_BUILD_TYPE=Debug, so the lifted
      PPU code and the runtime compiled /Od /RTC1. build_opt.bat builds port\build_opt with
      CMAKE_BUILD_TYPE=Fast (a type CMake has no presets for), so the project's own -O1 applies to the
      lifted units, the runtime keeps -O2, plus /Zi for C files (PDB for profiling). Debug 26-27 fps with
      drops -> optimised 31.2 fps steady; the PPU threads go from 20-30% of a core to \~0.
      PLAY_DEMONS_SOULS.bat and run_capture.ps1 now use build_opt (fall back to build).
    - Pacing: SetFlipMode(2 = HSYNC); vblank handler func_009F7018 counts vblanks (0x1B50434) and posts
      a semaphore once count >= target (0x1B50E34); func_00A16360 sets target = count + obj[0xB]
      (obj = HighGraphics' frame object + 0x718). obj[0xB] is 1 the whole time, so the game asks for
      60 fps; DES_FRAME_INTERVAL=\<n> overrides it (port patch in lifted ppu_recomp_060.cpp; logs each
      change as [des] frame interval -- keep it in patches/recompiled-port-patches.diff after a re-lift).
    - Why 31 and not 62: PS3_FTRACE timeline (tools/ftrace_report.py) shows a serial chain per frame:
      HighGraphics submits for \~3 ms, the FIFO then stays empty until \~11 ms (command generation
      upstream -- SPU dispatcher image 2, spu_0001_at_0176C200, busy 100%, a third of it in
      spu_wrch/mfc_for channel+DMA emulation), the RSX drain takes \~11-12 ms (renderer CPU: per-draw
      CPU vertex conversion \~6 ms -- rsx_vertex_decode_element/remap/fetch -- texture_content_hash
      \~1.8 ms), GPU fence wait \~3.6 ms/frame, one flush per frame. \~24 ms > 16.7 ms, so each frame
      lands on the second vblank. With PS3_VBLANK_MS=8 (125 Hz) it runs at \~39 fps, i.e. the host-
      bound rate is \~40 fps (and game speed would scale with the vblank rate -- not for play).
    - Tried, no effect on the cap: LD_PRESENT_INTERVAL=0 (Present without vsync wait),
      GCM_HSYNC_IMMEDIATE (now default: HSYNC flips complete when the drain reaches them -- correct
      for mode 2/3, kept), GCM_PUMP_THREAD=1 (handlers on a dedicated delivery thread; off by default),
      SPU_MFC_LOOKUP_CACHE=1.
    - Next for 60: GPU-side vertex conversion (upload raw vertex buffers, decode via the input
      layout/VS) or a vertex-conversion cache; overlap the drain with command generation; make the SPU
      channel/MFC fast path lock-free. Also two SPU threads spin at 100% (synth2, image 2 polling).
    - Debug/tools added: LD_FLUSH_STATS=1 (flushes/frame by reason + fence wait ms/frame),
      LD_PRESENT_INTERVAL, PS3_VBLANK_MS (boot_main ticker), scratchpad thread_cpu.py (per-thread CPU
      with names) and rip_sample.py (IP sampling of one thread, offline symbolisation with the PDB).
28. **60 fps (locked, game speed correct) -- PLAY_DEMONS_SOULS.bat default; DES_FPS=30 for the original:**
    - Why the game was 30 even with interval 1: HighGraphics' frame loop (func_00A164B8 <- 0x00ACA488) waits
      on the vblank semaphore until the previous frame's flip has executed, then for the next vblank, so a
      frame is always >= 2 vblanks -- the PS3 original is a 30 fps game. Its game logic is a FIXED step:
      the main loop func_0001B8D0 passes the float at 0x018C8DB4 (1/30 s) to every subsystem as dt.
      Unlocking alone would run everything at double speed. Same recipe as RPCS3's "60 FPS" patch
      (Whatcookie; RPCS3 wiki, disc v1.00 BLUS30443 writes bef32 0x018c8db4 = 0.01666667, used with
      Vblank 120 + Clocks scale 200):
        DES_60FPS=1         port patch in lifted ppu_recomp_060.cpp (func_00A16360): step 1/30 -> 1/60
        PS3_VBLANK_HZ=120   2 vblanks per frame = 16.7 ms
        PS3_CLOCK_SCALE=200 new runtime knob (sys_timer.c ps3_clock_scale): timebase, system time and
                            current time run at 2x; sleeps/timeouts stay real. Keeps the game's own
                            frame skip (measured in guest time) seeing its native frame length.
      DES_STEP_STATS=1 (port debug in ppu_recomp_011.cpp, func_0001B8D0) prints steps/s and game seconds
      per real second: 60.0 steps/s x 1/60 = 1.000 at 60 fps, 30.0 x 1/30 = 1.000 at 30 fps.
    - Host work that had to fit in 16.7 ms (all measured with PS3_FTRACE, frames timed flip to flip):
      * Vblank ticker (boot_main.cpp) used GetTickCount64 = 15.6 ms granularity: vblanks landed 10-18 ms
        apart. Now QPC-based with a fractional rate (PS3_VBLANK_HZ, default 60; PS3_VBLANK_MS still
        works). 30 fps mode went from 31.2 ragged to exactly 30.0.
      * Converted-vertex cache (rsx_live_draw.c, LD_VCACHE=0 = off, LD_VCACHE_STATS=1 = hit rates):
        a draw's key = attribute registers, bases, batches, primitive, restart rule and the index bytes;
        a hit re-hashes the guest vertex ranges it was converted from and uploads the stored vertices +
        topology indices. \~70% of draws hit, \~18 MB cached. Misses use rsx_vertex_fetch_many
        (attribute-major loops) instead of one vertex at a time. Drain 12-13 ms -> \~5 ms.
      * Mid-frame kicks (LD_KICK_DRAWS=\<n>, default 64, 0 = off): every flush was synchronous and the
        only one per frame was at present, so the GPU started the frame after the CPU had recorded all
        of it and the RSX thread waited \~4 ms. Kicks submit every 64 draws without waiting (own
        allocator pool, nothing reused before the next waited flush). Fence wait 4.0 -> 1.0 ms/frame.
      * SPU command generation ("spu job" thread, image 2 at 0x176C200): the MFC engine lookup cache
        is now on by default (SPU_MFC_LOOKUP_CACHE=0 = off; the locked walk over every context's
        engine was 14% + SRW traffic 14%), spu_taskset_is_down scans only up to the highest used slot
        (shut-down tasksets stay marked, so every SPU atomic scanned 64 volatile slots). The FIFO now
        fills \~5 ms after HighGraphics' flip instead of \~8-11 ms.
    - Result (tutorial, scripted run, 3 s PS3_FTRACE window): 179/179 frames exactly 2 vblanks (16.7 ms),
      [fps] 60.0-60.4; per frame the RSX drain ends \~11 ms after the flip, \~5.5 ms of slack.
      Before: 31.3 fps with the drain ending \~24 ms in.
      Walk test (PAD_KEY_SCRIPT 3 s of W at 188 s): the knight ends at the same spot through the arch
      in both modes (walk_30_vs_60.png, left 60 / right 30) -- movement and physics at the right speed.
    - Still open: "spu job" and synth2 each spin a full core; MOStreamingThread \~47% (audio, fix 26).
      The frame skip only covers big hitches -- below 60 the game runs slightly slow (57 fps = 95%).
    - PAD_NO_XINPUT=1 (cellPad.c): ignore Xbox pads. With a controller plugged in the keyboard layout
      (and PAD_KEY_SCRIPT) is never polled, and a test window would read the real pad; runs.sh sets it.
    - Debug added: SEM_TRACE=\<id|-1> + SEM_TRACE_AT=\<s> (sys_semaphore.c: waits/posts with three guest
      return addresses), scratchpad bench.sh (scripted tutorial run + fps + timeline), prof.sh
      (thread CPU + IP samples of one thread at 205 s), fscan.py (float loads by value).
29. **Sound and music WORK -- SPU threads could not receive events:**
    - The real audio path (fix 26 had it wrong): port 1 (8 ch, 8 blocks, 0x58200000) belongs to Sony's
      libmixer (cellSurMixer, statically linked: threads _cellsurMixerMain / _sys_MixerChStripMain /
      _sys_mixerSurBusReq, code \~0x1546000), fed by libsynth2 = synth2.elf, an lv2 SPU thread (image 11,
      tid 0x2000). Port 0 (32 blocks) is opened by MagicOrchestra itself and stays silent here (it may be
      MultiStream's for streamed ATRAC; nothing audible needs it so far).
    - Break: synth2 takes every command with sys_spu_thread_receive_event (SPU `stop 0x110`: spuq number in
      the out-mailbox, lv2 answers {CELL_OK, data1, data2, data3} in the in-mailbox). The runtime had no
      such call for lifted SPU threads (only a global "pending event" hack for another title's sim SPUs),
      and sys_spu_thread_bind_queue / unbind_queue (syscalls 193/194) were stubs. synth2 spun at 100% of a
      core on the failing receive, MagicOrchestra never got its voices running and never opened the
      streamed music bank (ds_bgm_other.mowb -- RPCS3 opens it at boot position 28).
    - Fix (runtime): bind/unbind_queue record (spuq -> queue) per SPU thread (lv2_register.c);
      spu_stop() services stop 0x110 / 0x111 (tryreceive) for lv2 SPU threads (spu_group_id != 0) via
      lv2_spu_receive_event: waits up to 200 ms for the binding (the SPU can get there first), pops the
      queue with sys_event_queue_pop_spu (sys_event.c, 20 ms slices, leaves on a stop request), replies
      like RPCS3. SPU_RECV_LOG=1 logs each receive. synth2 now gets one event per audio block (\~187/s,
      data1 = a command block at 0x0FF60100) from libmixer via port 12 -> queue 14.
    - Also needed: PS3_PRIO_START=1 (threads start in PS3 priority order; without it the audio notify
      queue race of fix 26a leaves everything silent). Now in PLAY_DEMONS_SOULS.bat, run_capture.ps1
      and runs.sh. The firmware ATRAC decoder (PS3_DEV_FLASH=real dev_flash) makes no difference so far;
      the launcher keeps no_flash.
    - Verified from the recorded mix (AUDIO_WAV, raw float32 stereo 48 kHz): menu/UI sounds (mono), the
      character-creation theme in stereo whose spectral peaks are C2/C3/G3/Bb3/C4/Eb4/G4 at exact A440
      pitch (so correct speed), tutorial ambience and attack/roll sounds; lag-1 autocorrelation
      0.95-0.996 (real audio, not garbage) -- but every other block was silent, see fix 30. Same in 60 fps mode (pitch unaffected by PS3_CLOCK_SCALE: the
      audio thread is paced by real time). menu_music.wav / tutorial_audio.wav are clips of that run.
    - Debug added: SPU_LISTTRACE=\<image> (spu_dma.h: each MFC list element), AUDIO_PEAK shows both ports.
      Method that found it: function-entry counts of the MagicOrchestra code (temporary PPU_MM_SNAP
      override, scratchpad fncount.py), MO init traced call by call (instr077.py), then IP sampling of
      the spinning synth2 thread -> its lifted loop is the stop 0x110 receive.
30. **Choppy audio FIXED -- cellAudio mixed in bursts:**
    - Symptom (user, 60 fps mode): sound "super choppy". Fix 29's check (pitch, autocorrelation) missed it:
      the recorded mix alternates sound / silence in 5.3 ms blocks, 8 of every 15 blocks sounding
      (scratchpad gaps.py: all-zero 256-sample blocks between sounding ones, \~150 a second).
    - Cause: libmixer's _cellsurMixerMain (0x015480F0, readable copy lua_bindings_015480F0.cpp) waits on the
      cellAudio notify queue (q16, capacity 2), reads port 1's read index and writes its block AT that index,
      so each block must be mixed within one 5.33 ms period after its event. The runtime's mix thread was
      paced by WASAPI room: the shared-mode engine wakes it every 10 ms, so it mixed 1-2 blocks back to back
      and pushed their events microseconds apart. PS3_FTRACE showed the mixer waking every 10.0 ms (100/s)
      with \~1 ms of work: the second block of each burst was read before anything wrote it.
    - Fix (libs/audio/cellAudio.c): blocks mixed on an even QPC clock (5.333 ms, Sleep(1) under
      timeBeginPeriod(1) then SwitchToThread to the mark), device buffer pre-filled half with silence and
      kept between 1/4 and 3/4 full by stretching/shrinking the period 1/16; > 50 ms behind = restart the
      schedule instead of a burst. AUDIO_DEVICE_PACED=1 = old loop.
    - Result (sandbox, 60 fps mode, 139 s title -> character creation): mixer wakes 187.5/s spaced 5.3 ms,
      1 dropout in 139 s (was \~150/s), AUDIO_RATE 0 underruns / 0 dropped. Clip: audio_fixed.wav.
31. **Black screen / garbage / stretched triangles after quit-to-title + reload FIXED -- stale RT write-back:**
    - User: after Save & Quit (Start, L2, Cross, Up, Cross) and loading again in the same process the intro
      was pixelated, fog blocky, HUD tilted; earlier a "vertex explosion" after the archstone warp. Sandbox
      repro (PAD_SCRIPT load -> quit -> reload, user save copied into testenv savedata): after the second
      loading screen every frame is exactly 0, HUD included, though the scene target 0x7A0000 is complete.
    - Chain: the final copy (draw into display buffer 0x3D0000, pso 1bbada28a104aa23) draws a full-screen quad
      at RSX local 0xD0; its vertex 0 w read -11.809 instead of 1 (LD_FPCONST dump, now with attr loc/off).
      PPU_WWATCH=C00000D0 (now prints r3/r4/r27-r31; PPU_WWATCH_STACK=1 = stack on every hit): the writer is
      the game's own DLRegularHeap free (func_00AC8CC8) on heap 0x1AD6370 = the local-memory heap (base
      0xC0000000, 0xF800000 bytes, bucket heads at 0xC0000000..0xB8, first block 0xC00000C0 = that quad).
      Its free lists held luminance floats as links (-11.8 = 0xC13CED98 looks like a local pointer).
    - Cause: fix 21's render-target write-back stored EVERY small FP32 surface in the surface cache to guest
      memory at every present. After quit the game frees the luminance targets and its heap reuses them for
      block headers; the renderer kept writing the old session's surfaces over them. LD_RT_WRITEBACK=0 run:
      no heap write into the quad after reload.
    - Fix (rsx_live_draw.c ld_rt_writeback_record): only surfaces written (draw/clear/copy, swin_wgen)
      since their last write-back are stored -- the GPU only writes memory it renders to.
    - Result: quit -> reload in the sandbox plays the intro and the corridor with HUD; brightness as before
      (frame means 16.7 fresh / 15.0-16.6 after reload); only the boot writes touch the quad.
32. **Closing the window now ends the game; F12 frame capture; Boletaria fps findings:**
    - Exit: a closed window left the process "Not Responding" on \~4 cores (twice in user sessions). With
      RSX_LIVE_DRAW=1 the window belongs to rsx_null_backend.c (not the D3D12 backend). Both window
      procedures now call rsx_window_closing(): 3 s after WM_CLOSE the process flushes (on a side thread,
      at most 1 s -- fflush(NULL) can block on a stream another thread holds) and TerminateProcess-es.
      Sandbox test: WM_CLOSE to the TEST window -> gone at t+3 s, "[exit] window closed" logged.
    - LD_F12_CAPTURE=\<dir> (now set in PLAY_DEMONS_SOULS.bat -> DemonsSouls\captures): F12 with the game
      window in front records the next present interval: every draw's target before the draw
      (draw_f\<frame>_i\<idx>_\<surf>.ppm) and draws.csv, in \<dir>\f\<frame>. LD_CAPTURE_AT=\<frame> = the same
      without a key. For glitches that cannot be scripted (the Nexus / cutscene white-and-green shapes).
    - Boletaria (user: fps tanks): sandbox load of the user's character at the m02 archstone = \~30 fps.
      Thread CPU: spu job 103%, HighGraphics 77%, synth2 62%, MOStreamingThread 48%, live-draw thread 45%.
      HighGraphics works \~15 ms then usleep-polls \~25 ms per frame; RSX drains come in bursts with gaps
      (waiting for FIFO data). vcache \~24% misses (\~143 conversions/frame); texture_content_hash 11% of the
      live-draw thread. spu job samples: spu_wrch 16%, lockline 10%, MFC \~10% -- channel/DMA emulation.
      Not fixed yet.
    - Gotchas: a sandbox run still alive locks port\build_opt\DemonsSoulsRecomp.exe, so the link fails and
      the old binary gets retested -- wait for the test process to end before rebuilding. Git Bash heredocs
      here halve backslashes: write patch scripts with the Write tool, not `python - <<EOF`.
33. **Boletarian Palace: slow motion fixed (adaptive step), SPU lock contention cut; still \~32-40 fps:**
    - User: "fps tanked" in Boletaria. Sandbox (user's save, profile 3) at the m02 archstone: \~31 fps and,
      worse, DES_STEP_STATS = 39.5 steps/s x 1/60 = 0.66 game seconds per real second -- slow motion.
    - Adaptive step (port patch, ppu_recomp_011.cpp func_0001B8D0, on with DES_60FPS; DES_ADAPTIVE_STEP=0 =
      off): the step float at 0x018C8DB4 = the mean real time of the last 24 steps, clamped to 1/60..1/30,
      smoothed 1/4 per step. Result: Boletaria 39.4 steps/s, step 0.0254, game time 1.000; tutorial still
      60.0 steps/s, step 1/60, 1.000. Walk test (3 s of W at 160 s, adaptive 60 vs DES_FPS=30): same spot.
    - Lock-line lock: SPU_JOB_STATS=1 (spu_workload.c; per-image async task counts/time + lock stats every 5 s)
      showed 7.2 M acquisitions/s, 690 k/s contended, 726 ms/s spent waiting; SPU_LOCK_SITES=\<file> (callers by
      return address, rip_sample.py format) put 98% on SPU_WrEventAck -- SPURS kernels/dispatchers ack events
      in their poll loops. event_status updates are interlocked OR/AND already, so the lock there protected
      nothing: removed (SPU_EVENTACK_LOCK=1 = old). Now 1.7 M/s, 29 ms/s waiting; img7 tasks \~30% cheaper.
      fps barely moved (30 -> 32), so contention was real but not the limit.
    - Where a Boletaria frame goes (PS3_FTRACE, now with a busy span per async SPU task, who = 64 + image;
      scratchpad chain.py draws HG / per-image SPU rows / RSX): per HighGraphics cycle \~50 ms =
      \~13 ms cond_wait while the SPU animation tasks run (img10 = Havok LtSpuAnim, img5 \~7 ms single task,
      img3/4/6), \~13 ms HighGraphics own work, \~24 ms waiting at 0x00ACB0A0 for SpursTaskCommandDispatcher's
      reply (polls 0x1B50FD0, written by SPU DMA) while it builds the command stream and the live-draw thread
      drains it in bursts (that thread idles \~1/3 of the time waiting for commands). Tutorial: the same reply
      comes in 0.03 ms. 60 fps here needs all three stages \~3x faster -- a project, not a fix.
    - Ruled out: SPU_DMA_REPEAT_BACKOFF_MS (no change), thread spawning per SPU task (\~20/frame, \~2 ms),
      LBP_SPU_SERIAL (off), runtime -O level (already -O2 + SSE4.1; lifted PPU is -O1).
34. **Boletarian Palace \~40 -> \~56 steps/s (presents \~60): lifted SPU code was built without SSE4.1:**
    - Frame chain, measured: HighGraphics pushes \~37k commands per frame to SpursTaskCommandDispatcher
      (img2), \~780k/s. SPU_MFC_STATS=1 / SPU_MFC_PCS=2 (spu_channels.c): per command one GETLLAR (LS
      0x4618) + PUTLLC + 128-byte GET (0x4694) and one small PUT (0xC408, 45 B avg); 5.5 M GETLLAR/s more
      are its idle loop (0x5120). At \~0.8 us a command the dispatcher fell \~17 ms behind HighGraphics' 13 ms
      of pushing -- the "reply wait" at 0xACB0A0. Timeline tools: scratchpad chain2.py (every PPU thread +
      SPU tasks + dispatcher idle + RSX), qphase.py (drain coverage inside the reply waits),
      stack_sample.py (samples charged to the lifted function on the stack), SPU_IDLE_STATS=1,
      GCM_STREAM_STATS=1, LD_FLUSH_STATS=1.
    - THE fix: port/project/CMakeLists.txt gave the lifted SPU sources "-O2" only; the runtime library has
      -msse4.1, these did not, so spu_helpers.h compiled every SSE helper to its fallback -- spu_shufb as a
      byte loop called out of line 1,558 times in the dispatcher alone. Now "-O2;/GS-;-msse4.1" (and
      spu_shufb always_inline). Dispatcher idle 38% -> 50%, SPU anim tasks \~7 ms -> \~4.5 ms, Boletaria
      42 -> 56 steps/s, game time 1.00; tutorial 60.0. Audio (synth2 is SPU) checked: 0 dropouts in 195 s.
    - Smaller, kept: channel fast path for lifted code (spu_helpers.h, SPU_NO_CHANNEL_FAST=1 = off:
      MFC_LSA/EAH/EAL/Size/TagID/WrTagMask writes and RdTagStat/RdAtomicStat reads inline; mfc_for 8% ->
      0.7%); 4-lane texture_content_hash (renderer 481 -> 380 ms/s draining); GCM streaming (cellGcmSys.c,
      GCM_STREAM=0 = off): `get` published every 256 words, a pass picks up a `put` that moved while it ran
      (<= GCM_STREAM_MS, 4), an SPU DMA of `put` kicks the present thread. The last did not move fps on its
      own (the dispatcher was the limit) but removes the walker's 4 ms naps.
    - Left: HighGraphics' own \~14 ms CPU per frame (lifted PPU, -O1, no SSE4.1 -- the PPU headers have no
      SSE-conditional code, so the flag alone would not help much); per-op cost of emulated atomics/DMA
      (\~45% of the dispatcher: debug-switch checks in mfc_do_transfer / spu_mfc_atomic, lockline, coherency).
35. **Nexus / cutscene "lighting bug" (huge white, salmon, green, grey rectangles) FIXED:**
    - Repro (sandbox): with a profile already on the system, NEW GAME -> profile slots full -> OK -> overwrite
      slot 4 -> create -> "Would you like to play the journey to the Nexus?" NO -> the Nexus intro cutscene.
      Without any save the question is never asked (straight to the tutorial). LD_CAPTURE_AT now takes a
      list of frames (rsx_live_draw.c), since captures slow the run and the glitch frame drifts.
    - scratchpad drawdiff.py on the capture: the shapes are single blended quads drawn after the scene,
      each sampling a 64x64 texture of format 0x9E = D8R8G8B8 (local 0x24BA380 / 0x24BE400 / 0x24C2480) --
      the lens-flare / glare sprites. The live renderer had no case for D8R8G8B8, so the span was 0, the
      decode failed and the white fallback was bound: each flare became a solid quad in its vertex colour.
      Fix: ld_tex_base_fmt() decodes it as A8R8G8B8 (same layout; the D3D12/Vulkan backends already map
      both to B8G8R8A8). The cutscene now shows proper flares (rings, discs, starburst) and the in-game
      Nexus is no longer washed grey. The Boletaria intro uses the same sprites (not re-checked).
36. **Boletarian Palace \~56 -> \~58 steps/s (57-60, real speed): AVX2 SPU floats, present-first frames:**
    - -mavx2 for the lifted SPU sources (port/project/CMakeLists.txt; patches/port-project-CMakeLists.txt):
      spu_helpers.h's vector paths for the SPU float ops, estimates and conversions are under __AVX2__,
      so every lane went through the exact scalar emulation. No -mfma. Image 5 (FFX cluster draw) tasks
      207 -> 147 ms/s, longest 6.2 -> 4.2 ms. PS3_REQUIRE_AVX2=1 (now in the PLAY bat) makes
      boot_main.cpp stop with a message box on a CPU without AVX2 (the user's 7950X3D has it).
    - Present-first (rsx_live_draw.c, LD_PIPELINE=1, the default): the present flush submits, Present()
      hands the frame to the swap chain, THEN the walker waits for the GPU and stores the write-back. The
      GPU is still idle at every frame start. The allocator / upload arena / retired list are double-
      buffered for it (ld_pipe_present). LD_PIPELINE=0 = the old order.
    - LD_PIPELINE=2 = full pipelining (next frame recorded while the GPU finishes this one, write-back
      copies taken early -- ld_kick_after_draw when drawing moves off a small FP32 target -- and kicked,
      so a present waits only for those). Steady 60.0 in Boletaria, BUT the tutorial's exposure got stuck
      at a flat black / grey / olive screen in about one run in two (race not found; the D3D12 debug
      layer reports nothing once the kick runs after the sampled surfaces' transitions back, and its
      slower timing hides the bug). Bisect results: synchronous GPU + deferred write-back = fine; async
      GPU = broken even with the write-back disabled or committed early. Experimental only.
    - Found on the way: ld_kick_after_draw ran before a draw's sampled surfaces went back to
      RENDER_TARGET (now after); 2.16 M PPU stores/s go through the lock-line path, 1.9 M of them to the
      dispatcher queue's control line 0x01B51080 with only 0.07 SPUs actually holding it (SPU_COH_STATS=1,
      spu_coherency.c) -- about a third of HighGraphics' busy time; making those stores lock-free needs a
      PUTLLC that commits only its changed words (not done). The lock-acquire counter is now only kept
      under SPU_JOB_STATS; idle SPU event polls pause 16x (SPU_IDLE_PAUSE) -- neither moved fps.
    - Tried, no gain: -O2 for HighGraphics' 11 hottest lifted PPU units (DS_PPU_O2_UNITS, kept, harmless);
      LD_KICK_DRAWS=16 (worse GPU tail).
    - Tools: scratchpad all_sample.py (every thread; misses per-task SPU threads), capalign.py (two
      captures aligned by draw signature), blackframes.py; LD_PRESENT_DBG=1 (scanned-out surface),
      LD_CAPTURE_AT=\<f1,f2,...>. Verified: tutorial x3, Boletaria standing + walking + a fight, save &
      quit -> reload, the Nexus cutscene.
37. **Boletarian Palace judder ("60 fps but not smooth") -- present pacing:**
    - Measured with DES_STEP_LOG=\<file> (port debug in ppu_recomp_011.cpp func_0001B8D0: "\<us> \<step>"
      per game step) + LD_PRESENT_LOG=\<file> (rsx_live_draw.c: "\<us> \<frame>" per Present), both on the
      ps3_qpc_us clock, 60 s windows from *_FROM seconds; scratchpad jitter.py. Boletaria: 64.5
      presents/s, present-interval sd 8.4 ms, 12% of presents under 4 ms apart then 25-40 ms gaps --
      when the game falls behind, HighGraphics renders two frames back to back and the walker reaches
      both flips together: 30 fps with doubled motion, though the counter says \~60.
    - LD_PRESENT_PACE=\<fraction> (rsx_live_draw.c, before Present; set to 0.85 in the PLAY bat; off by
      default in the runtime): a present arriving sooner than fraction x the running average interval
      waits until then (<= 20 ms; stalls over 50 ms do not enter the average). Boletaria: present sd
      8.4 -> 3.3 ms, no sub-4 ms presents, 59.1-59.8 steps/s; tutorial sd 1.7 ms at 59.8. 0.93 was too
      tight (sd 2.5 but 47-57 steps/s -- the walker waits while the FIFO backs up).
    - Not it: DES_FRAME_INTERVAL=2 (flips capped at 60 on the 120 Hz vblank) -- worse, 54 steps/s.
    - The user's monitor runs at \~100 Hz (3440x1440): 60 fps cannot be even there without VRR (frames
      alternate 1 and 2 refreshes). G-SYNC for windowed mode, or 60 / 120 Hz, fixes that part.
38. **Lens flares "way too bright" -- real ZPASS occlusion counts:**
    - The flare code (LensFlareDrawEntity, readable copy; reads the count through cellGcmGetReport)
      draws an invisible 24x24 probe quad 300 units out along the light between ZPASS
      CLEAR_REPORT_VALUE (0x17C8) and GET_REPORT type 1 (0x1800), with SET_ZPASS_PIXEL_COUNT_ENABLE
      (0x17CC) on, and sets visibility = count / (w x h) (floats at +0x50/+0x54). The GCM walker
      answered every ZPASS report with 0xFFFF: \~114x full strength, never occluded (the orb trails and
      white blow-outs in the Nexus intro, the burst through solid rock at the Stonefang archstone).
    - rsx_live_draw.c ld_occ_*: per-draw D3D12 occlusion queries while 0x17CC is set, summed from the
      last clear, ResolveQueryData before every Close (present flush and mid-frame kicks), stored once
      that submit's fence passes (cellGcmSys.c gcm_report_store_value; g_gcm_zpass_by_host makes the
      walker leave type-1 values alone). One frame late at most -- the game checks its own label and
      reads the previous value meanwhile. LD_OCCLUSION=0 = old 0xFFFF; LD_OCC_DBG=1 logs reports;
      LD_CAPTURE_ON_ZPASS=\<n> captures the frame after the n-th report.
    - Verified by reading back the depth plane at the probe (debug code since removed): in Stonefang
      and the Nexus intro the probe always sits behind real geometry (stored depth 0.97-0.998 vs the
      probe's 0.9997), sky pixels hold depth above the probe, so 0 there is the right answer. No spot
      with the sun in open sky found yet to see a flare drawn at its proper strength.
    - Gotcha: NV4097 0x1D84 is ZCULL_EN, 0x1D7C AA control, 0x1D8C ZSTENCIL_CLEAR_VALUE -- the ZPASS
      enable is 0x17CC.
39. **Frame rate across the five worlds (60 fps mode, LD_PRESENT_PACE=0.85, sandbox):**
    - DES_WARP_AT=\<sec>:\<area>,\<block>,\<point> (port debug in ppu_recomp_011.cpp func_0001B8D0): sets the
      stage manager's next map / spawn point / request byte the way the event scripts'
      proxy:WarpNextStage does (lua_WarpNextStage 0x451430). World starts (SCRIPT/m01_00_00_00.lua):
      2,0,999 Boletaria 1-1; 3,1,999 Shrine of Storms; 4,0,999 Tower of Latria; 5,0,999 Valley of
      Defilement; 6,0,999 Stonefang Tunnel; 998/997/996 = later blocks. Scratchpad area.sh.
    - steps/s and present-interval sd over 60 s: Latria 57.7-59.7 (sd 1.2 ms without the frame dump),
      Valley 59.3-59.9 (1.7), Stonefang 59.8-60.0 (1.1), Shrine 56.2-59.2 (1.3); Boletaria 59.1-59.8 (fix 37).
    - Remaining unevenness is the game: a step runs 25-40 ms about once a second in Latria/Shrine, the
      next frame repeats (the graphics thread presents with no new step). The render thread is not it:
      Present averages 0.25 ms, the GPU wait 0.5 ms (LD_PRESENT_LOG now logs pace / Present / GPU wait).
    - First visit to an area compiles 12-18 new pixel shaders (scratch\rsx_shader_cache_v3), 0.1-0.25 s
      hitches when they first come into view; none on later visits. LD_FRAME_DUMP adds a \~37 ms hitch
      per dump -- keep it off when measuring pacing.
    - Seen here, fixed in 40: coloured static over the whole screen after dying in Shrine of Storms.
40. **Coloured static after dying / black world = live-draw surface table full:**
    - Shrine of Storms, after a death: the whole scene under coloured 8x8-pixel static, the HUD clean;
      one run also had the world black with only the character drawn. Not soul form itself (the test
      character was already in soul form before it died and looked fine).
    - rsx_live_draw.c kept 64 colour surfaces (MAX_SURFACES) and never freed one. The game moves its
      post-processing chain to new local-memory addresses after map loads (Nexus -> Shrine, the reload
      after a death), so the table filled with dead entries and every new target was dropped
      ("[surfsz] surface table full (64); dropping ...", draws logged drop_surface). Dropped: the two
      160x90 bloom targets -> the final composite (0x7A0000, reads the bloom as t1) sampled raw guest
      memory nothing had rendered = the static; in another run the 16x16 exposure targets too -> the
      tone map used garbage, the world came out black.
    - Fix: surface_t.used_frame (set when bound as a target in current_surface and when sampled);
      when the table is full surface_get recreates the slot unused longest, if idle for
      LD_SURF_EVICT_FRAMES (default 120; 0 = old drop behaviour), never the last presented / drawn
      target or one with a write-back pending. Logged as "[surfsz] surface table full; slot N (...,
      idle F frames) reused for ...". Sandbox: Shrine, two deaths, no static, world normal, all 403
      draws of a soul-form frame execute, \~58 steps/s (soul_static_fix.png).
    - The zeta table (also 64) was not near full: 6 entries in the same run.
    - Capture aid: draws.csv rows now carry fp=\<loc>_\<offset> (matches LD_HLSL_DUMP's hlsl_fp files;
      the PSO-key file names drift with per-frame constants). LD_F12_CAPTURE wants an absolute path --
      the sandbox runs from testenv, a relative one silently writes nothing.
41. **Character name typed in a text box (cellOskDialog):** the OSK stub answered every request at
    once with OSK_TEXT, and PLAY_DEMONS_SOULS.bat always set it (DES_NAME, default "Slayer").
    - Now LoadAsync posts LOADED and opens a small Win32 window on its own thread (the game's prompt,
      "Entry Character Name"; an edit box with the initial text, limited to the field's length -- 16;
      OK / Cancel = Enter / Esc; OK disabled while empty). OK posts FINISHED with the text (UTF-16, so
      any character the edit box takes; whether the game's font has it is another matter); Cancel /
      closing it reports CANCELED (untested what DeS does then). OSK_TEXT (or SetDefaultResponse) still
      answers at once with no window: the sandbox runs.sh defaults it to Slayer; the launcher only sets it
      when DES_NAME is set by hand.
    - cellPad's focus test counted any window of the process as the game, so typing in the box would
      also have pressed E = Cross / Enter = Start: pad_host_window_focused() is false while
      g_osk_host_window_open. cellSysutilQueueEvent gained a producer lock (the box posts from its thread).
    - Sandbox check: OSK_BOX_AUTO=\<text>[|\<file.bmp>] (TEST) makes the box type \<text>, save a picture of
      itself and press OK after 1.5 s. "Tester" -> log "text box open (limit 16 chars)", "typed Tester",
      Create Profile shows Name Tester, the profile saved with it, the Nexus intro follows
      (name_entry.png). FindWindow from a separate tool process cannot see the sandboxed game's windows,
      hence the in-process hook.
42. **"Lag" turning the camera in Boletarian Palace = 60 fps on a 100 Hz monitor -> 50 fps display lock:**
    - User's save (testenv/save_user_1029, profile 4 = Palace; scratchpad bol.sh restores it, KEYS= key
      script). Holding L (camera right) 15 s: \~57 steps/s, presents a steady 60 -- the counters look fine.
    - LD_PRESENT_LOG now also logs the swap chain's frame statistics (last present count, the present
      count + vblank of the last frame that reached the screen); scratchpad cadence.py turns that into
      refreshes per frame. Primary display = 3440x1440 at 99.97 Hz (modes 50/60/85/100 only): frames
      stayed up 1 refresh 19.5%, 2 74.5%, 3 6.0% -- 10 / 20 / 30 ms on screen, judder in every pan. Plus
      \~57 steps for 60 presents = \~6 repeated frames a second.
    - 50 fps mode: PS3_VBLANK_HZ=100 (2-vblank game loop = 50), PS3_CLOCK_SCALE=167, LD_PRESENT_INTERVAL=2
      (each frame at least 2 refreshes), LD_PRESENT_PACE=0; the adaptive step goes to 0.02. Same spin:
      2 refreshes 98.2% (1: 0.8%, 3: 0.9%), game time 0.999-1.000 s per real s. User watched the test
      window: "BUTTERY". PLAY bat: DES_FPS unset -> 50 when WMI CurrentRefreshRate is 95-105, else 60;
      DES_FPS=60/50/30 forces a mode.
    - Also measured: shader-compile freezes the first time an effect appears (walking forward: 8 new pixel
      shaders = 302 + 261 ms). LD_PSO_TIME=1 logs per new PSO: D3DCompile vs \~120 ms (up to 300),
      ps \~30 ms, CreateGraphicsPipelineState \~0.5 ms. fxc flags do not help (L0 same, skip-opt halves vs
      but slows ps; scratchpad fxc_time.py). The disk cache (scratch\rsx_shader_cache_v3) keeps them for
      later runs; the user's last Palace session compiled none. Async compile would remove the rest.
    - Gotcha: LD_FRAME_DUMP_EVERY=60 adds a 37 ms hitch every 60 frames -- use a huge value for timing runs.
43. **Frame-rate launchers: PLAY_DEMONS_SOULS_30FPS.bat / _50FPS.bat / _UNLIMITED.bat (project root):**
    each sets DES_FPS (30 / 50 / unlimited) and calls PLAY_DEMONS_SOULS.bat, which stays auto (50 on a
    \~100 Hz monitor, else 60).
    - Uncapped: DES_60FPS=1, PS3_VBLANK_HZ=480 (2-vblank loop = up to 240 fps), PS3_CLOCK_SCALE=200,
      LD_PRESENT_INTERVAL=0, LD_PRESENT_PACE=0, and DES_MAX_FPS=240 -- new port patch: the adaptive step's
      floor was a fixed 1/60 s (above 60 steps/s the game would run fast); now 1/DES_MAX_FPS
      (ppu_recomp_011.cpp, default 60; saved in patches/recompiled-port-patches.diff).
    - Sandbox, user's Palace save: uncapped 67.6 steps/s, \~79 presents/s, game time 1.000 (the 60 cap was
      not all CPU: 68 > 57); on the 100 Hz screen frames show 1-3 refreshes (uneven, as expected without
      VRR). Title screen alone ran 240. 30 fps: 30.0 steps/s, step 1/30, game time 0.99-1.00, frames
      3 / 4 refreshes (100 Hz cannot show 30 evenly either).
    - Test gotcha: uncapped boots faster, so bol.sh's PAD_SCRIPT Down at 85 s landed on the title menu
      (NEW GAME -> "profile slots full"); use PADS without 85:0x0040 there.
44. **God mode (F9 toggle; DES_GOD=1 = on from the start):** port patch at the top of func_0001B8D0
    (ppu_recomp_011.cpp; patches/recompiled-port-patches.diff), runs every game step on the main thread.
    - The event scripts' own "player does not die" switch: proxy:SetDeadMode(10000, true) (m08 tutorial,
      Shift-JIS comment). lua_SetDeadMode (0x44AB30): chr = func_004142A8(*(TOC[-0x7884] - 0x7F0C), id, 0, 0),
      then bit 0x10 of the doubleword at chr+0x310. lua_GetHp / GetHpRate: HP chr+0x3C4, max +0x3C8.
      PlayerRecover (0x4392B0) is an empty stub in retail.
    - Player stats seen with DES_GOD_DUMP=1 (chr+0x380..0x47C every 5 s; user's soul-form char):
      +3C4 HP 174, +3C8 max 276 (soul form = half of +3DC 552), +3CC MP 7, +3D0 max MP 106, +3D4 / +3D8
      stamina 91 / 91, +3E0 / +3E4 base MP / stamina. The HUD's blue bar matched MP 7/106.
    - While on: the flag is set, HP -> max, MP -> max, stamina (+3D4 -> +3D8) -> max each step; F9 off clears the flag (also a script-set
      one -- harmless outside the tutorial). The patch calls the lifted lookup with a saved/restored
      ppu_context. Runtime helpers (cellPad.c): ps3_host_hotkey(vk) = edge-triggered, game window in front
      (or PAD_KEY_SCRIPT, which now knows F9); ps3_host_title_suffix(s) sets "\<title>  [GOD MODE - F9]"
      from a helper thread (SetWindowText waits for the window's thread).
    - Sandbox (user's Palace save): F9 at 160 s -> HP 174 -> 276, MP 7 -> 106 (bar full), off at 180 s.
      Stamina: 10 s of W + SPACE (sprint) with it off 91 -> 54 -> 6; the same sprint with it on stays 91.
      Not tested: an actual killing blow, falls (kill planes may bypass the flag).
45. **"Demon's Souls PC Remaster" mod (fromsoftserve, Nexus mod 106) -- PLAY_DEMONS_SOULS_REMASTER.bat:**
    - Made for RPCS3 (relit models, normal / specular maps, cubemap armour, shadows; "the whole game").
      The user downloaded "PC Remaster" (file name says 0.95, 2026-07-31, 400 MB) to Downloads; the
      optional ReShade preset is for RPCS3's Vulkan and was not used. Nexus needs a login to download.
    - DemonsSouls\game_remaster = `cp -al game` (hard links, \~0 extra space) + the mod: 618 files replaced,
      145 added (new OBJ/o0001.. objbnds the modded MSBs reference, MAPSTUDIO .msb files, drawparams, mtd,
      menu). Install script (session ca3b5f74 scratchpad, remaster_install.py): matches the
      mod's lowercase paths to the game's case, REMOVES each existing file before writing (it is a hard
      link into DemonsSouls\game -- writing through it would change the normal game), and checks no
      replaced file still shares an inode with game\. List in game_remaster\REMASTER_INSTALLED.txt.
      To remove: delete game_remaster (the normal game keeps its own links).
    - PLAY bat: DES_GAME=\<folder under DemonsSouls> (default game) picks the EBOOT path, and with it the
      VFS root (boot_main derives it from the EBOOT path); title "... - PC Remaster mod". Saves, hdd1
      cache and the shader disk cache are shared. Sandbox runs.sh takes DES_GAME too.
    - Sandbox, user's Palace save: VFS root game_remaster, 54-61 fps, no pso-fail / surface-table lines;
      remaster_compare.png / remaster_compare2.png (normal above, mod below): same scene, the character
      now shaded by the room's lights. Not compared against RPCS3, other worlds not visited.
46. **Stutter recording -- PLAY_DEMONS_SOULS_RECORD.bat + tools\perf_report.py (2026-10-30):**
    - The user still saw stutters in Boletaria (camera pans, near geometry) that scripted test runs may not
      hit, so the player records and the log gets analysed. The bat = PLAY_DEMONS_SOULS.bat + DES_PERF=1,
      LD_PRESENT_LOG=DemonsSouls\perf\<date_time>\perf.txt, LD_PRESENT_LOG_FROM=0, LD_PRESENT_LOG_SECS=0
      (new: 0 = whole run; default still 60 s), DES_REFRESH (monitor Hz). \~25 MB/hour, flushed every second.
      F8 in the game window = "mark" (the player saw a stutter); title shows [RECORDING - F8 = stutter, N marked].
      (Not F10: that opens the window menu.)
    - One file, one clock: present lines (+ col 10 = render-thread CPU us since the previous present) and
      "# \<us> \<kind>" notes from ps3_perf_note() (rsx_live_draw.c, SRW-locked): step (011.cpp: step s,
      right stick, pad source 1 XInput / 2 kb+mouse, host polls, mouse dx/dy, game-thread CPU us via
      ps3_thread_cpu_us = QueryThreadCycleTime / TSC rate), mark, pso (compile >= 1 ms), read (ppu_fs.cpp
      cellFsRead / AIO reads >= 2 ms with path). cellPad: ps3_host_pad_debug(); "F8" key-script name.
      God-mode and recording share the title suffix (des_title() in 011.cpp).
    - perf_report.py [perf.txt | folder] (default newest perf\*): display Hz + refreshes-per-frame
      histogram, present/step interval percentiles, every hitch (frame up longer than usual, or present
      \> 1.5x median) with causes (shader compile, slow reads, game step late + thread busy/waiting by CPU
      time, Present blocked, GPU wait, renderer late), F8 marks with the hitches in the 3 s before,
      worst N, hitches per 10 s, camera-input stats. --from/--to seconds, --top N.
    - Sandbox (user's Palace save, 50 fps, IJKL camera spin): display 99.75% at 2 refreshes, \~40 hitches/min
      by the CPU-side rule; most are "game step late \~40 ms, game thread WAITING (CPU \~6 ms)" -- the
      game thread blocked on something (SPU jobs / flip / RSX?) -- next lead; a few busy 160-200 ms steps
      (loads) and a 240 ms render-thread spike (161 ms CPU) at 113 s.
    - Boletaria 1-1 gate question (not a bug): m02_00_00_00.lua has THREE levers. Event 10 (lever o2211_01,
      entity 1005) and event 50 (o2211_08, 1006) open the right / left gate-tower doors (o2241 / o2251 at
      ground level, y\~33). The main gate (o2221, 1001) opens only from event 0, lever o2211_00 (1000) at
      (16.3, 70.5, -37.3) -- \~37 m up, right above the gate by the gear o2160 -- which plays remo 20001
      (scn020001, "the main gate opens") and turns on the fog walls. The user had pulled the two tower levers.
47. **Stutter: every \~0.75 s a repeated frame + a lost frame -- double present of one flip (2026-10-30):**
    - Found with the fix 46 recorder + new stack sampling (DES_PERF_STACKS=1: a sampler thread suspends the
      main thread -- and DES_PERF_STACK_THREADS=\<guest names>, and "rsx" -- every 4 ms once a step is
      DES_PERF_STACK_MS (28) ms old and logs exe RVAs; symbolise with llvm-symbolizer + the PDB; scratchpad
      stacks.py) and flip events in the perf log (cellGcmSys.c: vb, vbh = vblank handler delivered,
      fdone, flipreq \<buf> \<in_fifo>, flipexec).
    - Chain: late steps sat in sys_cond_wait under func_00D1E228 (Class0187CB90 vf12 posts a message to
      HighGraphics and waits); HighGraphics sat in HighGraphics_FrameLoop's DLSingleSignal semaphore,
      which the vblank handler posts. The event timeline showed: at every repeat, a 2nd Present 1-3 ms
      after the real one with no flipreq and \~0.3 ms render CPU, then 18-23 ms GPU wait (its sync-
      interval-2 Present queues behind the previous flip), and NO vblank ticks for \~39 ms -- the
      vblank ticker is the same thread (boot_main vblank_ticker). The game's frame loop missed its
      vblank target and lost a whole frame: on screen a repeated picture, then a jump.
    - Cause: the ticker presents on two signals -- cellGcm_take_flip_pending() (before the drain) and
      a flip-count change (bottom of the loop). gcm_flip_request set the pending flag BEFORE bumping
      the count, so the pending path could present, record the old count, and the count check then
      presented the same frame again.
    - Fix: boot_main present_pending(): the count decides, the flag only triggers a look (one present
      per flip; PS3_PRESENT_ONCE=0 = old); gcm_flip_request bumps the count, MemoryBarrier, then sets
      the flag. Sandbox, Palace camera spin, 75 s window:
        50 fps: repeated frames 97/min -> 0.8/min, steps 48.4 -> 50.0/s, worst step 54 -> 31 ms.
        60 fps (A/B with PS3_PRESENT_ONCE=0): repeats 149 -> 11/min, steps 58.1 -> 60.0/s, steps
        \> 30 ms 77/min -> 0.
      Fix 37's "paired catch-up presents" (LD_PRESENT_PACE) were very likely these duplicates; pacing
      left on. GCM_PUMP_THREAD=1 was tried first: no effect (delivery wasn't the problem).
    - perf_report.py now prints "repeated frames", counted by flip: each present shows the latest flipreq
      before it; "same flip shown twice" = this bug, "flip with no new step" = the game repeating. (The
      first version compared presents with step notes directly and miscounted when a step started \~2 ms
      after a present -- 8.8/min false repeats in Shrine.)
    - Other worlds (sandbox, user's 50 fps / 100 Hz settings, scratchpad area50.sh: profile 3, warp at
      160 s, walk + camera turns, 75 s window), same flip shown twice per minute old -> new:
        Shrine 49.8 -> 0, Latria 114 -> 0, Valley 57 -> 0, Stonefang 62 -> 0; steps 48.1-49.0 -> 49.7-50.0/s;
        hitches 61-92/min -> 2-21/min. Left on the fixed build: first-time pixel-shader compiles 25-70 ms
        (new to the sandbox cache; cached on disk after), the test's own frame dumps (\~22 ms render CPU),
        and one 175 ms busy game step in Valley that a rerun with stack sampling did not reproduce
        (rerun: 1.6 hitches/min, worst frame 33 ms).
48. **User's first recording after fix 47 (2026-10-30, 34 min, 50 fps / 100 Hz):**
    - 49.9 fps, 99.0% of frames up exactly 2 refreshes, same flip shown twice 3 in 34 min (fix 47 holds).
      Two F8 marks at the end, in Boletarian Palace 1-1 by the wooden scaffolding: no long frames, but
      uneven pacing -- render-thread CPU alternated \~3 / \~23 ms per frame (whole session median 6.5 ms),
      presents 13-28 ms apart; now and then a frame missed its refresh (3 then 1 refresh).
    - Reproduced from a copy of the user's save (testenv/save_user_1030, scratchpad bol2.sh SAVE=...):
      render CPU steady \~15 ms per frame there (1-2 ms on the title / load screens). New sampler mode
      DES_PERF_STACK_EVERY=\<ms> samples the watched non-main threads ("rsx", named guest threads)
      continuously; scratchpad cmpstk.py / hotlines.py summarise. Renderer thread there, self time:
      sink_end_impl \~20% (memcpy of each draw's converted vertices into the upload ring, line \~8519),
      ld_vc_hash \~8% (vertex-cache mutation hash of guest vertex data every draw), texture_content_hash
      \~7% (per-texture hash every frame), get_pso fnv1a \~4%, vertex remap/fetch \~4%, idle \~22%.
      I.e. per-draw re-upload + re-hash of all geometry every frame; scales with draw count.
    - Possible fixes (not done): keep vertex-cache hits in GPU-resident buffers instead of re-copying;
      replace per-frame hashing with guest write tracking or spread it over frames; cheaper PSO key.
    - perf_report.py: F8 marks now look back 10 s and show present-interval spread and render CPU.
49. **Renderer CPU cut \~35% in heavy scenes (2026-10-30, follow-up to 48):**
    - LD_RSTATS=1 prints per-frame renderer work every 300 frames. By the Boletaria 1-1 scaffolding
      (user's save): \~800 draws a frame; every frame it re-hashed 54 MB of textures and \~22 MB of
      vertex/index source and copied 46 MB of cached converted vertices into the upload ring.
    - (a) GPU-resident vertex cache (LD_VC_GPU=0 = old): cached draws' converted vertices + indices
      are written once into a 256 MB persistently mapped upload-heap arena (\~110 MB used by the
      scaffolding; when full, entries not drawn for 4 frames are evicted and that draw uses malloc) (power-of-two blocks
      256 B..16 MB, split on demand; frees wait in a pending ring for the fence covering all work
      recorded at free time) and bound in place -- ring copy 46 MB -> 0. Indices start 16-byte
      aligned after the vertices. Arena data is write-only (write-combined; never read back).
    - (b) Adaptive texture checks (LD_TEX_HASH_EVERY=1 = old): a texture unchanged for 8 full hashes
      gets a sparse probe per frame (64 B of every 4 KB + the last 64; textures < 32 KB always
      full) and a full hash every 16th frame staggered by slot; probe mismatch -> full hash now.
    - (c) Adaptive vertex-source checks (LD_VC_HASH_EVERY=1 = old): a cache entry is checked once
      per frame (repeat draws of the key reuse it); stable entries get a sparse probe (ranges
      <= 4 KB in full, else 32 B of every 1 KB + last 32) and a full check every 16th frame.
      Hashing 76 MB -> \~8 MB a frame.
    - (d) get_pso: vertex-program length / FNV hash / texture-fetch mask memoised on (start slot,
      rsx_dispatch_vp_generation -- a global bumped on every vp[] write in rsx_dispatch.c). Same
      key values (shader disk cache unaffected); was a byte-wise FNV over the program twice a draw.
    - Render-thread CPU at the scaffolding, median: 14.3 ms -> 9.5 ms (a: 11.8, +b/c: 10.0, +d: 9.5).
      Other worlds (area50.sh, 75 s): Shrine 5.4 -> 4.1, Latria 7.6 -> 5.4, Valley 6.0 -> 4.7, Stonefang 7.1 -> 4.9 ms; one 981 ms game-thread wait in one Stonefang run did not reproduce on a rerun (worst step 31 ms).
      A/B frame dumps (all three switches off vs on, same frames, standing still): identical but
      for the random embers / fire flicker. Remaining: \~2.5 ms/frame waiting for the GPU at the
      present (not CPU), \~125 vertex-cache misses a frame whose key changes every frame (dynamic
      geometry: misses land in slots not used last frame) -> full conversion each frame.
50. **Seconds-long judder after a late frame: the game's catch-up frames + a display wait on the drain
    thread (2026-10-30, user's 2nd recording after fix 49, 19 min, 50 fps / 100 Hz):**
    - Mostly smooth (99% of frames up exactly 2 refreshes), but F8 marks 3 and 4 sit in 3-4 s stretches
      (589-593 s, 944-947 s, 966-970 s) where presents alternate \~38 ms / \~3 ms: 45 presents/s, frames
      up 1-4 refreshes. Every step still has its own flip, but each pair is a full frame (\~10-12 ms
      render CPU) and, 0.6 ms after it, a frame the game drew without its 3D scene -- its catch-up
      frame after a late one (sandbox draw counts: \~150-180 draws vs \~850; HUD / post). \~25 real
      pictures a second. Onset at 588.8 s: one late step (8 ms game-thread CPU, started 18 ms late).
    - What kept it going: after a pair's catch-up present, the walker's post-Present wait (LD_PIPELINE=1
      waits for the frame's fence) took 7-9 ms -- the fence came after the copy into the swap chain
      buffer, and with sync interval 2 and two presents 3 ms apart that copy waits on the GPU until
      the display gives a buffer back. The walker is the thread that drains the guest FIFO, so the next
      frame's commands sat for those ms, that frame came out late too, and the game made another
      catch-up frame. In the locked state the same wait was \~3 ms a frame in the user's log -- slack the
      drain did not have. (Vblank ticks were on time throughout; the game's DLSingleSignal post only
      fires when the semaphore is 0, so no queued wake-ups either.)
    - Fix (rsx_live_draw.c, LD_PRESENT_SPLIT=0 = old): with LD_PIPELINE=1 the present records the
      render-target write-back, submits the frame (ld_kick_now, factored out of ld_kick_after_draw) and
      notes that fence, then records the swap-chain copy and presents; after Present it waits only for
      the frame's fence. The copy still waits for the display, on the GPU queue, not on the walker.
      Post-Present wait, sandbox: scaffolding 1.52 -> 0.46 ms mean (frames waiting > 3 ms: 389 -> 0),
      Latria 3.11 -> 0.21 ms; render CPU, cadence and pictures unchanged.
    - Not reproduced in the sandbox: the user's save (testenv/save_user_1030b; profile list is most-
      recent first = no DOWN keys) loads mid-fight in the torch hall; forced late steps
      (new DES_HITCH_AT=\<s>:\<ms>,... port debug in ppu_recomp_011.cpp: Sleep on the main thread once)
      at the scaffolding, at the Palace start and pinned to one CCD (scratchpad runs.sh AFF=FFFF) all
      recovered after one pair. Their stretches need heavier moments than the tests reach (combat).
    - Perf log: last column = draws recorded for the frame. perf_report.py counts "game catch-up
      frames" (a light frame < 17 ms after the previous one; by draws, else by render CPU) with the
      longest alternating stretch, and per F8 mark (user's log: 608, longest 64 in a row = 2.6 s;
      marks 3 / 4: 86 / 59 in the 10 s before). Marks 1, 2, 5, 6: single frames up 3 refreshes.
    - Test-script gotcha found here: area50.sh / spot.sh / bol.sh set DES_FPS=50 but start the exe
      directly, and DES_FPS is read only by PLAY_DEMONS_SOULS.bat -- so they ran WITHOUT DES_60FPS
      (fixed 1/30 step, "game time 1.666 s per real s"): fix 47's world checks and fix 49's timings
      had the game logic at 1.67x. Renderer numbers stand; pacing results there are not the user's.
      scratchpad spot2.sh sets S60=1 (DES_60FPS=1) by default.
51. **Showcase capture (LD_VIDEO) + launcher features + the 2026-10-31 recording (2026-10-31):**
    - LD_VIDEO=\<out.mkv> (rsx_live_draw.c ldv_frame, called after the LD_RECORD block in present): the
      presented surface is copied into a ring of 4 readback buffers (fence = fence_value + 1: both Signal
      sites submit g.list first), picked up at a later present once the fence passed, memcpy'd into a
      12-deep queue; a writer thread puts frames on an LD_VIDEO_FPS grid (default 60) by present time
      (frames that stayed up longer repeat) and pipes rawvideo rgba to ffmpeg (LD_VIDEO_FFMPEG, default
      "ffmpeg"; LD_VIDEO_ENC default h264_nvenc p6 cq 18). Matroska survives the sandbox's hard kill
      (remux with -c copy). Sandbox run: 19,815 presents, 0 dropped, 60.0 fps held while capturing.
      ffmpeg = imageio-ffmpeg wheel from PyPI in the session scratchpad (ffvenv), NVENC included.
    - DES_WARP_AT now takes a list "\<s>:\<a>,\<b>,\<p>;..." (up to 16, ppu_recomp_011.cpp);
      PAD_STICK_SEQ="\<from>:\<until>:lx,ly,rx,ry;..." (cellPad.c, up to 32 holds, stick re-centred when a
      hold ends -- the first version left it deflected and the camera kept turning).
    - Showcase (scratchpad showcase.sh): user's save copy (testenv/save_user_1031, loads in Stonefang),
      60 fps mode, DES_GOD=1, warps 160 s Boletaria (2,0,999) / 205 Shrine (3,1,999) / 250 Latria
      (4,0,999) / 295 Valley (5,0,999), 12 s pans at rx=200 (\~45 deg/s) at 128/183/228/273/318 s
      (pad clock = video time). Pans: 60.0 fps everywhere except Boletaria 57.0, game time 1.002.
      Cut: DemonsSouls\showcase\demons_souls_recomp_showcase.mp4 (72 s, 720p60, x264 crf 17), full
      capture showcase_full_capture.mkv.
    - Launchers (user's + public repo): every run records (DES_PERF, perf\<ts>, newest 10 kept,
      DES_RECORD=0 = off; the RECORD bat keeps its own LD_PRESENT_LOG); DES_FPS=<31-240> custom rate:
      vblank 2N, clock N/30 (max 200), DES_MAX_FPS=N above 60, vsync with interval R/N when the
      refresh R (or R+1: Windows rounds 99.98 down) is a multiple of N, else vsync off;
      PLAY_DEMONS_SOULS_CHOOSE_FPS.bat menu; DemonsSouls\REPORT.bat + tools\make_report.py (zip for a
      GitHub issue: perf.txt, perf_report summary, system specs, log tail; user name scrubbed; trimmed
      to +-90 s around F8 marks over 24 MB). Custom 45: game time 1.000; 144: 1.000 at the cap, \~1.02
      when CPU-bound below it (Palace \~66 fps).
    - The user's 08:06 recording (14 min, 15 F8 marks): marks 4/5 and 8/11 line up with my own all-core
      jobs on the same PC (test lift 08:07-08:09, clean-room SETUP build 08:14-08:22) -- not the port.
      The last 2 min (717-839 s = 08:18:35-08:20:38: 9 fps, 1 draw per frame, game time 0.17) = a
      loading screen starved by that build: sandbox repro (save_user_1031, walk back into the Stonefang
      lava pit with DES_GOD=1): HP stays 552 at 50 fps, the pit has no way out; F9 off -> HP 0 -> death ->
      respawn, its 1-draw loading screen 1.6 s at full speed (122 s in the user's run, then quit).
      God mode needs no change; in the lava pit, F9 off is the way out.
52. **PLAY_DEMONS_SOULS_VIDEO.bat -- gameplay video with sound (2026-10-31):** sets LD_VIDEO
    (videos\<ts>ideo.mkv, fix 51), LD_VIDEO_FFMPEG = DemonsSouls	oolsfmpegfmpeg.exe (the
    imageio-ffmpeg build, NVENC) and AUDIO_WAV (raw f32 stereo 48 kHz final mix), then calls
    PLAY_DEMONS_SOULS.bat, which sets LD_VIDEO_FPS to the game's frame rate (unlimited -> 60).
    Both now log their first sample on the QPC us clock ([video] first frame qpc_us=,
    [audio-wav] first block qpc_us=); tools\make_video.py offsets the sound by the difference
    (-itsoffset / -ss), muxes AAC 192k + the H.264 copy into videos\<ts>.mp4 and deletes the
    intermediates. Sandbox: 150 s, sound 0.10 s after the first frame, mean -23.7 dB, 2:29.7 both.
53. **Guest vblank clock locked to the display (2026-10-31, user's 10:40 recording, 10 min, 3 F8 marks):**
    - Clean recording (no jobs of mine): 49.8 fps, 99.0% of frames up exactly 2 refreshes. The 3 marks
      have nothing in the 4-10 s before them (steps exactly 20.0 ms, every frame 2 refreshes, no
      catch-up frames) -- not explained by timing; next: record with PLAY_DEMONS_SOULS_VIDEO.bat + F8.
    - What the log does show: bursts of frames presented on time but up 3 / 1 refreshes ("no CPU-side
      delay", 180-182 s, 234-249 s, 418-424 s). Guest vblank ticker = QPC timer at exactly 100.000 Hz,
      display 99.99 Hz: the clocks drift past each other, and every time the hand-over lands on a
      refresh boundary the 2/2 cadence breaks for a second or two.
    - Fix: rsx_live_draw.c starts a thread after the swap chain (ldvb_thread): IDXGIOutput::WaitForVBlank
      on the window's output (re-queried every 5 s), least-squares fit of the last 256 vblank times
      (outliers > 1 ms dropped) -> rsx_live_draw_display_vblank(vb_us, period_us). boot_main's ticker,
      after each tick, snaps next_tick to the nearest grid point when its rate is a whole multiple
      (1..8, within 1.5%) of the display's -- 50 fps on 100 Hz, 60 on 120 / 60 Hz, custom N on 2N Hz.
      Not locked (logged once): 60 fps mode on 100 Hz, uncapped. LD_VBLANK_LOCK=0 = free-running,
      LD_VBLANK_LOCK_PHASE=<0..1> = tick offset after the vblank (default 0).
    - Sandbox A/B, user's save in Stonefang, 50 fps / 100 Hz, 120-480 s: free-running 26 frames not up
      2 refreshes incl. a burst 213-220 s (17), display-locked 16, only isolated 3+1 pairs (single late
      game steps), 2-refresh frames 99.74% -> 99.91%, "no CPU-side" hitches 11 -> 2; ticks 99.9717 Hz.
54. **Fire-breath slowdown: VMX float ops through fmaf() -> SSE4.1 + FMA fast path (2026-10-31):**
    - User's 18:40 recording, F8 at the Dragon God's breath hitting the player: 264-268 s and 274-276 s at
      36-40 fps; render CPU fell (fewer draws), main-thread step CPU 4.4 -> 21-23 ms. Same with and
      without god mode (not the death loop of fix 51).
    - Sandbox repro (below): every breath = \~2.5 s of 21-27 ms steps. DES_PERF_STACKS=1
      DES_PERF_STACK_MS=3 DES_PERF_STACK_THREADS=HighGraphics + scratchpad hotcmp.py (heavy vs normal
      steps): main thread in func_0032FB08 -> 011B84D0 -> 01271520 (recursive tree walk) -> 0107E040 ->
      010630E8 -> 0128AB90 / 0128D280 / 0128CF68 (the breath's collision queries, presumably): 177
      vmaddfp, 73 vaddfp, 48 vsubfp, 21 vnmsubfp in those functions. ppu_vmx.h did each lane in scalar
      with vmx_flush / vmx_fix and fmaf() -- a library call (the lifted PPU code has no -mfma).
    - Fix (ppu_vmx.h): vmx_vmaddfp / vnmsubfp / vaddfp / vsubfp take an SSE4.1 + FMA path (big-endian
      load via pshufb, NJ flush as a blend, NaN -> 0x7FC00000, vadd/vsub keep the A-then-B quieted-NaN
      rule, vnmsubfp = -(fmsub) so an exact zero is -0 like -fmaf(x,z,-y)). Functions carry
      __attribute__((target("ssse3,sse4.1,fma"))), so the PPU units need no new flags; ppu_vmx_fma
      (ppu_hle.cpp, set at static init: CPUID SSSE3 + SSE4.1 + FMA and PF_AVX2 for the OS AVX state) picks
      it per call, PPU_VMX_FAST=0 = scalar. Scratchpad vmxtest/vmxtest.cpp: 16 M random + special-value
      ops (denormals, NaN payloads, inf, +-0, x-x, a*c==b) fast vs scalar, NJ on/off, -O1 and -O2:
      0 mismatches. Full build_opt rebuild 3.5 min.
    - Result (same sandbox breath, 50 fps): breath steps median 23.0 -> 14.1 ms (max 28.7 -> 18.0),
      frames over 25 ms 325 -> 0; ordinary steps 4.2 -> 3.7 ms.
    - The Dragon God report that led here was not a bug (the rubble on the lower walkway is broken by
      the player's own hits: OnSimpleDamage(.., obj, 10000 = attacker)). Tools made for it:
      - DES_LUA_PRINT=1 (ppu_recomp_070.cpp func_00C02C78 = the game's print(), a no-op in retail): the
        event scripts' print() -> stderr "[lua] ...". Lua API: 0xC9E170 lua_gettop, 0xCA0570 lua_tostring.
      - Scripts are read from script/mXX.luabnd.dcx.sdat (BND3 of Lua *source*), not the loose .lua.
        Scratchpad luabnd.py (BND3 repack + DCX EDGE writer) and mk_game_dbg.py build
        DemonsSouls\game_dbg (cp -al game + a debug m06 luabnd: timer fires ballista 1, change-only trace
        prints of the requests the fight script sends; MSB copy with point 2889 moved onto the floor of
        breath region 2430 -- region boxes sit below the floor, a Warp() into one falls through).
        Run with DES_GAME=game_dbg SAVE=save_user_1031c (loads at the fog gate).
      - m06_02 layout (MSB): punch regions 2420-2429 on the upper path, breath regions 2430-2436 on the
        lower walkway (y -98), ballistas 2410 (x 95.8) / 2411 (x 193.6), wall 1445 beside ballista 1 is
        removed by OnEvent_6413 at the end of cutscene 60200.
55. **Renderer thread CPU -21% (2026-10-31, user's 19:27 Boletaria recording, 31 min, 11 F8 marks):**
    - Marks 6-11: catch-up frames / 3-1 refresh pairs where render CPU reached 16-20 ms (median 13.4 at
      mark 9, \~900 draws). Marks 1-4: nothing in any timing data (presents, cadence, steps, catch-ups)
      even 90 s back -- not frame pacing (asked the user; video bat suggested). Overall 99.81% of frames
      at 2 refreshes.
    - Sandbox: testenv/save_user_1031e (user's save after that session, loads in the Palace, 815 draws at
      the start). Measuring: scratchpad incl.py (inclusive/self profile, idle dropped), rcmp.py; A/Bs must
      be pinned (AFF=FFFF) and back to back -- unpinned runs drifted 8.2 -> 10.4 ms in an hour (CCD
      placement on the 7950X3D, background Vortex / cam_helper).
    - Exact memos (LD_MEMO_CHECK=1 computes both ways: 13.6 M checks, 0 mismatches):
      - Fragment program (get_pso): rsx_fp_program_size + rsx_fp_structural_hash (byte-wise FNV-1a) ran
        per draw. Memo per program address = copy of the program + its inline-constant block mask
        (rsx_fp_program_layout, new in rsx_fp_decompiler.c); when every instruction block matches, size
        and structural hash (4 seeds) are reused. LD_FP_MEMO=0 = off.
      - texture_srv_slot: linear 8-field scan of \~280 cache entries per bound texture -> 1024-slot memo of
        the last index per key (keys are unique, so starting there finds what the scan would).
        LD_TEX_MEMO=0 = off.
    - Ticker spin (boot_main + cellGcmSys.c cellGcm_fifo_kick_wait_us): the wait was whole ms, so the
      last <1 ms before each tick spun \~50,000 passes/s through PeekMessage + FIFO poll (LD_PUMP_STATS=1
      shows calls/s). Now a high-resolution waitable timer + the kick event; 1,100 passes/s, cadence
      still 100% 2-refresh at 50 fps. LD_TICK_TIMER=0 = old.
    - LD_KICK_DRAWS default 64 -> 128: render CPU -0.4 ms, uncapped fps unchanged (76.0 / 75.2 / 74.9 at
      64 / 128 / 192; 0 = 62 fps, the overlap matters).
    - Tried and dropped: vertex-constant block reuse (constants change per draw: no hits, 0 gain);
      sparse index-range hashing (ranges are mostly <= 4 KB: 0 gain).
    - Result (pinned A/B, same build, old = the env switches above): Palace start 10.92 -> 8.64 ms render
      CPU (p90 12.12 -> 9.60); walk + pan route median 4.5 -> 3.1, p99 8.6 -> 6.9 ms.
    - Left (profile after): FIFO parse/dispatch \~19% of the busy thread, draw recording (sink_end_impl
      self) 12%, D3D12 submit + Present 16% (driver), vertex/texture hashing \~12%, vertex convert 6%.
56. **Garbled music: cellAtrac streaming implemented (2026-10-31):**
    - Without dev_flash (the launchers use no_flash) MagicOrchestra plays music through libatrac3plus
      in streaming mode: SetDataAndGetMemSize with the first 100 KB of a 1.9 MB .at3, then
      GetStreamDataInfo / AddStreamData. Those 5 imports were unnamed (NIDs = SHA-1 of the name:
      0x2BFFF084 GetStreamDataInfo, 0x46CFC013 AddStreamData, 0x99EFE171 IsSecondBufferNeeded,
      0xBE07F05E GetSecondBufferInfo, 0x06DDB53E SetSecondBuffer) and Decode reported
      ALLDATA_IS_ON_MEMORY, so the game never streamed and the decoder read past the first 100 KB into
      unrelated guest memory: thousands of "Atrac3/3+: Frame data doesn't match channel configuration"
      / Invalid / Missing lines in bursts (the user's 19:27 log) = audible garbage.
    - libs/codec/cellAtrac.c: a streamed track keeps a host copy of the whole file; GetStreamDataInfo
      hands out the title's whole buffer each time (write = buffer, writable = min(buffer, rest of the
      file), read position = bytes received), AddStreamData copies the piece out at once. Decode returns
      NODATA_IN_BUFFER for a frame not received yet; remaining frames = whole frames received ahead of
      the play position, then NONLOOP / LOOP_STREAM_DATA_IS_ON_MEMORY once complete (loops read the host
      copy, so IsSecondBufferNeeded = 0). Also GetVacantSize, GetBufferInfoForResetting (+ the write
      byte of ResetPlayPosition), GetInternalErrorInfo. New handlers register by name (gen_hle_nids.py).
      ATRAC_STREAM_LOG=1 logs the stream calls.
    - Sandbox (testenv/save_user_1031e): the 1.9 MB track (loop 637552..end) arrives in 19 x 100 KB
      reads, 0 decoder errors, 0 frames requested before they arrived; the AUDIO_WAV mix is tonal music
      (spectral flatness 0.001-0.05). Sample: DemonsSouls\showcase\atrac_stream_fix_sample.mp3.
      The mono tracks with a 20 KB head (user's log) take the same path; not hit in the sandbox.
57. **Player location in the stutter recording + test teleport (2026-11-01, user's 23:48 Latria recording):**
    - The recording (26 min, 12 F8 marks, Tower of Latria after a 5.9 s load at 103 s): mark 3 = 2.5 s of
      \~45-55 ms steps with the game thread waiting (CPU 4 ms) after a 102 ms first-time shader compile;
      marks 6 / 9 / 11 / 12 = short catch-up pairs (fix 50's alternation, longest 12 frames: full frame
      30-40 ms apart at \~1100 draws / 11 ms render CPU, then a scene-less one) -- the guest's frame chain
      (HighGraphics -> SpursTaskCommandDispatcher) running past 20 ms; marks 1 / 4 / 5 / 7 / 8 / 10 = nothing
      in the timing data (sound? -- video bat suggested).
    - Not reproduced: the user's save (testenv/save_user_1101, loads on the Prison of Hope walkway at
      -6.5, 9.3, -14.6, \~1100 draws) standing, panning and walking (PAD_STICK_SEQ) stays at 2 refreshes.
      The heavy moments need the user's exact spot (enemies), which the log did not have.
    - Ruled out: the 670 MB stderr log (5,000 lines/s through one FILE lock; ps3_log.h warns about it).
      Pinned uncapped A/B with PS3_VERBOSE=0: no fps gain (uncapped runs vary 94-117 fps run to run), and
      the log only shrinks a third -- most lines (spu_workload dispatch / RETURNED / taskset, with an
      fflush each) print regardless of PS3_VERBOSE.
    - New: "# \<us> pos \<AA,BB> \<x> \<y> \<z> \<block id>" in the perf log once a second and with every F8
      (port patch in ppu_recomp_011.cpp func_0001B8D0, des_player_where): the character from
      func_004142A8(obj, 10000) as god mode; the position from lua_SaveChrPos's virtual call
      chr->vtable[+0x70](out, chr) (x, y, z BE floats); block id = lua_GetBlockId's func_00419610(obj);
      "AA,BB" = the last map/mAA_BB_*.mcp cellFsOpen saw (ppu_fs.cpp ps3_fs_last_map) -- the area:
      Boletaria's blocks share m02_00 (Palace = 02,00 block 3), Latria = 04,00 block 0. The stage
      manager's +0x8 is only the warp request (-1 once done; no current map id in its first 0x100 bytes).
    - perf_report.py prints per mark "player: area 4 (Tower of Latria) block 0 at x,y,z" (+ 5 s before).
    - Test helpers: DES_TELEPORT_AT=\<s>:x,y,z[;...] (seconds from the first step) puts the player there via
      lua_LoadChrPos's func_00273BE0(chr, v2 = (x, y, z, 0)); DES_WHERE=\<s> prints the position. Recipe:
      DES_WARP_AT=\<s>:\<area>,\<block>,999 once in game (a warp requested during the save's load never
      settles), then DES_TELEPORT_AT after the load. Checked: user's Palace save -> warp 4,0,999 at 125 s
      -> teleport at 170 s -> standing on the Latria walkway at the logged x,y,z.
    - Follow-up (2026-11-01 01:40): the area came from the last map .mcp opened, which went stale --
      revisiting a world does not reopen it (Nexus -> Latria kept saying "Nexus"). Now both area and
      block come from the game: lua_GetBlockId's func_00419610 does X = *(TOC[-0x788C] - 0x7E70),
      func_0033BBB8(out, X[+4], X[+0x30]) -> map id bytes (area, block, ..) at out; the port makes that
      call itself. "pos \<area>,\<block> x y z" (Palace 2,3; Latria 4,0). The ppu_fs.cpp .mcp tracker is gone.
58. **Sound behind the picture, thread CPU in the recording, renderer -10% (2026-11-01, user's 01:14 recording):**
    - User: "a little stuttery again" + sound "out of sync" (sounds land late). Recording (12 min): judder =
      the first \~20 s on the Latria walkway by the save point (-6.5, 9.3, -14.6; \~1050 draws vs 500-650
      elsewhere) both after the save loaded and after returning from the Nexus (\~135 catch-up frames
      per 20 s), and a drop at y = -77. The sandbox at the same spot: \~10 catch-ups in the first 5 s,
      then none -- not reproduced; pinned to CCD0 (AFF=FFFF) also smooth.
    - A/V measured (scratchpad avsync.sh / avpress.py): 8 scripted R1 swings, LD_VIDEO + AUDIO_WAV on
      the QPC clock, press times now logged by cellPad ("PAD_SCRIPT ... qpc_us="). Press -> swing sound
      989 ms at 50 fps vs 1007 ms at 30 fps (same), press -> picture 404 vs 498 ms: at 50 fps the
      picture answers \~95 ms sooner while the sound does not, so sound lags the picture more than in
      the original. Code audit (workflow, 20 agents): PS3_CLOCK_SCALE is not involved (the audio path
      is real time); the host queue is: a 60 ms WASAPI buffer prefilled half full and corrected only
      outside 1/4..3/4, so it drifted from 27 to the 45 ms edge (the device clock runs slow vs QPC
      here: 29 -> 31 ms in 70 s).
    - Fix (cellAudio.c): the queue is held at 15 ms +/- 1 block (PS3_AUDIO_TARGET_MS, 0 = old band);
      each underrun raises the target a block (to half the buffer). AUDIO_RATE=1 now prints queue mean
      / min. Sandbox Latria walking + pans: default 29-31 ms (min 24), target 20: 18-20 (13), 12: 13-15
      (7), 15: 15.3 (min 10) -- 0 underruns in all. \~15-30 ms less audio delay.
    - Thread CPU in the perf log (rsx_live_draw.c perf_thread_cpu, DES_PERF_THREADS=0 = off): once a
      second "# \<us> thr \<process %> \<name>=<%> ..." (QueryThreadCycleTime per host thread, by
      ps3_thread_name), perf_report prints the whole-log means and per F8 mark the threads that rose.
      Latria standing (thread_cpu.py, per thread): one "spu job" thread 102% (spins), HighGraphics 58%
      (much of it sub-ms usleep spins at 0x00ACB0A0 waiting for the dispatcher: 17k calls / 10 s,
      PS3_POLLTOP=10), MOStreamingThread 53% (usleep polls of \~1 us at 0x010D000C / 0x010D0F8C, 25k /
      10 s: sys_timer_usleep busy-waits under 1 ms), render thread \~40%, synth2 34% (real synthesis;
      its receive wait does block). Process \~380-490% of a core.
    - Renderer survey (workflow, 21 agents, read-only, adversarially checked): ranked plan in the
      session; done here: (a) 3 swap-chain buffers (LD_SWAP_COUNT=2 = old) so the next frame's
      submits do not queue behind a swap copy that waits for the display after a catch-up pair;
      (b) cellGcmSys.c stops feeding the legacy rsx_state once live draw is up (rsx_live_draw_ready();
      GCM_LEGACY_STATE=1 = old) -- the null backend registered under live draw did nothing with the
      per-method callbacks but print viewport / RT changes (most of the 160 MB stdout log).
      Pinned A/B (abhitch.sh: Latria, pan, 45 ms forced late steps every 4 s, A B A B): render CPU per
      heavy frame median 4.44 / 4.63 -> 4.02 / 4.06 ms, p90 9.05 / 9.06 -> 8.19 / 8.11; catch-up
      frames 14 / 40 -> 13 / 27, hitches 10 / 53 -> 9 / 13. Frame dump at the same frame: 0.7% of
      pixels differ (idle animation phase), image identical otherwise.
    - Not done yet from the plan: ring reset at present (needs an upload-capacity preflight), 4-way
      vertex cache, partial vertex-constant upload, reservation cache-line padding (full rebuild),
      SIMD vertex conversion, one-CCD CPU set.
59. **Sound thread (synth2) saturated -> sound work dropped; SPU float zeros in the vector path (2026-11-01, user's 10:36 recording):**
    - The recording (42 min, Latria through the Fool's Idol, 4 marks): marks 2 / 3 have no frame hitch
      at all; the new thread lines show "spu  synth2 Group:0" (libsynth2, image 11, lv2 SPU thread that
      renders the voices for libmixer, one receive per 5.33 ms block) at 90-100% of a core for most of
      the session -- no headroom, pinned at 99-100 for minutes. Mark 4: a 1.32 s freeze (no game step
      at all, HighGraphics 91%, synth2 8%) at 4,0 46.9 9.4 -40.4 -- not reproduced by teleporting there;
      no save / file activity in the run log at that point. The launcher now records late-step stack
      samples (DES_PERF_STACKS=1, DES_PERF_STACK_THREADS=HighGraphics) so the next one says where.
    - Sandbox: synth2 has two modes, \~30% (standing) and \~90% (after the player moves: walking, a
      teleport) -- the voices the moves start. Its receive is a real blocking wait (SPU_RECV_LOG=1:
      \~187 "wait" receives a second, no polling). Stack samples in the high mode (scratchpad synhi.sh:
      retries runs until thread_cpu.py sees >= 70%, then old session's stack_sample.py): func_00000AC4
      30%, func_00001090 23% (a one-sample-per-pass 4-tap fm/fma filter), 2C20 9%, 63C8 7%, the float
      fix-up paths _x8_fa_fix / _x8_fm_fix / _sf_sum \~8%, waiting \~7-10%.
    - func_00000AC4 (entered from 0AA0 with r4 = r80 + 16, r5 = r7 = 0): clears 112 bytes of a voice
      block one byte per pass -- read the quadword, cbx + shufb r7's preferred byte in, write it back,
      r5 += 1 in all four slots until r5 == 112. Port patch at its top (port/spu/spu_0010_at_01818080/
      spu_recomp.c): all passes but the last as plain byte stores, r5 advanced to match, then the
      original loop runs the last pass -- LS and r5 / r13-r16 end exactly as before. Skipped while
      g_spu_ls_wdiag != 0 (LS write diagnostics) or r5 >= 111.
    - spu_helpers.h AVX2 fa / fs / fm / fma / fms / fnms (runtime): SPU zeros (biased exponent 0, any
      fraction) become +0 before the op and results below 2^-126 flush to +0 inside the vector path,
      as the NEON path already did (spu__x8_z0 / spu__x8_fin / spu__x8_trunc1); only extended-range
      operands and results >= 2^128 still go per lane. SPU_X8_ZERO_SLOW = old rule. Checked against the
      exact per-lane reference (spu__*_any) on 20 M random vectors x 6 ops (weighted to zeros,
      denormal patterns, tiny / huge / extended exponents, cancellation): 0 mismatches, old and new.
      Bench: ordinary values same speed, operands in the SPU-zero range 5.3x faster. No measurable
      synth2 change by itself (its remaining fix-up lanes are not zeros).
    - Result (scratchpad synab.sh: old exe copy port/build_nozero vs new, walk + pan, A B A B, in-game
      thr lines 140-178 s): synth2 90.5 / 92.0% -> 61.1 / 62.0% (max 96-97 -> 64-65), process \~496 ->
      \~465%. Standing (cheap mode): 36 -> 28%.
    - Audio (scratchpad audchk.sh, AUDIO_WAV of the mix 140-175 s): standing, old and new are
      IDENTICAL (rms 0.0144, peak 0.065, band levels equal to every digit -- the patches are exact).
      Walking, the new build is consistently louder (rms 0.0195 / 0.0220 -> 0.0254 / 0.0290, 50-2000 Hz
      bands \~2x, no silent blocks either way): with synth2 saturated, voices / effects were being
      dropped -- likely the user's "audio a bit off" and marks with smooth frames.
60. **Texture packs: dump and replace textures (2026-11-01, asked for on Reddit):**
    - Model / texture FILE mods already work (the port reads the unpacked disc files; PC Remaster =
      fix 45). New: Dolphin-style packs that need no unpacking. Runtime: libs/video/rsx_tex_pack.c / .h
      (D3D-free: folder scan, key table, 2 background threads, PNG via the stb_image already built
      in libs/codec, DDS parser, BC1-3 decoder for dumps) + the GPU half in rsx_live_draw.c ("texture
      packs, GPU half": tp_upload / tp_resident / tp_trim / tp_sweep / tp_lookup / tp_poll,
      sampler_slot_tp) hooked into texture_srv_slot's new-entry, refresh and hit paths.
    - Key = splitmix(content hash the cache already computes, mixed with base format, w, h, remap):
      content-addressed, same every run / PC. LD_TEX_DUMP=1 writes level 0 AS SAMPLED (remap applied;
      BC decoded on the CPU, remap via the same s[]={A,R,G,B} rule as write_texture_srv's BC mapping)
      to textures\dump\<KEY>_\<w>x\<h>_\<fmt>.png + index.csv, once per key (and never over an
      existing file), in the worker; 256 MB queue cap holds the renderer. Changing textures: first 3
      contents per cache entry, re-armed (max 8x) after \~15 s unchanged.
    - textures\replace\**\<KEY>*.png|.dds: scanned once at start; loaded in the background on first
      use, uploaded by the render thread with its own upload buffer (64 MB / frame budget), drawn with
      the default SRV mapping (the dump had the remap). PNG -> RGBA8 + box mips; DDS DXT1/3/5, BC7,
      BC4 (R to RGB, alpha 1), RGBA/BGRA 32-bit, *_SRGB read as UNORM; BC5 / cubemaps / arrays refused.
      .dds beats .png on a duplicate key. A replacement 2^n larger gets sampler_slot_tp (LOD range
      reaches its extra mips; guest no-mip textures filter between levels -- else a 4x UI texture
      shimmers). A loaded replacement skips the guest decode entirely. LD_TEX_REPLACE_MB (4096) caps
      replacements nothing draws (tp_trim drops only unreferenced ones; AddRef probe); finished loads
      nobody asked for in 2 s are uploaded by tp_sweep so no RAM copy lingers; failed upload retries
      after 600 frames. LD_TEX_REPLACE=0 off, LD_TEX_DIR, LD_TEX_THREADS. Off (no files, no dump):
      one InitOnce check per new / changed texture, nothing else.
    - Reviewed by two agent passes (findings verified by skeptics): fixed sampler LOD clamp, lingering
      READY images, trimming held textures, BC4 drawn red, dump counter, sampler-cache-full fallback,
      sweep timing, re-arm limit.
    - Sandbox (Palace save): dump run 281 textures / 154 MB in 50 s, all decode
      right (normal maps, alpha particles, button atlas, loading art); identity pack (the dumps as
      replacements) looks the same as no pack, 49.6 vs 49.7 fps; 2x inverted+grid pack (219 PNG,
      57 DDS RGBA8 / BC1 with mips, nested folders) fully replaced, 49.3 fps, worst present 219 ms
      (as without, 194-226).
    - PLAY_DUMP_TEXTURES.bat (sets LD_TEX_DUMP=1); textures\README.txt.
61. **Model export / import: tools/flver_tool.py + tools/souls_formats.py (2026-11-01, asked for on Reddit):**
    - Standard library only. souls_formats.py: DCX (EDGE / DFLT / bare DCP-DFLT) read + write, BND3, FLVER0,
      PS3 TPF + BC1-3 / ARGB8 decode, PNG writer. Every reader keeps what it does not interpret, and all
      5454 FLVERs and 1781 BND3 archives in the game read and write back byte for byte (selftest).
    - FLVER0 facts (checked on the game's data): big-endian v0x15; mesh header 0x64; materials own their
      texture tables + buffer layouts; meshes with vertex-buffer offset 0 (some characters) have one
      implicit buffer; triangle strips with 0xFFFF restart; game winding = cross(b-a, c-a) opposite the
      normal (1535 of 1537 meshes) -> mirroring X for glTF lands on glTF's CCW rule; skinned (dynamic=1)
      vertices are in model space, rigid (dynamic=0) ones in their OWN bone's space (table[bone byte]);
      the mesh "default bone" is a GLOBAL bone (the model's own node bone on skinned parts, e.g.
      bd_f_5010 -> 91 'BD_F_5010'; 0 = root on map pieces) -- import keeps it; bone local = T*Ry*Rz*Rx*S; UVs
      short/1024; normals byte (b-127)/127 with W byte 127; tangent = dP/dv with w = -UV handedness
      (21908 of 21934 vertices); vertex colour RGBA bytes; header 0x40 = non-degenerate triangles.
    - export: glTF + .bin + textures\*.png (diffuse / normal from the model's own TPF, a .tpf beside it,
      or the area's MAP\mXX\*.tpf), skeleton as joint nodes WITHOUT bone scale (Blender's rest pose
      cannot hold it; vertices still placed with the real scaled matrices), IBM = inverse joint world,
      every vertex skinned (rigid ones weight 1 to their bone), meshes named m00_\<material>, unique
      material names (#index) + extras.flver_material.
    - import: model-space positions = sum w * (joint world * IBM) * p from the glTF itself (so Blender's
      bone re-orientation does not matter), mirrored back; rigid meshes back into their bone's space;
      per-mesh bone tables rebuilt, >28 bones or >65535 vertices split; strips rebuilt greedily
      (triangles_to_strip, fewer indices and restarts than the game's own); tangents rebuilt in game
      convention; colour alpha (Blender drops it) / missing colours from the nearest original vertex
      (then normal, then UV); inside-out primitives (mirrored objects, skinned or not) flipped by a
      face-normal vote; unskinned objects rigid to their nearest bone ancestor; faces with another of
      the model's materials go to a mesh in the file using it (never one left out); bounds grow only. Writes into game_mod\ (hard links to game\, .links_complete marker; files are unlinked
      before writing, and a realpath guard refuses anything in game\); an already-modded copy is the base
      (other FLVERs in the archive / PC Remaster files kept); the loose and .dcx twins both written; a
      note for the _l / l1 low-detail twin. PLAY_MODDED.bat runs game_mod;
      models\README.txt for modders.
    - THE LOAD HANG: the game's DCX reader skips h[0x14] - (h[0x10] + DCA size) bytes before the block
      data (unit_00AFF944). The first writer left 0x14 stale, so any import whose payload crossed a 64 KB
      block boundary hung the map loader on the loading screen (bisected in game: same-size variant loads
      112 map files, resized variant stops after 7). dcx_compress now writes 0x14 = 0x10 + DCA size and
      DCS csize = block data only, as every game file; selftest checks a grown and a shrunk rewrite.
    - Tests: Blender 4.5 headless (scripted import, render, edit, default GLB export): o2455, c1040, m2501b0, wp_a_0256, bd_m_0000, m4000b0, bd_f_5010 back with 0.0000 position
      error (scaled-bone models were off by up to 1.26 before the skeleton fix). In game (a test copy
      via DES_GAME): all 140 Palace map pieces re-imported + Blender-inflated body
      armour (skins and animates) + 1.8x shield + a new cube in a map piece: loads, 49.7 fps.
    - Three agent review rounds (findings checked by skeptics, real Blender round trips) found the DCX
      field, bone scale, tangent convention, guard, multi-FLVER overwrite, alpha (exact through Blender
      now: 0 of 36k map vertices wrong), duplicate materials, mirrored objects, Draco, default bone,
      material routing, quadratic splits -- all fixed. Full selftest: 6485 files byte for byte, DCX
      resize OK, 40 models export -> import with 0.00000 position error.
62. **New-area stutters: shaders built off the drain thread, a flip wakes the ticker (2026-11-01, a
    9-min Latria 4-2 recording + "loading into 1-1 and running forward at once is stuttery"):**
    - Recording: worst frame 828 ms = two skinned-character vertex shaders, D3DCompile \~300 ms each
      (cache files V_1F5A80C6132AF6C2 / V_5E922260BCA37EA9). fxc takes as long at every optimisation
      level; SKIP_OPTIMIZATION still 120 ms with 4x the bytecode. The bone reads
      `vp_c[(K + a0.w) & 511u]` cost about half (unmasked 278 -> 159 ms) but an unmasked index can read
      outside the constant ring (root CBV: no bounds check) -- not done; vp_mul (0*x = 0) \~40% more.
    - Most "game step late (thread waiting)" steps are the drain thread being stuck: boot_main's
      vblank_ticker drains the FIFO, presents AND runs the guest vblank clock, so vbh notes arrive in
      bursts with jumped counts; main waits for HighGraphics, which waits for the vblank handler's
      DLSingleSignal. Sandbox late-step stacks: main sys_cond_wait, HighGraphics sys_semaphore_wait,
      rsx in build_pso (D3DCompile), shader_disk_cache_load (fopen) and CreateCommittedResource.
    - Fix (rsx_live_draw.c): a pipeline whose shaders are already compiled (memory or disk cache) is
      still built on the drain thread -- identical frames. One that needs fxc goes to LD_PSO_THREADS
      (2) workers and its draws are skipped until it is ready (the object appears a few frames late),
      except "critical" draws -- display-buffer target, or a full-screen pass (no depth test, <= 6
      vertices) -- which build it here (taking the queued job) or wait, as before. Also: blob caches
      under an SRW lock with a duplicate-insert check, ld_compile_claim (two pipelines needing the same
      new shader share one compile), thread-local compile timers, interlocked disk-cache counters,
      thread id in the temp name, stale *.tmp.* swept at start, no DRED dump from a worker.
      LD_PSO_ASYNC=0 = the old path everywhere.
    - A design-review agent found a use-after-free in the first version (worker published state 2,
      then SetEvent on a job the renderer could already have freed) and that a per-frame wait budget
      made warm-cache output timing-dependent and wasted the budget on compiles that cannot finish;
      both fixed by the narrowed design above.
    - cellGcmSys.c gcm_flip_request: a direct flip now signals the kick event; Present came \~3.9 ms
      after every flip (the ticker's idle wait). LD_FLIP_KICK=0 = old.
    - Perf log: "psof \<n> \<ms> \<disk ms>" (all pipeline builds on the drain thread in a frame, also
      those under 1 ms), "psow" (a critical draw waited), "psoa" (worker-built, no stall), "texc \<n>
      \<ms>" (texture creation in a frame); perf_report counts psof/psow as shader compile and texc as
      "texture creation".
    - Results, pinned A/B (AFF=FFFF), both runs from the same pre-test shader-cache snapshot, a
      Latria 4-2 save, walk from the archstone + teleport to marks 3/4: worst frame
      1571 / 808 ms -> 139 ms, big hitches 15 -> 5, frames up exactly 2 refreshes 99.52 -> 99.81%.
      Cold-cache frame dumps at the compiles: while the
      player's armour shaders compiled (\~0.36 s, up to 156 draws skipped) the body armour showed as a
      black shape -- its depth pass was drawn, its colour pass skipped (the reviewer predicted these
      holes); normal a few frames later. Only the first time a shader is ever seen; accepted over a
      0.3-1.3 s freeze (LD_PSO_ASYNC=0 for the old behaviour).
    - Boletaria 1-1 arrival + immediate run (warm cache): unchanged, other causes. \~126 s: two game
      steps of \~180 ms with the game thread busy (game script code right after arrival). \~130 s: a 95 ms
      render frame, \~70 ms of it CreateCommittedResource for \~200 new textures (0.37 ms each; tried
      D3D12_HEAP_FLAG_CREATE_NOT_ZEROED: no change, removed) + 15 ms pipeline builds. Next: create
      textures as placed resources in large heaps (needs an allocator: textures are LRU-evicted at
      1024 and refreshed) or keep pre-created spares of common sizes.
    - Also from the analysis, not acted on: marks 3/4 are a \~1000-draw view where the frame chain runs
      21-22 ms (flip period tracks render CPU); an agent claims 0-draw catch-up flips show the buffer
      from two flips back -- unverified (fix 50 saw \~150-draw HUD catch-up frames).
63. **Textures in big heaps + shader cache read at start (2026-11-01, Boletaria 1-1 arrival + run):**
    - Fix 62 left the arrival frame (\~130 s in the b11 test: running into the first soldiers) at 95-138
      ms: \~200-250 new textures that frame, each its own CreateCommittedResource (\~0.37 ms; driver
      allocation -- D3D12_HEAP_FLAG_CREATE_NOT_ZEROED made no difference).
    - Textures from create_texture_mipped are now placed resources in LD_TEX_HEAP_MB (64) MB heaps
      (ALLOW_ONLY_NON_RT_DS_TEXTURES, 4 KB small-resource alignment when allowed, else 64 KB; first-fit
      free list per heap, coalescing). Freeing needs no release-site change: each placed texture
      carries a private-data IUnknown (SetPrivateDataInterface) whose last Release -- when D3D12
      destroys the texture, which retire_texture already delays past the GPU fence -- returns the
      block. Reused memory gets an aliasing barrier and is fully overwritten by the copies; textures
      whose mips would not all fit in the upload ring, or whose mip copies would not cover the whole
      subresource (DXT with a base not a multiple of 4), stay committed. LD_TEX_PLACED=0 = old.
      Arrival texture creation 126 ms -> 11 ms (worst frame 51 -> 6 ms); Latria needed one 64 MB heap.
    - Review (2 lenses + a skeptic per finding): unchecked SetPrivateDataInterface (would free a live
      texture's block) and new-heap malloc -- fixed; the partial-mip-copy case above -- fixed; extent
      math, locking, fence discipline confirmed. Heaps are not torn down at shutdown (nothing calls
      rsx_live_draw_shutdown).
    - Disk shader cache read whole at start (shader_disk_preload, background thread from
      rsx_live_draw_init; RSX_SHADER_PRELOAD=0 = off): when the cache files were not in the OS file
      cache, each first-use read cost \~6 ms and the first gameplay frame after loading the save built
      87 pipelines in 584 ms, 542 of it disk reads (a 670 ms freeze). Now 602 shaders (8.6 MB) load in
      \~2 s during the logos; load-in frame disk time 0, worst frame there 104 ms.
    - Boletaria arrival, pinned, all of fixes 62/63 off (LD_PSO_ASYNC=0 LD_FLIP_KICK=0 LD_TEX_PLACED=0
      RSX_SHADER_PRELOAD=0) vs on: worst frame at the soldiers 169 -> 88 ms (texture creation 23 -> 4 ms
      in it), catch-up frames 51 -> 22; the \~180 ms game-script steps at \~126 s unchanged.
    - Remaining at the arrival: \~180 ms of game script code on the main thread (\~126 s); at \~130 s
      \~45 ms where main/HighGraphics wait with the drain idle (likely SPU work), then the drain's
      \~50 ms of texture decode (decode_texel) and draw submission for \~1100 draws, plus \~14 ms
      creating \~40 pipelines from cached shaders (driver). Ideas: pipeline pre-creation from a saved
      list at start; texture decode off the drain thread.
64. **Storm King arena missing geometry: a draw's packet list held 256 entries (2026-11-02, user report):**
    - The live renderer queued a draw's DRAW_ARRAYS / DRAW_INDEX_ARRAY packets in dc.arr / dc.idx[256].
      An RSX packet covers at most 256 vertices/indices, so any draw over 65,536 indices silently lost
      the rest: the stats line's packets[... qfull=N] counted them. The Shrine 3-3 beach (Storm King)
      has such meshes: the user's 4-min session there dropped 416,836 packets, their 2-hour session
      16M; Latria / Boletaria runs 0. Old limit, not from fixes 62/63.
    - Fix: DC_MAX_BATCHES 16384 (4M vertices per draw); everything downstream already loops over the
      counts and grows its vertex buffers.
    - Repro: a save in the Nexus, DES_GOD=1, DES_WARP_AT=125:3,3,995 (Storm King archstone; the
      Nexus script m01_00_00_00.lua lists every archstone's warp). Before: qfull 724,905, rock spires
      behind the archstone missing; after: qfull 0, 49.8 fps, 99.3% of frames up 2 refreshes. Lesson: grep "qfull=" when geometry is missing.
65. **Valley of Defilement judder in the 100 fps mode: pin the game to the biggest L3 (2026-11-02, a
    25-min recording, 9 F8 marks, DES_FPS=100 on a 100 Hz monitor):**
    - Not freezes: in the busy swamp parts (5-1 area, map 5,1) the game could not hold 100 fps, so frames
      mixed 1 and 2 refreshes (and fix 50's catch-up pairs). Sandbox at mark 4/5 (117.6,-25.7,-350.1):
      100 fps mode 77 fps (68% one refresh, 31% two); the 50 fps mode at the same spot (and marks 1, 2)
      99.9-100% exactly 2 refreshes -- 50 is smooth there.
    - PS3_FTRACE at the spot (100 fps): one serial chain per frame -- main \~2 ms, HighGraphics \~7 ms
      running (draw-list build, SPU jobs alongside), \~3 ms of hand-off waits; renderer drain 3.3 ms, not
      the limit. Late-step stacks (the recorder has them now): main in sys_cond_wait under
      func_001D1A80, HighGraphics in sys_cond_wait (60/68), renderer idle.
    - Fix (boot_main.cpp pin_to_biggest_l3): at start, with two or more L3 caches and the biggest serving
      \>= 12 logical CPUs, the process is pinned to it (the 96 MB V-Cache CCD on a 7950X3D). The
      HighGraphics <-> SPU dispatcher lock-line hand-offs no longer cross dies. 77 -> 89.8 fps at the
      spot (same as AFF=FFFF by hand). DES_AFFINITY=0 = off, =\<hex> = mask. Single-L3 CPUs untouched.
66. **Lifted PPU code built with SSE4.1 / AVX2 / FMA, no stack cookies, fp-contract off (2026-11-02):**
    - port/project/CMakeLists.txt (copy in patches/port-project-CMakeLists.txt): clang-cl lifted PPU
      units get "-msse4.1;-mavx2;-mfma;/GS-;/clang:-ffp-contract=off" (DS_PPU_SIMD), like the SPU
      sources. ppu_vmx.h's fast paths can inline; fma()/trunc()/nearbyint() become instructions with
      the same results; -ffp-contract=off keeps every PPC multiply and add separate. Full rebuild 4.8 min.
    - Exactness: a VMX fast-vs-scalar test (fix 54's) with these flags at -O1 and -O2: 16 M ops, 0 mismatches.
    - Valley spot, 100 fps, pinned, back to back: 89.2 -> 92.8 fps, frames held 2 refreshes 12.1 ->
      8.1%, catch-up frames 29 -> 7. Latria 50 fps sanity: 99.8% even, frames normal.
    - Left for 100 fps in the heaviest spots (scoping agents, fact-checked): the HighGraphics stores to
      SPU-reserved lines (vm_write32 -> lock-line lock, PPU reservation walk, SPU walk with a seq_cst
      fence; reservation fields share cache lines with hot registers), the out-of-line ds_toc_check
      after every guest call (DRAIN_TRAMPOLINE), ctx __restrict; or an automatic 100<->50 switch
      (vblank 200<->100 Hz + present interval 1<->2 at a fixed clock 167; clock scale must not change
      mid-run: absolute multiply in sys_timer.c / ppu_sysprx.cpp). Repro: a save in the Nexus,
      DES_WARP_AT=125:5,1,997 (lands at a boss arena; DES_GOD=1) + DES_TELEPORT_AT=150:\<mark>.
67. **Cheaper PPU stores to SPU-reserved lines: a held-line table (2026-11-02, Valley 100 fps):**
    - Profile (DES_PERF_STACK_EVERY=2, HighGraphics at the Valley spot, 100 fps): 16.9% of its samples
      in the store path for lines an SPU kernel has reserved -- vm_write32 -> lock-line lock ->
      spu_coh_notify_write (walk of \~8.7 listed SPU contexts reading resv_valid/resv_ea from cache
      lines their threads write, seq_cst fence) + ppu_resv_break_line (walk of the PPU contexts).
      SPU_COH_STATS: 2.5 M such stores/s, 2.1 M of them to one line (0x01B51080), a holder found 6%.
      The per-call ds_toc_check was only 0.7% -- left alone.
    - spu_coherency.c: each listed context gets a slot in s_coh_held[64] (line|1 it may hold). The
      locked GETLLAR path publishes under the lock-line lock, spu_coh_reserve_fast before its seq_cst
      fence (the same store-buffering argument as resv_valid); only the owner clears its slot
      (spu_coh_release after PUTLLC / PUTLLUC / lost-poll / failed GETLLAR) or the lock when the context
      leaves the list; a notifier never clears one (it could erase a fresh publication). A write visits
      only the contexts whose slot shows its line (s_coh_slot_ctx), or the whole list when some listed
      context has no slot. SPU_COH_HELD=0 = walk everything as before.
    - spu_coh_notify_write_ppu (VM_WRITE_COH in ppu_loader.cpp / ppu_memory.h): a plain PPU store no
      longer breaks other PPU threads' lwarx reservations on such a line -- ordinary lines never did
      (value-CAS per word); SPU writes (PUTLLC, PUTLLUC, DMA, workload) still do, which is what the
      Havok queue needed. SPU_COH_PPU_BREAK=1 = as before. MSVC /alternatename falls the new symbol
      back to spu_coh_notify_write in builds without spu_coherency.c (unit tests).
    - Two agent review rounds: round 1 found a real hole -- spu_context_init memsets a context that is
      still listed (raw SPU stop/restart), its coh_slot became 0 while its node kept the slot, so its
      reservations were never published and stores skipped it (missed SPU_EVENT_LR); fixed by
      re-syncing coh_slot from the node in spu_coh_reserve's existing-node branch. Round 2 (final
      version): no findings. runtime/spu/tests/test_spu_coherency.c: 195 passed, 0 failed.
    - Result: store path 16.9% -> 7.6% of HighGraphics' samples, its idle (usleep) 16.7 -> 20.3%.
      Valley spot fps is noisy run to run (87.5 / 91.4 old vs 95.7 / 91.6 new); HighGraphics CPU per
      step 10.8 / 10.4 -> 9.0 / 10.1 ms. Safety: Boletaria 1-1 arrival fight at 50 fps (Havok + SPU heavy), 75 s: no hangs, game time 1.000 s/s, 99.0% of frames 2 refreshes.
68. **Guest function-pointer calls: a fast path (2026-11-02, Valley 100 fps):**
    - After fix 67 the HighGraphics profile (DES_PERF_STACK_EVERY=2 samples, self time by function):
      lifted game code 53%, waits (usleep / SPURS queue pop / semaphore / cond) \~30%, ps3_indirect_call
      4.9%, lock-line lock 3.9%, notify 2.6%, ds_toc_check 0.8%.
    - ppu_loader.cpp ps3_indirect_call: when none of its debug switches is set (PPU_CSCHECK,
      PS3_ICALL_GATE, BCTRL_RING, PS3_BREADCRUMB, PPU_TOCWATCH, PS3_CALLTRACE*, FLOW_FORCE_RTCFG,
      PPU_TOCFIX, PPU_RETWATCH -- checked once), a call goes straight to lookup + call + trampoline
      drain, with a per-thread direct-mapped cache (1024 entries) in front of the registry's
      two-array hash probe. Explicit targets, null / unregistered addresses and the depth cap take
      the full path. PS3_ICALL_SLOW=1 = always the full path.
    - Dispatcher share of HighGraphics 4.9 -> 2.4%; fps within noise (90.7 vs 90.8 at the spot).
      Boletaria arrival fight at 50 fps: game time 1.000, 99.3% even, no null-call / recursion /
      garbage-vcall reports (same as before).
    - Where the rest goes: the hottest lifted function (func_00A43718, 4.9%) is VMX culling maths;
      lifted VMX keeps vector registers in guest byte order in ctx->vr, so each op loads, shuffles,
      computes and stores -- a lifter-level change, not a runtime one. ctx __restrict would not help
      that code. Lock-line lock contention (3.9%) would need per-line lock striping.
69. **Borderless fullscreen + keyboard by key position (2026-11-02, GitHub issues #2/#14 and #8):**
    - rsx_null_backend.c: Alt+Enter or F11 toggles a borderless window covering the monitor
      (DES_FULLSCREEN=1 starts in it); key auto-repeat ignored. rsx_live_draw.c: MakeWindowAssociation
      (DXGI_MWA_NO_ALT_ENTER) -- before, Alt+Enter was DXGI's exclusive-fullscreen switch, and in a test
      every Present then failed with 0x887A0001 (the picture froze).
      The swap chain stays at 1280x720 and DXGI stretches it: a monitor that is not 16:9 shows the
      picture stretched (as a resized window already did) -- letterboxing would need the present path
      to draw into a sub-rect of a client-sized swap chain.
    - cellPad.c: the keyboard layouts name keys by US letter; pad_pos_key turns a letter into the US
      scan code and back into the virtual key of that physical key on the game window's layout
      (MapVirtualKeyEx, refreshed once a second), so WASD/IJKL/E/F/R/C sit in the same place on AZERTY /
      QWERTZ. PAD_KEYS_BY_LETTER=1 = old. Enter is not START while Alt is held (Alt+Enter = fullscreen;
      a review agent caught that every toggle opened the game menu). The mouse is already released when
      the window loses focus (the recentre only runs while it has focus); F1 toggles it.
70. **White shadows: depth-texture comparison was never enabled in the live renderer (2026-11-02,
    GitHub issue #10, tutorial screenshot: the player's shadow on a torch-lit wall came out brighter):**
    - Demon's Souls' lit materials (171 fragment programs in the tutorial) sample the 2048x2048 D24
      shadow map on unit 7 with TXP and a TEXTURE_ADDRESS zfunc (LESS): the RSX compares and returns 0/1.
      The translator supports it (rsx_fp_shadow_desc; the shared engine and Metal pass it), but
      rsx_live_draw.c called rsx_fp_decompile_buffered_ex, which takes no shadow state, so every lookup
      returned the raw stored depth (\~1.0) and the shader subtracted light where it should not.
    - get_pso builds the descriptors for sampled units (rsx_fp_shadow_desc_from_texture, as
      rsx_draw_engine.c does), hashes them into the PSO key and uses
      rsx_fp_decompile_buffered_shadow_ex. Raw sampling is kept where the compare cannot work: layouts
      the translator rejects (enabled=2), a compare unit read by TXB/TXL/TXD/TEXBEM/TXPBEM (translation
      fails -> retried raw), DEPTH16 and D24 textures not backed by a written zeta snapshot (the
      compare reads depth from .r of the R32F snapshot). Literal-constant mode (non-buffered) is
      unchanged. LD_SHADOW_COMPARE=0 = raw everywhere. LD_FORCE_GREEN now patches main's return.
    - Agent review (3 lenses + verify) found: Alt+Enter = START, auto-repeat, non-16:9 stretch, the
      TXB fallback, D16 / guest-memory D24, LD_FORCE_GREEN -- all handled above except the stretch.
    - Result: tutorial corridor (frame dumps, LD_SHADOW_COMPARE=0 vs default): the bright glow on the wall around the player becomes a proper darker shadow, floor shadow ahead of the player appears; 171 programs compile with _rsx_shadow7 (LESS). Final build: no [shadow] fallbacks or pso-fail in the tutorial or a Latria run (99.85% frames even, frames normal).
    - Repro: a save in the Nexus, DES_WARP_AT=130:8,1,10 (tutorial corridor), DES_GOD=1;
      LD_F12_CAPTURE + LD_CAPTURE_AT=\<frame> for per-draw captures, LD_HLSL_DUMP for the programs.
71. **Movies play: real cellSail + PAMF playback (2026-11-02, GitHub issues #4 black title screen and #11):**
    - Before: cellSail was a stub and every launcher sets PS3_NO_SAIL=1, so the player failed to create and
      the game skipped all six movies: ds_title (the logo drawing itself out of smoke on the title screen),
      ds_advertise (the attract film after the boot logos and on title idle), ds_oldtale, ds_opening,
      ds_goodending, ds_badending. The title screen stayed black where the logo should be (issue #4).
      Without PS3_NO_SAIL the stub never sent the events the game waits for and it hung on a black screen.
    - How the game drives it (ppu_recomp_089.cpp 5951-16042, wrapper ppu_recomp_056.cpp 52431-55473):
      MemAllocatorInitialize -> PlayerInitialize2 -> sound/graphics adapter init (callbacks: makeup, cleanup,
      formatChanged [, alloc, free]) -> SetParameter(0x19 = buffer release delay 2) -> FutureInitialize ->
      Boot (its CALL_COMPLETED(BOOT) handler calls FutureSet + ReplaceEventHandler) -> per movie
      CreateDescriptor("x-cell-fs://...pam") -> OpenStream -> on STREAM_OPENED: DescriptorGetStreamType (the
      RETURN value), CreateDatabase (= a CellPamfReader) + OpenEsVideo -> on ES_OPENED(video): PAMF reader
      queries (0x15 = any audio) + OpenEsAudio -> on ES_OPENED(audio) "ready" -> Start -> per frame
      GraphicsAdapterGetFrame (RGBA into the title's 4 buffers, texture remap 0xA993) + UpdateAvSync; its
      sound thread pulls SoundAdapterGetFrame. End: SOURCE_EOS, STATE 7, STATE 4 -> CloseStream -> teardown
      (Unsubscribe x9, adapter Finalize, PlayerFinalize). The game finalizes and re-creates the player for
      every movie. The wrapper is a state machine (handler table EBOOT 0x18716C0: 2 wait-open, 3 start,
      4 wait-finished, 5 close); its close (func_00FDBEC8) polls with no timeout until STREAM_CLOSED arrives.
    - New: libs/codec/sail_engine.c (reader thread: 64 KB reads -> sail_mpegps.c program-stream demux;
      decoder thread: vdec_mf.c = the Windows Media Foundation MPEG-2 decoder MFT -> I420 -> RGBA BT.709,
      ring of 6 frames; LPCM into a 4 s byte ring). cellSail.c rewritten: real state machine and events,
      futures, descriptors in guest memory, adapters keep their callbacks, frame buffers and PCM slots from
      the title's own allocator, movie clock = host QPC since Start (never guest time, so PS3_CLOCK_SCALE does
      not speed movies up), frames handed out when due (late ones dropped), PCM as f32 BE, end of stream once
      the pictures are out and the audio drained (or 1 s past the movie's end). cellPamf.c: readers bound to
      the header copy (pamf_reader_bind_host / unbind), SDK error codes and struct sizes, the 0x14/0x15
      wildcards, SetStreamWithTypeAndIndex / GetStreamTypeAndChannel. Movie paths resolve like cellFs
      (ppu_vfs_root + PS3_GAME fallback); sys_fs_translate_path gave .\USRDIR\movie\... (wrong root).
      mfplat + mfuuid linked. ppu_loader.cpp: ppu_guest_callers() = the whole guest call chain (debug).
    - Gotcha (the last bug): the game reads ONE event per poll, and its start routine (func_00FD8FB8) only
      calls cellSailPlayerStart when the state it has recorded is OPENED (4). ES_OPENED(audio) marks the movie
      ready, so it must come AFTER CALL_COMPLETED(OPEN_STREAM) + STATE_CHANGED(4); in the other order the game
      tried to start in state 3, skipped Start, judged the movie finished and closed it.
    - Agent review (4 areas + adversarial verify, 11 findings, 3 confirmed, all fixed): a skipped movie
      (PS3_SAIL_SKIP / no decoder) sent no STREAM_CLOSED, so the close loop hung; Initialize2 refused every
      title's player when no decoder was found (would break Midway/Tokyo Jungle's legacy path -- the player is
      now always created and only PAMF movies are skipped); end of stream cut the audio tail. Also fixed: the
      reader no longer waits forever if the decoder fails to open, GetUri writes through guest memory,
      INVALID_STATE = 0x80610702.
    - Kept: anything that is not a playable PAMF (other containers, no allocator) takes the old
      instant-open/instant-end path that Midway Arcade Origins and Tokyo Jungle rely on.
    - Switches: PS3_NO_SAIL=1 (skip all movies, the old behaviour), PS3_SAIL_SKIP=\<name,...>,
      PS3_SAIL_DECODER=none, PS3_SAIL_FORCE=\<host .pam> (tests), PS3_SAIL_PCM=s16, PS3_SAIL_AV_MS=\<n>,
      PS3_SAIL_LOG=1 (events, Open/CloseStream call chains, a line a second: frames shown/dropped, PCM
      buffered, sound pulls).
    - Result (sandbox, frame dumps + AUDIO_WAV): boot logos -> ds_advertise plays (picture right, captured
      mix vs the movie's own LPCM: envelope correlation 0.92); ENTER stops it -> ds_title draws the logo,
      the last frame stays up under PRESS START BUTTON, \~20 s later the attract film again (as on a PS3).
      Each other movie forced through the first slot for 75 s: opening 0.95, old tale 0.98, good ending
      0.82, bad ending 0.65 correlation, all programme audio (spectral flatness < 0.08), 0-1 frames dropped
      (17 in one run where the game itself ran at 29.7 fps: the movie keeps real time). 60 fps mode (200%
      guest clock): 30.0 movie fps, same flow. PS3_NO_SAIL=1, PS3_SAIL_SKIP=ds_advertise and
      PS3_SAIL_DECODER=none: movies skipped, no hang.
    - Launchers: movies on by default; `set DES_MOVIES=0` sets PS3_NO_SAIL=1 (skip them, the old
      behaviour). An inherited PS3_NO_SAIL is cleared.
    - Repro: PS3_SAIL_LOG=1, no PS3_NO_SAIL; past the auto-save notice the attract movie starts \~44 s in;
      ENTER skips it to the title. Audio check: AUDIO_WAV capture vs the movie's own LPCM track.
    - Follow-up (same day): at 50 and 60 fps the movie flashed black 2 game frames in 5 (50) or every other
      one (60). The game's player (func_00FDBB10) clears "frame this tick" (+0x7B4) on every poll and sets it
      only when cellSailGraphicsAdapterGetFrame succeeds; the movie is drawn only when it is set. At 30 fps a
      \~30 fps movie has a frame due almost every tick, so sparse frame dumps never caught it. Fix: GetFrame
      hands the last frame back again (same buffer and pts, new tag) while the movie runs and nothing new is
      due; Start clears it, close/Stop end it. Stats line: "repeats N". Result (LD_VIDEO on a 100 fps grid,
      per-frame luma): 50 fps 1390 of 3457 movie frames black -> 0; 60 fps -> 0; 30 fps 0 with 0 repeats
      (unchanged). The title logo still draws and holds under PRESS START BUTTON.
72. **Boletaria choppy on a Ryzen 7 5800X: the game's frame skip locked in (2026-11-02, recordings from a
    5800X + RTX 3070, 60 Hz):**
    - Symptom: tutorial and Nexus smooth, Boletarian Palace "super choppy" at 60 fps; unlimited better but uneven.
      In the Palace about 30 real pictures a second: a full frame, then 1-5 ms later a frame without its 3D
      scene (0-250 draws), over and over; one stretch in the unlimited log lasted 31 s. GPU waits tiny, so
      not a renderer API question (Vulkan would not help); the 5800X is \~1.4-1.6x slower per thread on the
      serial game -> HighGraphics -> SPU command dispatcher chain, which put Palace frames just over 18 ms.
    - The skip (found with a timer-caller count, then a log of HighGraphics' frame controller): func_000CBB70
      takes the time since the previous flip in guest timebase ticks as a percentage of 1/30 s (tb freq / 30 by
      a mulhdu with 0x8888888888888889). Over 109% it sets byte +0x24 of the frame controller (vtable 0x01855328,
      object at [[HighGraphics+4]+0x34]); while set it keeps skipping as long as two frames take over 210%.
      HighGraphics (func_00D1F188) asks vtable +0x2C (func_000CB7E8: returns 0 when +0x24 and +0x35 are set)
      at 0x00D1F59C and on 0 jumps past the scene draw (func_00D21528 at 0x00D1F694).
    - Why it locked in: PS3_CLOCK_SCALE=200 (fix 28) makes guest time run 2x, so 109% tripped at 18.3 ms of
      REAL time. On PS3 a scene-less frame saved GPU/SPU time; in the port it costs a whole step slot, so the
      next full frame's interval spans two slots (26-34 ms) and is late again: P(late | previous late) = 0.95.
      The adaptive step (fix 33) already keeps game speed right down to 30 fps, so the skip only made pairs.
    - Fix (PORT PATCH in ppu_recomp_015.cpp, des_skip_limit): both limits are scaled by ps3_clock_scale(), so
      the skip fires at the original 36 ms of real time in every mode (30 fps unchanged: clock 100).
      DES_FRAME_SKIP=0 never skips, =1 the lifted limits; "[des] frame skip: ..." says which.
    - DES_STALL_MS=\<n> (default 100, 0 = off; adaptive step in ppu_recomp_011.cpp): step intervals longer than
      that (shader compile, OS hiccup) stay out of the 24-step average, which now keeps intervals, not stamps.
      Before, a 770 ms stall in a recorded tutorial run was paid back at 3.1x speed for 0.3 s (step stuck at
      1/30); now the game freezes and resumes, as on PS3.
    - cellPad.c pad_now_ms: QPC instead of GetTickCount64 (\~15.6 ms ticks), so the 4 ms poll gate really is
      250 Hz. Above 60 fps \~40% of steps got no new pad report (a recorded unlimited log: 62.6 polls/s at 102
      steps/s). Sandbox at 100 steps/s: 99.7 polls/s, 0 steps without one.
    - perf_report.py catch-up count: light frame (< 40% of the previous frame's draws, previous >= 400) whose
      ready time (present minus pacing hold) is < 20 ms after the previous frame; stretch = a catch-up every
      2nd frame, timed from the log. The old count (whole-log median draws, 17 ms gap) also took menus and
      loading frames: three recorded runs 8625 -> 966, 2670 -> 919, 2233 (agrees with hand counts).
    - A/B (a save in the Palace torch hall, 60 fps mode, window 115-150 s of the present log;
      "full" = frames with >= 300 draws), pinned to 4 cores (DES_AFFINITY=FF0000) to
      stand in for the 5800X:  lifted skip 38.0 full frames/s, 58.7 presents/s, full-frame gap median 29.6 ms,
      sd 7.3, 55% over 25 ms  ->  new 51.0 full/s, 51.0 presents/s, median 19.3, sd 2.1, 2% over 25 ms; game
      time 0.99 both. Unpinned (7950X3D): 48.5 -> 53.1 full/s, gaps over 25 ms 20% -> 3%. LD_PRESENT_PACE 0.85
      vs 0 with the new limits: no difference (51.0 / 50.6 full/s), so the launchers keep it. Unlimited
      (480 Hz) + DES_HITCH_AT=118:600,130:400: 49 full/s, 0 catch-ups, step max 20.3 ms after the stalls
      (no 1/30 fast-forward), game time 0.96 for that window = the 1 s of stalls not paid back. Frames normal.
    - Not done: making DES_MAX_FPS a real frame cap (a refresh-rate cap would turn unlimited back into the
      60 fps mode); the dispatcher's per-command cost and a core plan for 8-core CPUs (next, if a 5800X still
      drops below 60 in the Palace).
    - Debug used (removed again): DES_TB_CALLERS (callers of the timer vtable 0x018796D0 +4/+8 per thread:
      HighGraphics reads it \~20 times a frame, profiling scopes) and DES_SKIP_LOG at 0x00D1F564.
73. **Keyboard dead with a controller connected; repo updates never applied (2026-11-03: no way past PRESS START
    BUTTON with mouse + keyboard; GitHub issue #8: AZERTY tested, not working):**
    - cellPad.c read the keyboard only when XInput slot 0 had no pad. A pad that was merely on, or a virtual one
      (Steam Input, DS4Windows/ViGEm, Parsec), made Enter = START and every key do nothing: stuck at PRESS START
      BUTTON with mouse + keyboard. Now pad_poll_keyboard runs after every XInput poll while the window has focus:
      no pad -> the keyboard is port 0 (as before); with a pad its buttons are ORed in (pressure 255), a stick the
      keys / mouse move replaces the pad's, triggers take the max. The souls layout captures the mouse only when
      there is no pad or the keyboard / mouse was used last (kb_last: a key or mouse button sets it, any pad input
      clears it), so a pad player's cursor stays free. Focus loss releases keys only when there is no pad.
      PAD_TEST_FAKE_PAD=1 (TEST) = port 0 is a connected idle pad. Default layout = pad_poll_keyboard_basic.
    - Sandbox (PAD_TEST_FAKE_PAD=1, PAD_KEY_SCRIPT E at 30-38 s, ENTER at 75 / 80 s): log "keyboard input on port 0
      (merged with the XInput pad)"; PRESS START BUTTON -> NEW GAME / LOAD GAME -> LOAD GAME (server notice).
    - Updates: SETUP.bat applied patches/ps3recomp-local.patch (step 3, mark deps/ps3recomp/.ds_patched) and
      patches/lifted-code.patch (step 5, mark port/.lifted) ONCE; a later SETUP said "already done" and BUILD.bat
      only compiled. So no pushed fix since the first setup reached anyone who updated (the AZERTY tester still had
      keys by letter: fix 69 was in the patch, never applied). setup/patch_sync.py (repo): the marks now hold the
      patch's sha256; on a change the runtime files the old patch touched (git status) go back to the commit and the
      new patch is applied in the checkout; the lifted code has the old patch reversed (the saved port/.lifted.patch,
      or for old setups the version from the checkout's git history whose reverse --check passes) and the new one
      applied. Files whose bytes end up the same get their old mtimes back, so ninja rebuilds only what changed.
      No match -> 'relift' (SETUP recompiles, a few minutes); HEAD moved -> step 3 from scratch. BUILD.bat runs the
      sync first (and says to run SETUP when it needs a relift). README: "Updating".
    - Update tests (scripted, on throwaway copies): installs at 1e51be0's and 5e9f3a7's patches
      with old-style marks -> only ppu_recomp_011/015 (lifted) or cellPad.c (runtime) rewritten, trees equal the new
      patch; again -> 'current'; hand-edited file -> 'relift'; moved ps3recomp HEAD -> set up again.
    - Agent review (2 areas + adversarial verify, 9 confirmed, 8 fixed): kb_last started at 1 (an idle pad player's
      cursor was captured from launch) -> 0; WASD / IJKL now count as keyboard use; the click that focuses the
      window, Alt+Tab's Tab and Alt+Enter with Alt let go first reached the game (R1 / R3 / START): pad_game_down
      ignores a key that was down when focus came back or while Alt / Win was held until it is released (replaces
      the Enter-only Alt check); focus loss without a pad releases triggers too (pad_host_release). patch_sync:
      the runtime update reverted everything that differed from the commit (user files too) -> only paths the old
      and new patch name, old version from the saved deps/ps3recomp/.ds_patched.patch or the history; a new lifted
      patch that does not fit -> 'relift' instead of an exit on every SETUP; the lifted mark holds the lift inputs
      (commit, LIFT_ARGS, SPURS_JOBS, lift_spurs_jobs.py hash: setup.lift_inputs) -> relift when they change; the
      history pick takes, of all versions that reverse cleanly, the one whose +/- lines contain the others'
      (comparing whole hunks failed: context shifts between versions). Not fixed: a poll publishes port 0 in two
      steps (XInput, then the keys), so a reader can see one report without the keys -- the XInput poll already
      wrote field by field. Extra tests: inputs changed -> relift; new patch broken -> relift, files unchanged;
      a stray file + an edited README in deps/ps3recomp survive a runtime update; 99feea3 -> 1 file.
    - Gotcha: with core.autocrlf=true, git apply writes CRLF even outside a repository, so port/ files are CRLF after
      step 5 on most PCs (compiles the same; compare ignoring CR).
74. **Higher internal resolution + the swap chain follows the window (2026-11-03, GitHub #14/#15):**
    - DES_RES_SCALE=<2..4> (or LD_RES_SCALE) renders the game's targets at that multiple; default 1. Fixed at
      startup. Measured (Palace torch hall, 60 fps mode, 7950X3D): 1x and 2x both 59 fps, 0 catch-ups, game
      time right, brightness equal (frame mean 31.6 vs 31.6); full-frame gap sd 1.2 -> 3.4 ms (>25 ms 0.2% ->
      0.6%). 2x is visibly sharper (hair, face, edges).
    - rsx_live_draw.c: surface_t / zdepth_t keep the GUEST w/h (cache key, texture-alias size match, swin,
      surface_containing, write-back, every guest comparison) and gain sc; the D3D12 resources are w*sc x h*sc
      (LD_HW/LD_HH). ld_surface_scale: targets from 128x128 up inside the canvas get S; bigger than the canvas
      (2048 shadow map + its dummy colour target) only with LD_RES_SCALE_SHADOW=1; under 128 stay 1x (the
      16x16 / 64x64 FP32 luminance results written back to guest memory, fix 21; write-back also skips sc!=1).
      Zetas scale by their canvas-padded backing. First rule (>= half the canvas) thrashed: zeta 0xB50000 is
      bound by the 1280x720 scene AND by four 128x128 passes (logged "live new #0" on every switch) -> 128 rule.
      The 64x64 / 16x16 luminance passes still bind the 2x zeta 0x0 at 1x ("[res-scale] colour ... drawn with
      zeta" logged); they do not depth-test (review checked the captured state).
    - Draw: host viewport = clip*tsc, the NDC transform stays over guest pixels, scissor *aa*tsc. Blits:
      same-scale copies multiply their boxes; across scales ld_scaled_blit (guest units both sides now, the
      destination multiplied inside). Occlusion: each query's count divided by its target's sc^2, rounded up
      (flares stay at native brightness, fix 38). get_pso: programs reading WPOS on a scaled target get
      rsx_fp_apply_wpos_grid; UNNORM depth compares on a scaled snapshot get coordinate*(sc/size) -- both only
      in the key when > 1, so 1x keys and the disk shader cache are unchanged. Frame dumps / LD_VIDEO at host
      size (LD_VIDEO over 4096 wide: ffmpeg scales to 2160 lines for NVENC). Movie caption overlay skips scaled
      surfaces. Legacy DSV slot 0 at canvas*S.
    - Present: ld_swap_follow_window() -- the swap chain was fixed at 1280x720 and DXGI stretched it to any window
      or borderless fullscreen (aspect too), which also threw a higher resolution away. Now a client size stable
      for 3 presents waits for the GPU and ResizeBuffers; a surface of another size than the back buffer is drawn
      letterboxed at its own aspect (black bars): box filter (ld_downsample_to) when the host size is an exact
      multiple, bilinear (ld_present_bilinear) otherwise; same size = the old CopyResource. LD_SWAP_RESIZE=0 =
      old. Checked with back-buffer dumps (TEST LD_TEST_CLIENT=\<w>x\<h>, LD_BB_DUMP=\<ppm> + LD_BB_DUMP_AT=\<frame>):
      2x in 1720x720 = 1280x720 box + bars, 2x / 1x in 1920x1080 = bilinear, full window.
    - Agent reviews: map (5 readers + critic) before; after, 3 lenses + verify: 7 real
      (zeta size merged across scales -> 4096^2 + rebuilds; UNNORM shadow compare used host GetDimensions; WPOS
      patch only in the buffered branch; movie overlay copy; LD_VIDEO over NVENC width; duplicate), all fixed;
      7 refuted (descriptor ring, VRAM growth -- the table fills with 16x16 targets first --, 1x behaviour).
    - Not done: DLSS/FSR (no motion vectors in a PS3 game; the GPU is idle anyway, supersampling is better here);
      a launcher option (next: the launcher replacing the .bat files).
75. **DemonsSoulsLauncher.exe: one window instead of ten .bat files (2026-11-03, GitHub #3/#17):**
    - project/launcher/launcher.cpp: plain Win32 + GDI+ (the banner is the user's own game\PS3_GAME\ICON0.PNG,
      none ships), no runtime. Its own CMake target (project/launcher/CMakeLists.txt, added by the main project
      on Windows hosts only, not the Linux cross build); a ninja target copies it next to PLAY.bat on every
      build (copy_to_root.cmake: an open launcher locks the exe -> warning, the build goes on).
    - It does not reimplement PLAY.bat: it sets DES_FPS / DES_RES_SCALE / LD_RES_SCALE_SHADOW / DES_GAME /
      DES_FULLSCREEN / DES_MOVIES / DES_GOD / DES_RECORD / LD_TEX_DUMP / PAD_KEYS_BY_LETTER / DES_AFFINITY
      (every one set or cleared, LD_RES_SCALE cleared since it wins over DES_RES_SCALE), then the "Extra
      settings" NAME=value pairs, then runs PLAY.bat hidden (cmd /d /c, CREATE_NO_WINDOW). DES_LAUNCHER=1 makes
      PLAY.bat skip its three `pause`s; a non-zero exit comes back through cmd and the launcher offers
      REPORT.bat. launcher.ini in the port folder; `--play` = start with the saved settings, no window.
    - The fps hint repeats PLAY.bat's vsync rule (refresh or refresh+1 a multiple of N) using
      EnumDisplaySettings (100 Hz where PLAY.bat's CIM query says 99; both pass the 95-105 test).
    - Check for updates: git fetch + rev-list --count HEAD..@{u} (hidden, GIT_TERMINAL_PROMPT=0), the new
      commits' subjects in the question; on yes git pull --ff-only + BUILD.bat from a script in %TEMP% (the build replaces the running exe), which
      reopens the launcher; a ZIP copy (no .git) only rebuilds. Full paths in that script: with
      NoDefaultCurrentDirectoryInExePath set, `call BUILD.bat` was "not recognized" in a test.
    - Tested on a scratch copy with a fake DemonsSoulsRecomp.exe that writes its path, args and environment:
      defaults (auto -> 50 on the 100 Hz screen, same variables PLAY.bat sets), every option flipped (custom 72
      -> 144 Hz vblank, clock 200, DES_MAX_FPS 72; stale LD_RES_SCALE=3 / DES_GOD=0 in the parent environment
      overridden), fake crash (exit 3) -> report prompt, Update against a local bare remote + fake BUILD.bat,
      locked-copy build. The .bat files are unchanged apart from the pauses.
    - Agent review (4 lenses + one refuter per finding): 7 real, all fixed, 1 refuted (the fps hint's refresh
      source). Fixed: Update while the game ran (rebuild fails on the locked exe; the button is now off while
      playing); git fetch on the UI thread with a timeout that could never fire (blocking pipe read before the
      wait) -> check on its own thread, git in a kill-on-close job, GCM_INTERACTIVE=never,
      GIT_HTTP_LOW_SPEED_LIMIT/TIME 1000/20 (stalled server test: answer after 20 s, window responsive);
      extra settings stayed in the launcher's own environment for later runs -> PLAY.bat now gets its own
      block (CREATE_UNICODE_ENVIRONMENT), the launcher's is never changed; an empty Custom box ran the old
      rate; the build-tree copy (port\build_opt\launcher) could not find PLAY.bat (3 levels up, needs 4); a
      failed BUILD.bat after git pull left "you have the newest version" -> update_pending.txt, removed by the
      script after a good build (or ignored once the exe is newer), makes the button offer the build again;
      DS_XWIN=1 Windows builds skipped the launcher (CMAKE_CROSSCOMPILING) -> gate on CMAKE_HOST_WIN32.
75. **Low-end CPUs: the heavy Palace spot profiled; usleep no longer spins; crash-proof stack sampler
    (2026-11-03, a 5800X + RTX 3070 recording: Palace mostly 59.9 fps, two heavy spots \~52):**
    - The recording: fix 72 works on the 5800X (catch-ups 10 in 4.4 min, 100-230 s 99.92% even); around marks 2/3
      (area 2 block 0, -96,57,-61 / -88,59,-62) 743 draws/frame, render CPU 7-10 ms, HighGraphics 52-81% of a core,
      frames \~19 ms. Repro: a Palace save, DES_TELEPORT_AT=135:-88.37,59.50,-62.08, two 0.35 s L presses: 773 draws, render 8.5 ms. HighGraphics at that view: 77% (5800X) vs 50% (7950X3D),
      render thread 50% vs 45% -> HighGraphics (lifted game code) is what limits the 5800X there. Pinned to 2 cores
      (DES_AFFINITY=0F0000) a 7950X3D runs the spot at \~43 fps with the CPU saturated (380% of 400) = low-end stand-in.
    - Profile (DES_PERF_STACK_EVERY=2, symbolised self/inclusive counts): no single hot spot.
      HighGraphics: half in sys_semaphore_wait; func_00D21528 (scene) -> func_000F88E0 (SPU job-queue writer: 16-byte
      entries into a ring an SPU job reads, usleep(30) while full -- 2.5% here) \~18%; the VM_WRITE_COH lock + notify
      + fence for stores to SPU-reserved lines \~7% of samples (\~15% of its busy time); 80% of its lifted time is
      already in the -O2 units. Render thread: busy \~50% at 773 draws, spread (fifo 42% incl., sink_end 31%, get_pso
      5%, vertex fetch 5%, texture hashing 4%, the 8 KB constant memcpy per draw \~1%). synth2: 42% waiting, the
      resampler loop spu_0010 func_00001090/1120 \~26%, x8 fa/fm slow lanes 8%.
    - sys_timer_usleep (sys_timer.c): waits under 1 ms were busy-waited (QPC + SwitchToThread). MOStreamingThread
      polls usleep(\~800 us) 640x a second -> 52% of a core, all run long (PS3_POLLTOP: tid 18 lr 0x00D64EC4). Now
      waits >= PS3_USLEEP_SPIN_US (default 200) sleep on a per-thread high-resolution waitable timer (Windows 10
      1803+; one per thread, closed when the guest thread ends; the >= 1 ms path reuses it instead of creating one
      per call); shorter waits still spin (HighGraphics' 30 us ring wait). PS3_USLEEP_SPIN_US=1000 = old timing
      everywhere (plain timer). A/B at 2 cores (two rounds each): 44.8/42.0 old vs 42.5/44.8 new fps -- same; worst
      frame 89/106 -> 54/55 ms, 99th pct 36-44 -> 30-37 ms. At 2 cores the spin had throttled itself (8%); on CPUs
      with idle cores it frees \~half a core (and the hyperthread sibling it shared).
    - Stack sampler (rsx_live_draw.c perf_sample): sampling an SPU group thread (synth2) crashed the game inside ntdll
      (unwinding lifted SPU frames without unwind data through a garbage stack pointer), and unwinding while the
      thread is suspended can block on an ntdll lock it holds. Now: suspend, read the stack range from the TEB,
      copy up to 64 KB of the stack, resume, unwind the copy (Rsp/Rbp rebased, bounded to the copy, __try/__except).
      Slot 0 is reserved for main (the old shuffle raced a thread registering at the same moment). SPU group threads
      can be named in DES_PERF_STACK_THREADS (lv2_register.c; "spu__synth2_Group:0" -- spaces match '_'). Short-lived
      "spu job" threads are not hooked (a slot per dispatch).
    - Agent review (2 areas + verify): 6 real, all fixed (MinGW TLS, SPIN_US=1000 not fully old, handle leak per
      thread, unwinder deadlock, TEB read race, slot-0 race); 2 refuted.
    - Next (measuring on a 5800X): native synth2 resampler loop, cheaper VM_WRITE_COH,
      per-draw renderer costs, -O2 for the remaining hot -O1 units.
76. **Straight into offline play: no "Cannot connect (009)" / "Start the game in Offline Mode" boxes
    (2026-11-03, GitHub issue #5):**
    - NEW GAME and LOAD GAME build a login task (func_0019AFE8; state +0x8, handler table of 28 states filled by
      func_001993F0, message to show at +0x64). State 0 (func_00197890) asks func_0052BD50(*netmgr) for the
      "network connected" byte (net singleton +0x69), always 0 here -> +0x64 = 0xC546 (msg 50502 "Cannot connect to the
      Demon's Souls server ... (009)"), state 0x10 (func_00199C00: func_0020DC58(0) = online-mode byte 0, the box,
      func_0052B260(*netmgr) = net session shut down) -> 0x11 (func_00199B88: 0xC545 = 50501 "Start the game in
      Offline Mode") -> 0x13 -> 0x1B -> -1. Messages from MSG/NA_ENGLISH/menu.msgbnd entry 78 (FMG v1 BE); every ID is
      loaded as li 0 + ori 0xC5xx. The game's own automatic-offline route (state 1 -> C549 -> 0x13) does the same
      teardown without the 009 box.
    - PORT PATCH (ppu_recomp_018.cpp func_00197890, loc_001978F0): with no network it does func_0020DC58(0) +
      func_0052B260(*netmgr), +0x64 = -1, state 0x13 -- the two boxes' side effects without the boxes. Log once
      "[des] auto-offline: ...". DES_AUTO_OFFLINE=0 = the prompts again. HLE answers were not changed: reporting a
      connection sends the game down sign-in / server login, which still ends in the Offline Mode box.
    - Checked (sandbox, frame dumps): LOAD GAME -> Profile List directly; NEW GAME -> Create Profile path (with 4
      profiles: "Profile slots full", the normal box); a save loads into the Palace (heavy75 flow); DES_AUTO_OFFLINE=0
      -> the 009 box. Old test PAD_SCRIPTs that pressed Cross for these boxes now press it in the world (harmless in
      the runs so far; retime if one matters).
    - Found with an agent workflow (message IDs from the FMGs + the login state machine).
77. **Heavy Palace spot 49 -> 59.4 fps on a 5800X: the SPU dispatcher's per-command runtime cost (2026-11-03,
    measured on the 5800X + RTX 3070, 60 Hz):**
    - Repro (sandbox on that PC: a copy of a Palace save, menus by PAD_KEY_SCRIPT, DES_TELEPORT_AT=175:-88.37,59.50,-62.08,
      then ONE J (camera left) press -- 764 draws, render 10.3 ms): 47-50 fps with fix 75, HighGraphics 78-80%.
    - Profile: HighGraphics' own work is only \~40% of the frame. 37.5% of its stack samples are sys_timer_usleep from
      one site, func_00ACAFA8's loop at 0x00ACB098: it writes command 0x9023 into the SpursTaskCommandDispatcher's
      ring (func_00011720) and polls usleep(30) until the SPU sets the done word (r26) -- i.e. HighGraphics waits for
      the dispatcher (SPU image 1, one "spu job" host thread at 100%). The in-game sampler skips "spu job" threads, so
      the dispatcher was sampled from outside (scratchpad ripsample.cs: suspend / GetThreadContext RIP at \~1 kHz,
      QPC-stamped and joined to HighGraphics' samples): while HighGraphics waits, the dispatcher is 35% lifted code and
      \~60% runtime -- spu_wrch 11.6, mfc_do_transfer 8.4, mfc_submit 8.2, ppu_resv_break_line 6.6, coh notify 3.9,
      taskset_is_down 2.2, mfc_for 1.7, overlay / gcm / lockguard / atom-trace / lockstep hooks \~1 each.
      SPU_MFC_STATS: that one thread issues \~6.8 M MFC commands/s (PUT 1.43 M \~41 B, GET 1.6 M \~132 B, GETLLAR 2.43 M,
      PUTLLC 1.36 M) -- \~150 ns each, so per-command overhead is the frame rate. (synth2, the HighGraphics store path
      and the renderer are not on this path; the renderer idles 40% at this spot.)
    - Fix (runtime only, exact with every switch unset AND set; workflow: 4 readers + synthesis, 3 implementers on
      disjoint files, 2 review lenses + verify: 0 findings):
      - spu_dma.h: the \~40 env-gated diagnostics in mfc_submit / mfc_do_transfer / mfc_run_list moved verbatim into
        noinline helpers called at their original points under one lazily read flag (mfc_diag_init: any of the
        switches set); functional code (LAX, DSP_IMAGE_EA, LBP skip, s_desc_ea, CRI, repeat detector, barrier return,
        wws batch) stays inline. mfc_ea_range_committed: page test inline, VirtualQuery miss out of line.
        Reserved-line tests inline (spu_coh_line_reserved_now, compiler fence + relaxed loads, re-read each time);
        a single-line reserved PUT calls notify_write_except directly. Overlay / lockguard calls gated by header
        globals g_spu_ovl_gate / g_spu_lockguard_gate (selectany, 1 = call). POISON scan only while it can still print.
      - spu_channels.c: spu_wrch / spu_mfc_atomic diagnostics into cold helpers behind s_wrch_diag (frame 0x588 ->
        0x138); mfc_for inline cache check + noinline slow path; yz_lockstep_tick / spu_taskset_line_committed /
        spu_atom_trace called only when their switch or state needs them; spu_lockguard_check closes its gate once
        SPU_LOCKGUARD is known unset; the overlay gate closes while no overlay source exists and SPU_DUMP_OVL is off,
        and registration reopens it before (and re-checks after) the count grows; g_spu_putllc_count++ dropped (never
        read). spu_workload.c: spu_taskset_is_down memoised per thread with a generation bumped on shutdown / revive.
      - spu_coherency.c: SPU_COH_STATS block cold; walk counters only under it; s_coh_from_ppu global -> parameter;
        lock-line lock fast path = one xchg, the spin + QPC wait accounting (SPU_JOB_STATS only) out of line.
      - CMakeLists.txt: spu_channels.c / spu_coherency.c built /GS- (as the lifted SPU code).
    - A/B at the spot, back to back (B C B C): 49.0 / 50.2 -> 59.4 / 59.4 fps (the 60 cap), frame median 19.9 / 19.5 ->
      16.7 / 16.6 ms, p99 30.4 / 27.9 -> 23.7 / 23.4, frames over 25 ms per minute 121 / 88 -> 14 / 16; HighGraphics
      79 / 78 -> 57 / 55%; game time 1.002; 99.1% of frames held one refresh. Safety: Palace -> DES_WARP_AT 4,0
      (Latria load, SPU zlib) -> walk / attacks / roll / block / pans: 59.4 fps, game time 0.997, no new errors
      (same watchdog boot dumps as before). test_spu_coherency: 195 passed, 0 failed; test_mfc_resume_elements OK.
      Most other SPU/SPURS fixture tests are POSIX-only and skip on Windows; test_spu_drain_launch fails to link on
      Windows before and after (lv2_spu_receive_event).
    - Also tried: one logical CPU per core (DES_AFFINITY=5555) -- 49.9 / 48.7 vs 50.0 / 51.3 fps, within noise; left off.
    - Next: the reserve_addr / reserve_value fields on their own cache line in ppu_context (ppu_resv_break_line, 6.6%
      of the dispatcher, reads every PPU context's line -- needs the lifter template + both struct copies + a relift);
      a fast path for plain small PUT / GET in mfc_submit.
78. **Real mouse look; the cursor no longer locked to the window (2026-11-03, GitHub #6 / #13 / #18):**
    - Before: the mouse was read every 4 ms poll (cursor offset from the window centre, recentred) and became that
      poll's right-stick deflection. The game takes one report a frame, so it saw only the last poll's slice (jitter,
      most movement lost); the stick then goes through the game's 0.37 RADIAL deadzone (func_001C3000:
      clamp((m - 0.37) * 1.7241, 0, 1)) and tops out at RotSpeed -- small moves vanished, big ones capped. And the
      cursor was captured whenever the window had focus.
    - Camera (agent trace + pin): the player camera is ChrExFollowCam, update func_00119670 (ppu_recomp_016.cpp):
      pitch at cam+0x130, yaw at +0x134, += stick * RotSpeed (+0x1E8/+0x1EC) * dt at loc_0011C7D8, 2 pi wrap,
      pitch clamp [cam+0x1D4, cam+0x1D0] (-0.698 .. 1.222 rad). Stick comes from PadManipulator +0x40 (func_0030F7A0:
      pitch = func_001B6B40, yaw = func_001B6A80, signs from the invert options opt+0x2B / +0x2A).
    - PORT PATCH (016): des_mouse_look_apply at loc_0011C7D8 adds the mouse counts since the last frame straight to
      the stored angles (PAD_MOUSE_LOOK_SENS rad per count, default 0.0012; signs = the game's invert options, so the
      mouse turns like the stick for that player; pitch clamped to the game's limits first -- a big step could wrap
      through +-pi). A mouse frame counts as hand control (loc_0011C8DC) so pitch does not drift back. Lock-on, aim,
      menus and cutscenes never reach that label.
    - cellPad.c: raw counts from WM_INPUT (rsx_null_backend.c RegisterRawInputDevices; no pointer acceleration)
      accumulate; the camera takes them each frame (ps3_host_mouse_look_take); otherwise, at the next fresh report,
      they become right-stick deflection in THAT packet (not the shared state): magnitude 0.37 + 0.58 |v| (cancels
      the radial deadzone), |v| = counts * PAD_MOUSE_SENS (default 0.04) capped 0.97, rest carried -- lock-on target
      switching by flick and bow aim keep working. Ownership counted in reports (the camera took them since the
      last report), not time. Capture: a click into the game window (that click is swallowed, also when the window
      already had focus), F1 toggles, leaving the window or using the pad releases; captured = hidden cursor
      (WM_SETCURSOR) and ClipCursor to the client area. Cursor-delta fallback without WM_INPUT (no jump on the
      capturing poll). PAD_MOUSE_LOOK=0 = stick only; PAD_MOUSE=0 = no mouse.
    - Sandbox (PAD_TEST_MOUSE="\<s>:\<dx>,\<dy>:\<dur>;..." TEST counts per poll; DES_MLOOK_LOG=1 angles per 15 mouse
      frames, =2 every free-camera frame): 3 counts/frame -> 0.054 rad per 15 frames exactly; dy -30 for 1 s ->
      pitch stops at 1.2217; directions = the stick's (this save has both invert options set).
    - Agent review (2 areas + verify): 8 real, all fixed (capturing click leaked one R1 frame; stick span 0.63 vs
      the game's 0.58 + cap margin; test hook touched the real cursor; first-capture jump in the fallback; packet vs
      shared state race; PAD_ALWAYS_CHANGE path; pitch flip on big steps; time-based ownership); 4 refuted.
    - Follow-up (same day, first real-mouse test): the mouse turned opposite to the stick on both axes -- the
      sign was the wrong way round for the invert option bytes (sandbox, both options set: stick right raised yaw,
      mouse +dx lowered it; stick down raised pitch, mouse +dy lowered it). Now +1 with the option byte set, -1
      unset, measured equal to the stick on both axes (mouse down raises pitch, up lowers it, right = stick right).
    - Esc destroyed the game window WITHOUT the 3 s exit guard (only WM_CLOSE armed it), so the game ran on with
      no window and its sound playing -- what pressing Esc to free the mouse did. Esc now releases the mouse (null
      and D3D12 windows; the X / Alt+F4 quit), WM_DESTROY arms the guard however the window goes, and the guard
      thread starts before its log line (stderr is block-buffered: a killed process loses the tail of the log).
      Sandbox: Esc -> still presenting 30 s later; X -> gone in 3 s. Agent review (3 areas + verify): 2 real,
      fixed (the pad thread could clip the cursor again right after an Esc release from the window thread -- it
      re-checks after ClipCursor; the D3D12 fallback window's Esc still quit), signs confirmed.
79. **Linux perf logs were half blind; sleep precision in the log (2026-11-03, Ubuntu 24.04 + Proton, i7 Haswell
    4c/8t + GTX 980, tutorial):**
    - The two Ubuntu recordings: 57.5 / 57.8 fps average in 60 fps mode, median frame 16.7 ms, game speed right;
      35-42 hitches a minute, nearly all one missed refresh (27-35 ms). Present returns in \~7 us (vkd3d-proton
      presents on its own thread) and the GPU wait is 1-4 ms even on slow frames, and slow frames draw more
      (median 291 vs 204 draws): CPU-bound, not GPU / vsync. 113 of 130 HighGraphics stack samples in late steps
      are one chain (runtime usleep -> syscall -> thunk -> one lifted caller): the same shape as fix 77's
      HighGraphics usleep(30) poll on the SPU dispatcher. The 450-550 ms hitches are first-time shader builds.
    - But every "thr" line read 0 and there was no render / step CPU: Wine's QueryThreadCycleTime /
      QueryProcessCycleTime are stubs (0). rsx_live_draw.c now falls back to GetThreadTimes / GetProcessTimes
      when the process cycle counter reads 0 (100 ns units at scheduler-tick resolution: right for the 1 s
      lines, coarse per frame); "info cpu_clock cycles|thread_times" says which, "info host windows|wine \<ver>"
      the host. LD_PERF_CPU_TIMES=1 (TEST) forces the fallback on Windows: the same sandbox spot read
      spu_job 103 / synth2 52 / HighGraphics 50 by cycles and 101-108 / 53-55 / 49-51 by thread times.
    - Wine's waitable timers go through wineserver and may be \~1 ms coarse, which would stretch every
      0.2-1 ms usleep. Now measured: sys_timer.c counts the sleeps taken (timer / Sleep path), microseconds asked
      and microseconds past the deadline; once a second "slp \<sleeps> \<us asked> \<us late> <1 ms+ late>" in the
      perf log, summarised by tools/perf_report.py. Windows baseline (5950X sandbox, 50 fps): \~1000 sleeps/s,
      7.0 ms asked on average, 0.26-0.28 ms late on average, 0.5% 1 ms or more late. Next: the same tutorial
      route recorded on the Ubuntu box, then act on what it shows.
      Agent review (2 areas + verify): 5 real, fixed -- per-frame / per-step CPU are not read under the
      times clock (10 ms ticks are noise per frame, and each read was a wineserver round trip under the log
      lock): 0 in the log and "not measured" in the report, which also treats all-zero older Linux logs so;
      the first slp line counted all of start-up (cleared when the perf thread starts); a failed / 0 thread
      read wrapped into an absurd %; threads that never used a tick were never dropped from the table.
80. **In-engine cutscenes moved in pairs at 60 fps: the camera picked the nearest of its 30 Hz keys (2026-11-03,
    report: the tutorial's opening, the knight walking through the black void, "frame drops / low framerate"):**
    - Not dropped frames: in the sandbox (60 fps mode) the cutscene presents held 60/s with no long frames. But the
      picture moved in pairs. Measured from an LD_VIDEO capture: per second, the median frame-to-frame change on even
      vs odd frames; ratio > 2 in 19 of 59 s of the tutorial opening (remo scn080000) and in 56 of 64 s of the Nexus
      intro; gameplay sits at 1.0-1.5.
    - Cause (lifted code; the same finding as JonathanDC64/DemonsSoulsRecomp, MIT, its docs/40 and docs/62): the remo
      clock is the step dt (func_00612300: dt * PlayRate; func_005FD730: cut+0x1C += it), and characters (Havok, linear
      between frames) and the FOV (Hermite) are sampled at that fractional time. The camera track sampler
      func_005F71D0 (func_005FD730 -> func_00615208 -> func_00614DE8 -> here) finds the keys either side of t (keys are
      baked one per 1/30 s: time = frame / 30), puts the fraction in f10 (s) and their gap in f11, copies both keys of
      each channel to its stack and then loads the earlier when s < 0.5, else the later. At 30 fps t lands on keys; at
      60 every other frame is half way, so the camera moved 30 times a second while the characters moved 60.
    - PORT PATCH (ppu_recomp_040.cpp): des_cut_decide at 0x005F7254 (once a call, before the loads) and des_cut_blend
      after the position (v4: earlier r1+0xA0, later +0xB0), rotation (v12: +0xD0 / +0xA0, before the code's own
      2 pi wrap) and scale (v2: +0x70 / +0xA0) loads. Blended by s when t is strictly between keys one frame apart;
      rotation the short way round. The nearest key stays (as lifted) for keys further apart (holds), a step that
      moves over 2 m, turns over 0.5 rad or changes scale over 0.25 (a shot change inside one track), an unset index,
      or a register holding neither key. A turn over 0.5 rad whose other Euler set is within 0.5 rad is a flip, not a
      turn: the camera matrix is R = Rx(x) Rz(z) Ry(y) (row vectors, 0x00054D48), so (x + pi, y + pi, pi - z) is the
      same rotation, and the blend goes to that set. DES_CUT_BLEND=0 = the lifted nearest key; DES_CUT_LOG=1 counts.
    - Result: tutorial opening 19 of 59 paired seconds -> 0 of 49 (and 0 of 42 on the final build: 2579 presents in
      43 s, none over 30 ms); Nexus intro 56 of 64 -> 0 of 64 (DES_CUT_BLEND=0 vs on, same build). DES_CUT_LOG:
      tutorial 2000 calls between keys, 1998 blended (2 Euler flips), 2 jumps kept (6.9 m and 7.1 m: real shot
      changes); Nexus 3000, 2994 blended (5 flips), 6 jumps kept. Game time 1.000; frame dumps show the same shots and
      framing. 30 fps: steps 30.0, game time 1.000; the cut clock sits a little off the keys there too, so 999 of
      1000 calls blend (sub-frame), 1 jump kept.
    - Agent review (3 lenses + adversarial verify): no correctness defects; 3 low findings about hypothetical track
      data (shot changes under the limits, scale steps) refuted; the scale-change guard was added anyway.
    - Not changed: the pre-rendered movies (cellSail, fix 71) are 30 fps MPEG-2 by nature.
81. **A folder updated but not rebuilt; the real internal resolution in the title; release downloads with the
    launcher (2026-11-03, GitHub #4 and #19):**
    - #4 (Ryzen 5600X + RX 6600: a black screen at the title that never moves on, "draws: 4", 50-60 fps): the
      folder had no DemonsSoulsLauncher.exe, which SETUP.bat / BUILD.bat build. So a newer ZIP had been unpacked
      over the folder and the game was never rebuilt: the OLD exe (before fix 71, cellSail a stub) ran with the
      NEW PLAY.bat, which turns movies on -- the stub never sends the events the game waits for, which fix 71
      recorded as a black screen forever.
    - PLAY.bat now checks for that. A successful full build (setup/build.py finish, not "BUILD.bat \<target>")
      leaves copies of the patches it was made from in port/build_opt/built/; PLAY.bat's :stale compares them with
      patches/. Different or missing (a build from before this, or a rebuild that failed or was stopped) = not
      rebuilt: run directly it runs BUILD.bat first (no question; an up-to-date folder starts at once); from the
      launcher (no window) it runs BUILD.bat in a window of its own and WAITS (start /wait: the launcher keeps Play greyed out meanwhile; the
      window closes by itself after a good build and stays open on an error), then starts the game if the
      build is now current, else exits 1. PS3_REQUIRE_AVX2 is decided again after it (a rebuild may
      switch to the plain build). gotos, not ( ) blocks: a ")" in the folder's path would end a block. Not the
      copies patch_sync keeps (deps/ps3recomp/.ds_patched.patch, port/.lifted.patch): those are written when a
      patch is applied, before the compile, so a failed rebuild would have looked current (review finding).
    - Tested in a stand-in folder "t (x86) dir" (fake exe, a fake BUILD.bat doing what build.py does): current ->
      plays; built from old patches -> builds, plays, the next run is current; no record -> builds; build fails
      -> no game, tries again next time; launcher + stale -> build window, then the game;
      launcher + failing build -> no game, exit 1. (PLAY.bat as a whole does not survive a "&" in the folder's
      path -- it was already so; the README asks for a plain path.)
    - End-to-end test (a separate install: v6cd6887 set up from the disc, the v2026.11.03.4 release ZIP copied
      over it, its launcher started, Play pressed): the rebuild window came up but BUILD.bat failed with
      "ninja: error: manifest 'build.ninja' still dirty after 100 tries". ZIP times carry no time zone; the
      release job (and GitHub's own "Download ZIP") store UTC, so west of UTC every unpacked file is dated hours
      in the FUTURE (here 22:46 at 15:56, UTC-7) and CMake re-runs itself forever. Fixed twice: the release
      job writes every entry a day back (unix modes kept: linux/*.sh stay executable), and setup/build.py
      fix_future_times() dates any repo file more than 2 minutes in the future "now" before configuring (also
      covers Code-button ZIPs and the releases already out).
    - GitHub report: "No Python at ...\Python312\python.exe" from BUILD.bat -- the Python that made .venv was
      removed or upgraded. SETUP.bat now tests .venv and makes it again when broken; BUILD.bat does the same
      itself (py -3 / python >= 3.10, then pip install -r setup/requirements.txt) and only then builds.
    - Review (2 lenses + adversarial verify): 5 confirmed, all fixed -- the release job's out/ folder never
      created (no launcher would have been attached), the copies written before the compile, a second Play
      during the launcher's rebuild, AVX2 decided before the rebuild, CALL and a "^" / "%" in the path (CALL
      kept: rare, and & / ( ) in quotes are fine); 4 refuted.
    - #19 ("resolution changes do nothing", the title always 1280x720): works in the sandbox. Palace, 4x, a
      3840-wide window: the presented surface is 5120x2880 and the screen clearly sharper than 1x (hair, jacket,
      sword); character creation too (face, armour, text). The reporter's crops step in 3-pixel stairs on a 4K
      screen = a 1280x720 picture upscaled, so that run was at 1x (started without the launcher, or a build that
      did not take the update -- not confirmed). The title gave the game's framebuffer size only; with a scale it
      now reads "1280x720 x4 = 5120x2880" (rsx_live_draw_get_res_scale, rsx_null_backend.c). The perf log's info
      line also lists DES_RES_SCALE, LD_RES_SCALE, LD_RES_SCALE_SHADOW, DES_FULLSCREEN, DES_MOVIES and DES_CUT_BLEND
      (ppu_recomp_011.cpp), so a report shows the setting.
    - Releases: GitHub Releases (first v2026.11.03). .github/workflows/release.yml, on a published release or by
      hand for a tag: builds DemonsSoulsLauncher.exe on windows-2022 with the static C runtime (dumpbin: only
      system DLLs, or the job fails) and attaches DemonsSoulsRecomp-\<tag>.zip (git archive of the tag + the
      launcher at its top level; game-file extensions refused). The same build here imports COMCTL32 / gdiplus / SHELL32 /
      USER32 / GDI32 / KERNEL32 only and holds no paths from the building PC.
82. **Nothing to install: SETUP downloads a portable Python, Git, compiler and RPCS3 (2026-11-03, GitHub report
    "Python is installed, but launcher cant read it" -- "pre-compile all executables to not rely on Python or
    Visual Code"):**
    - The game exe itself cannot be shipped (it is recompiled game code), so everything else comes without an
      installer or administrator rights, into deps\, and only when the PC lacks it:
      * Python: python.org's NuGet build 3.13.17 (15 MB, pinned sha256) into deps\python when no py -3 / python
        \>= 3.10. Git: Git for Windows' MinGit 2.56.0.4 (40 MB, pinned) into deps\mingit, first on PATH for
        SETUP.bat and BUILD.bat. Both through setup/fetch.ps1 (.NET download, Get-FileHash, ZipFile into
        \<dest>.part, renamed when complete), which SETUP.bat runs as a script block from environment variables:
        powershell -File treats the script's path as a wildcard pattern.
      * Compiler: no Visual Studio C++ tools (or no LLVM >= 17) -> offer_portable [Y/n] -> deps/.portable_compiler
        -> the xwin route (Linux's): LLVM 23.1.4's Windows .tar.zst (277 MB, pinned sha256) streamed through
        zstandard (zstd long mode, 2 GB window); only clang-cl, lld-link, llvm-lib, llvm-rc, llvm-mt and lib/clang/**
        (362 files, \~250 MB of 4 GB) into deps/llvm.part, renamed to deps/llvm when complete; Microsoft's CRT + SDK
        via xwin (\~1 GB, Microsoft's license). The exe then imports only system DLLs (static CRT) -- the game needs
        no Visual C++ runtime either. A build_opt configured by Visual Studio before is reconfigured afresh.
        Delete deps/.portable_compiler (or set DS_XWIN=0) to go back to Visual Studio.
      * RPCS3: the latest RPCS3/rpcs3-binaries-win build (35 MB, the sha256 it publishes) into deps\rpcs3, unpacked
        by Windows' own tar.exe, else (Windows 10 / 11 before 23H2: tar without LZMA; the archive uses BCJ2, which
        py7zr cannot read) by 7-Zip's 7zr.exe 26.05 (600 KB, pinned). RPCS3 needs the Visual C++ runtime >= 14.40
        (it is built with 14.51): vc_runtime_ok reads the DLL versions (64-bit System32 / Sysnative) and offers
        winget Microsoft.VCRedist.2015+.x64.
    - SETUP.bat and BUILD.bat refuse a folder path with [ ] or & up front (CMake's file(GLOB) treats [ ] as a
      pattern and finds nothing; cmd breaks on &): "move or rename the folder".
    - Test switches: DS_TEST_NO_PYTHON / _GIT / _VS / _LLVM / _TAR, DS_ASSUME_YES (take [Y/n] defaults).
    - Tests: a release-style ZIP of the commit (files a day back, the CI-built launcher) unpacked with Expand-Archive
      into a new folder; game files hard-linked from a test install, no EBOOT.elf; SETUP with every DS_TEST_NO_*:
      Python + Git downloaded, .venv + packages, RPCS3 downloaded, EBOOT decrypted (sha256 = tested), ps3recomp
      cloned with MinGit, lifted, LLVM unpacked, xwin SDK, game + launcher built -- 6.5 minutes on the 16-core
      test PC -- then the launcher's Play started the game (50 fps on the 100 Hz test screen). Run twice (before and
      after the review fixes). The 7zr path on its own (DS_TEST_NO_TAR): same rpcs3.exe as tar's. fetch.ps1 from a
      folder "Games [BLUS-30443]": good download unpacked, a wrong checksum -> exit 1 and nothing left behind.
      BUILD.bat in "Games [BLUS-30443]" and "Tom & Jerry": the clear message.
    - Review (2 lenses + adversarial verify): 9 confirmed, 1 left (the launcher's Check for updates looks for git only
      on PATH: matters for git clones only, which have Git) -- fixed: Windows 10's tar cannot read the .7z, [ ] in
      the folder path, half-unpacked Python / Git / LLVM taken as installed, a Visual Studio build_opt refusing the
      portable compiler, an old Visual C++ runtime passing the check, a 32-bit Python checking SysWOW64.
83. **Updates without Git; the Visual C++ runtime without winget; checkouts owned by another account (2026-11-03,
    a tester's recording + the first Windows Sandbox test):**
    - The tester's perf.txt (GitHub #4): 59.4 fps, startup boxes and logos as normal, then 4 draws a frame for over three
      minutes from 40 s on = the attract movie: an exe from before fix 71 (no info host / cpu_clock lines) with the new
      PLAY.bat's movies on. He never rebuilt (the broken .venv stopped BUILD.bat) and cannot update: no Git.
    - Updates for a copy that is not a git clone: setup/update.py --check asks GitHub's releases/latest (latest=,
      current= from VERSION, note= lines from "New in this release", stdout forced to UTF-8 for the launcher's pipe);
      --install downloads the release ZIP, checks it against the sha256 digest GitHub publishes for the asset, copies
      the files under DemonsSoulsRecomp-\<tag>/ over the folder through \<file>.new + os.replace (waits for the closing
      launcher's exe, last resort renames it aside), never anything in KEEP (game, port, deps, .venv, saves, logs,
      launcher.ini, ...; any letter case), and writes VERSION last. The release job writes VERSION into the ZIP.
    - Launcher: Check for updates on a copy without .git runs update.py --check on a thread (git_run), shows the
      version and what is new, and on Yes its %TEMP% script runs update.py --install, then .\BUILD.bat, then opens
      the launcher again (script written as UTF-8 under chcp 65001, % doubled; .\BUILD.bat because call expands %
      again). A git clone keeps git pull (a clone without git.exe on PATH keeps the old message: copying release
      files over a checkout would block its next pull). An update that stopped is offered again in full (download +
      build). At start a copy without .git checks quietly once: a newer release shows in the status line. The status
      line shows VERSION. A broken .venv says "press PLAY: it repairs it" instead of "no internet".
    - Visual C++ runtime (RPCS3 needs it; Windows Sandbox has no winget): without winget, Microsoft's own
      vc_redist.x64.exe from https://aka.ms/vs/17/release/vc_redist.x64.exe, used only if Get-AuthenticodeSignature
      says Valid and the signer is Microsoft Corporation, run elevated (one Windows prompt; a "No" is reported as such,
      exit 1223; 3010 = restart Windows first); the DLL versions are checked again after.
    - Git's "detected dubious ownership" (a folder owned by another Windows account: shared into Windows Sandbox,
      made by an admin, copied from another PC): patch_sync trusts the kit's checkouts for the git commands the
      setup runs, through GIT_CONFIG_COUNT (command-line scope, which safe.directory honours), never globally.
    - Tests on a test install marked as the older v2026.11.03.5: Check for updates -> "Version v2026.11.03.6 is
      available" with the notes -> Yes -> the real v2026.11.03.6 downloaded and verified, copied over while the
      launcher closed, BUILD.bat, the launcher back -- 6-9 s, three runs; the status line at start: "New version ... is
      available", nothing when current. The update script in a folder "Démon's Sôuls 100%" with
      NoDefaultCurrentDirectoryInExePath=1. vc_redist: download + Microsoft signature check (a fake file refused);
      the elevated run is for the Sandbox re-test. safe.directory shows at "command" scope.
    - Review (2 lenses + adversarial verify): 12 confirmed, 3 refuted; fixed: notes characters crashing --check
      (cp1252 pipe), a clone without git on PATH overwritten, a stopped update only rebuilt, a declined prompt read as
      success, 3010 not explained, a broken .venv reported as no internet, OEM / % in the script's paths, ZIP names
      (drive letters, other top folders, KEEP in another case), a raw middle dot in the source. Left: a Code-button
      ZIP copy has no VERSION, so it is offered the newest release even if its own files are newer (rare).
84. **The build shows a progress line, not thousands of warnings (2026-11-03, the Windows Sandbox test: "should I
    stop it?"):**
    - The compile printed clang's warnings (-Weverything-style: unsafe-buffer-usage, padding, pre-C11 ...) by the
      thousand, harmless but alarming. setup/build.py run_quiet() runs cmake / ninja (both the Visual Studio and the
      portable route) with the output piped: one line updated in place, "compiling 47/322 (15%) - 3:12" (ninja's
      [n/N]; a ticker thread keeps the time moving while one big lifted file compiles for minutes); a failed step
      (FAILED:, ninja: error, CMake Error, or an error line) is printed in full above it; a failure with no line
      recognised prints the output's last 25 lines; the whole output goes to logs/build_last.txt.
      DS_BUILD_VERBOSE=1 = the old full output. No compiler flags change (that would recompile every install).
    - Tested: a fake build (5 steps, 2000 warning lines, a failed file) shows the progress and the failure only; a
      real incremental build on a test install printed 4 lines (log 4086).
85. **A click in the setup window paused it (2026-11-03, Windows Sandbox test: "stuck waiting for 30 mins"):**
    - Windows consoles have QuickEdit on by default: while text is selected (one click is enough) any program writing
      to the window is blocked until a key or a right-click ends the selection -- the build stood still for half an
      hour, then "zoomed right on" after the right-click. setup/build.py no_quickedit() clears ENABLE_QUICK_EDIT_MODE
      (with ENABLE_EXTENDED_FLAGS) on the console's input handle: called by build.py and setup.py at start and by
      update.py --install. Only that window; the full output is in logs/build_last.txt anyway (fix 84).
    - Tested in a real console window: mode 0x1F7 (QuickEdit on) -> 0x1B7 (off), the other flags kept.
86. **SETUP opens Redump's page when it needs the disc key (2026-11-03):**
    - An encrypted Redump image without a .dkey next to it: setup.py disc_key() opens REDUMP_PAGE
      (http://redump.org/disc/16199/, BLUS-30443 v1.00) in the default browser and says to copy its "Disc Key" line
      and paste it with Ctrl+V (right-click no longer pastes with QuickEdit off, fix 85). The key itself stays out of
      the kit (a decryption key in the repo would make it the thing handing the key out). DS_NO_BROWSER=1 = no browser.
    - Tested with the browser call intercepted: the page URL is opened, the hint printed, then the prompt.
87. **SETUP's RPCS3 decrypt and a crashing GPU driver (2026-11-03, Windows Sandbox test of v2026.11.03.9):**
    - rpcs3 --decrypt still builds RPCS3's render_creator, which creates a Vulkan instance to list GPUs before anything
      else. In Windows Sandbox (GPU-PV, host NVIDIA driver) a driver thread then faults in RtlAllocateHeap (log stack:
      RtlAllocateHeap / vk_icdNegotiateLoaderICDInterfaceVersion / DrvPresentBuffers = nvoglv64.dll) and RPCS3 dies
      with 0xC0000409 before EBOOT.elf is written. Intermittent: earlier sandbox runs decrypted.
    - setup.py step 2 now runs RPCS3 with VK_ICD_FILENAMES / VK_DRIVER_FILES pointing at a missing json and
      VK_LOADER_DRIVERS_DISABLE=*, stdin=DEVNULL (a failed decrypt asks for a KLIC on stdin), up to 3 tries, and prints
      the exit code + RPCS3.log path. On a normal (Medium-integrity) PC no vendor driver DLL loads at all (module list
      checked); EBOOT.elf matches. BUT the Vulkan loader ignores those variables in an elevated process, and Windows
      Sandbox runs everything as administrator, so the sandbox still crashed. Tried: a generated vulkan-1.dll stub next
      to rpcs3.exe (loads fine) -- RPCS3 refuses it ("module vulkan-1.dll was incorrectly installed", fatal box).
      README troubleshooting: in a sandbox/VM decrypt on another PC and copy EBOOT.elf in.
    - Test kit: scratch\DemonsSoulsTest.wsb has VGpu Disable (did not stop the crash in one run, unconfirmed);
      scratch\sandbox_games\rpcs3-diag.bat lists the DLLs RPCS3 loads inside the sandbox (not run yet).
88. **Latria 4-2 start 49.6 -> 55.4 fps on a 5800X: PPU reservation scans skipped for lines no PPU thread ever
    reserved; the SPU decrementer clock without divides (2026-11-03, 5800X + RTX 3070, 60 Hz):**
    - A god-mode tour of every archstone (DES_WARP_AT, two camera turns + a walk per stop) on fix 77: Latria 4-2's
      start (4,0,998, arrival view, 252.00 69.57 -91.00, \~910 draws) and Boletaria 1-1's (2,0,999, \~990 draws) were the
      heaviest views; the Shrine, Stonefang and most of the rest hold 60. The tour's first pass measured 38-42 fps at
      Latria 4-2, the same spot loaded directly \~50: that pass was the first visit ever (rsx_pso_worker 29%,
      shaders compiling) -- the same route again gives 49.6. Repro: DES_WARP_AT=140:4,0,998, stand still, 150-200 s.
    - Same shape as the Palace (fix 77): HighGraphics does \~13 ms of its own work per frame and waits 31-51% in the
      0x9023 usleep loop (func_00ACAFA8) for the SPU dispatcher ("spu job", 100%). Dispatcher RIP samples: lifted
      code 45%, spu_wrch 16, ppu_resv_break_line 8, mfc_do_transfer 5, mfc_channel_write 5, coh notify 3, decrementer
      (spu_host_ns: QPC + two 64-bit divides) \~2. Ceiling test (test-only switches, not kept): skipping
      ppu_resv_break_line 49.2 -> 53.7 fps, the divide-free clock 49.2 -> 51.9.
    - Not the cause: false sharing. reserve_addr sits in the cache line with cr / lr / ctr / xer, so the first try
      moved the reservation fields onto their own padded lines (needs both struct copies + lifted-code.patch): no
      change (51.3 -> 51.0 fps), break_line still 7.2% with samples spread over the loop. A registration log showed 30
      PPU contexts, no duplicates (the registry never shrinks, but threads are not re-registered): the cost is a
      30-entry scan on every SPU write to an SPU-reserved line, \~1M+/s.
    - Fix:
      - g_ppu_resv_filter (spu_coherency.c; block in ppu_context.h and ppu_recomp.h): 65536 bits, one per 128-byte line
        hash, set by every PPU reservation and never cleared. ppu_resv_break_line and ppu_resv_break return at once
        when the line's bit is clear (no PPU thread has ever reserved it, so none can hold it). The lifted lwarx /
        ldarx write `ctx->reserve_addr = ea` inline; in ppu_recomp.h (lifted-code.patch: its first hunk, no relift --
        the field is reached by name) reserve_addr is a C++ wrapper of the same size whose assignment marks the bit
        first (acquire load, seq_cst fetch_or only when missing), then stores. x86 makes stores visible in order, so a
        scan that sees the bit clear could not have seen the reservation either; the lwarx-vs-SPU-write window that
        predates this (no StoreLoad fence on either side) is unchanged. Runtime ppu_lwarx / ppu_ldarx mark too.
        The loader uses the filter only when ppu_recomp.h defines PPU_RESV_ADDR_T (the wrapper); with a stock lifter
        header (Linux boot smoke, check_ppu_scaffold.py) it scans as before.
      - spu_host_ns: QPC * 100 when QPC runs at 10 MHz (Windows 10+; exact, same value as before), else the old path.
    - A/B at Latria 4-2 (E = cdaca1d, H = this, H built by BUILD from the pre-fix state, i.e. the update path, code
      byte-identical to what was measured): 50.5 / 48.6 -> 55.6 / 55.1 fps, frames over 25 ms 89 / 130 -> 40 / 34,
      HighGraphics 87 / 88 -> 78 / 77%. Palace spot (60 cap): 59.0 / 58.8 -> 59.0 / 59.2, over 25 ms 15 / 17 -> 5 / 5.
      Tour on H (Shrine 3-1 x2, Latria 4-1 / 4-2, Boletaria 1-1, Stonefang 1-1, turns + walks): every stop 58.4-60 mean
      (Latria 4-2 58.4, Boletaria 1-1 59.4, was 43-49); no aborts or null calls. test_spu_coherency 195 passed, 0
      failed (its PPU lwarx cases mark the filter); test_mfc_resume_elements OK in all four modes. Review (3 lenses +
      verify): one real finding, fixed -- the loader called the filter with a stock lifter header (above).
    - Next: spu_wrch itself (16% of the dispatcher); the 30-context scan on lines the PPU does use could index by
      line instead; the intermittent abort at Boletaria 2-2 (2,0,996, -104 91 744: tid 35 null calls in the
      func_00CCBDD8 -> func_00CAD6F0 chain) also happens on builds before fix 77.
89. **The mouse in the menus: wheel, left click = confirm, right click = back (2026-11-03, asked for: "use the mouse
    for the HUD"):**
    - Before: in every menu LMB / RMB / MMB were still R1 / L1 / R3 (they switched tabs or did nothing), the wheel was
      not read at all, and the first click into the window was eaten to capture the mouse.
    - The game knows when a menu is open: the menu manager (*0x01B4B114) keeps one open flag per menu at
      menuMan+0x14+id*4, and func_00720F80 folds about 30 of them into a bitmask; the player's action buttons are
      ignored while (mask & 0x7FFF777F) != 0 (PadManipulator helpers, unit_001B615C). Measured: title screen 0x8,
      Start menu 0x40, inventory list 0x240, equipment 0x41, closed 0.
    - PORT PATCH (ppu_recomp_011.cpp, the per-step hook next to god mode): func_00720F80 on the saved registers (stack
      pointer 0x400 lower, menuMan null-checked first: the function does not; it only loads) ->
      ps3_host_menu_state(mask).
    - cellPad.c (souls layout), while (mask & 0x7FFF777F):
      - LMB = CROSS (confirm), RMB = CIRCLE (back); mouse side buttons X1 / X2 and PageUp / PageDown = L1 / R1.
        Shift / Ctrl stay R2 / L2, which switch the top tabs (Inventory -> Equipment ...).
      - Each wheel notch = one d-pad up / down press, held for PAD_WHEEL_HOLD (default 2) fresh reports and released
        for as many. Notches queue (at most 8); the queue is dropped when the mask changes (a submenu opened, backed
        out, closed) and on a confirm / back click, so leftover notches never move another menu's cursor. The wheel
        only counts while a menu is open, and is dropped when the window loses focus.
      - Uncaptured, a click counts only if it starts over the game window's client area, and a click in a menu does
        not capture the mouse (no wasted first click).
      - Mouse buttons across a menu's edges: one held when a menu opens stays dead in it (a held block does not become
        "back"); one pressed in the menu and still held when it closes stays dead until released (the click that
        closes a menu does not then attack); one held right through (block held while picking something up) works
        again when the prompt closes, as a pad's L1 does.
      - The same mask gates the game's own action buttons, so a click can never confirm and attack at once.
        Outside menus nothing changed. PAD_MENU_MOUSE=0 = off; DES_MENU_LOG=1 = the mask with times.
    - rsx_null_backend.c WM_INPUT: RI_MOUSE_WHEEL -> ps3_host_mouse_wheel (also from absolute pointers).
    - Test (PAD_TEST_WHEEL="\<sec>:\<notches>" new, LMB / RMB through PAD_KEY_SCRIPT, frame dumps): Start menu (0x40);
      LMB opened the inventory (0x240); 3 notches down moved the list cursor Crescent Moon Grass -> Full Moon Grass,
      2 up -> Half Moon Grass; RMB back to the tab bar, RMB again closed the menu (0); LMB in the game then cast the
      right-hand spell (R1) as before. 8 queued notches + RMB 0.3 s later: back out, no stray moves.
    - Agent review (2 lenses + adversarial verify): 2 confirmed (Shift read per queued notch instead of per notch;
      queued notches outliving the menu they were meant for) -> fixed as above; low findings fixed too (a click
      starting on the title bar, wheel counts saved up while nothing polled, a block held through a prompt, the
      pulse one report too long, keyboard-only L1 / R1). Shift + wheel = L1 / R1 was dropped: Shift is R2, which
      already changes the top tab the moment it is pressed. The hook itself (pointer, load-only callee, register
      restore) was checked clean.
    - Not yet: pointing (hover / click on an item). Every item rectangle is in MENU\menu.drb (1280x720 design space),
      but which stacked dialog has focus and the slide-in animations still need work.
90. **Latria 4-2 54.2 -> 55.2 fps on a 5800X, frames over 25 ms 42 -> 25: the watch list skipped on coherent stores
    (2026-11-03, 5800X + RTX 3070, 60 Hz):**
    - What the SPU dispatcher ("spu job", SPU image 2 here) does at the heavy spot, from per-channel counters: it
      consumes a PPU->SPU command queue whose control line is 0x01B51080 at \~1.8M commands/s (\~32k per frame), 69%
      of them command 8 (one 32-bit store into a local-store table, handler 0x49C0) and 14% command 7. Per command:
      GETLLAR (4618), a PUTLLC of the unchanged line (4694), a 128-byte GET of the entry, a 16-byte PUT (C358), and
      when the queue is empty (0.87 times per command) RdEventStat + GETLLAR again (5120). The producer is
      HighGraphics: 98% of PPU coherent stores are to that line, \~1.75M/s, and an SPU holds the line at store time
      for only \~12% of them.
    - HighGraphics RIP samples (in exe): spu_coherency.c 16%, spu_coh_notify_write_ppu alone 9.6%, most of it in
      spu_coh_wake_watches -- a walk of the WAIT_SIGNAL watch list (6 nodes, each on a parked task's stack) on every
      coherent store, a dependent cache miss per node; the list head also shares a cache line with
      g_lockline_wait_ticks / g_lockline_contended.
    - Fix (spu_coherency.c): s_coh_watch_mask, one bit per watched line hash ((line >> 7) & 63) on its own 64-byte
      line, set by spu_coh_watch_add and rebuilt by spu_coh_watch_remove, both under the lock-line lock like every
      notifier. spu_coh_wake_watches returns at once when the line's bit is clear (no watch can have it).
    - A/B at Latria 4-2 (K = fix 88, L = this, alternating, 150-200 s): 55.1 / 53.2 / 54.3 -> 55.6 / 55.1 / 55.0 fps,
      over 25 ms 36 / 64 / 27 -> 23 / 28 / 25. test_spu_coherency 195 passed, 0 failed. test_spurs_task_signal and
      test_spu_workload_masked (the watch users) are POSIX-only and were not run here.
    - Tried and dropped: taking those stores off the lock-line lock. Design (agent audit of every lock holder, two
      designs, three adversarial reviews, none refuted): the PPU store announces itself in a per-line-hash counter
      (xadd, 8 padded buckets), takes the lock-free path only if the lock is free, no slot shows the line, nothing is
      unslotted and the watch bit is clear, then stores and retracts; every lock holder drains all buckets after
      acquiring and spu_coh_reserve_fast drains its line's bucket after its fence -- so no fast store overlaps a
      PUTLLC's compare-and-commit and no SPU-side change is needed. It worked (80% of the stores took the fast path;
      lock busy 10%, holder 9%), tests passed, but Latria 4-2 went 55.2 -> 54.4 fps (3 runs each), over 25 ms 29 -> 38.
      Each fast store still touches three lines the dispatcher writes (the bucket, the lock word, the slots), about
      what the lock cost, and every SPU lock taker now pays a miss on the bucket. The lock was not the expensive
      part; the queue line ping-pong between HighGraphics and the dispatcher is.
    - Next: fewer round trips per command rather than cheaper ones -- e.g. the dispatcher's empty-queue spin
      (GETLLAR + RdEventStat, 0.87 per command) re-reads the very line HighGraphics is writing.
91. **Keyboard / mouse button icons instead of the PS3 ones while the keyboard / mouse is used (2026-11-04, asked
    for: "mouse and keyboard icons for the HUD instead of the ps3 ones when mnk is used"; the art was shown and
    approved before this went in):**
    - Where the game's button art is: every in-text button (key guides, "Pick up" prompts, messages) is a FMG tag
      that draws an icon character (U+2460..) from the font page DSFont24_1000 (FONT\NA_ENGLISH\dsfont24.tpf; the
      glyph table dsfont24.ccm says which cell); the HUD equipment boxes take L / R / square from Menu08, the Start
      menu's tab bar its L1 / R1 plates and engraved L2 / R2 from Menu00 (MENU\menu.tpf). Three atlases cover them
      all, and as texture-pack keys (fix 60) they are CE4F0427E62376F5, 073A392EE5388F44 and 0740A345421ED259.
    - tools/kbm_icons.py redraws each PS3 button cell of those atlases as the key / mouse button it is on the souls
      layout: E / Space / R / F for cross / circle / square / triangle, a mouse with the left / right button lit for
      R1 / L1, Shift / Ctrl for R2 / L2, Tab and C for R3 / L3, arrow keys for the d-pad, a moving mouse for the
      right stick, a 4-key cluster without letters for the left stick (keys go by position: AZERTY = ZQSD), Enter /
      Backspace for START / SELECT, and Ctrl / Shift engraved next to the tabs. Letters are cut from the game's own
      serif font, plates / mice / arrows drawn in the colours of the game's own button art (cream lettering, gold
      arrows, dark plates). Built from the player's own disc: setup/build.py runs it after every successful build
      when textures\kbm\version.txt differs from the script's VERSION (installs Pillow into .venv if a setup from
      before this lacks it; a failure only leaves the PS3 icons). Each atlas is checked against the English
      BLUS-30443 one first (sha1 of the decoded texture); another disc's is left alone. textures\kbm is ignored by
      git: it is made from the game.
    - rsx_tex_pack.c: \<dir>\kbm (LD_TEX_DIR, default textures) is scanned like replace\ into the same table under
      KEY ^ a salt; texpack_kbm_find(key), texpack_kbm_want() (LD_TEX_KBM=0 never, 1 always, else
      ps3_host_kbm_active()). LD_TEX_KBM_DIR = another folder.
    - rsx_live_draw.c: a texture cache entry remembers its kbm slot (kbm_idx) and which set it was made for
      (kbm_shown). tp_lookup takes the kbm file while it is wanted, else the replace\ file or the guest art. On a
      cache hit whose set no longer matches (read once a frame), tp_kbm_switch rebuilds the entry from the same
      content (no dump) and swaps it in; a kbm file still loading shows the PS3 art until tp_poll swaps it in.
    - cellPad.c: ps3_host_kbm_active() = no pad on port 0, or a key / mouse button / captured mouse used after the
      pad (the same "keyboard used last" that already decides mouse capture); kept while the window is in the
      background; 0 with PAD_NO_KEYBOARD. PAD_TEST_FAKE_PAD="\<sec>:\<hex mask>:\<dur>,..." (TEST) also holds buttons
      on the fake pad.
    - Test (2x internal resolution, a save in the Nexus, fake pad + scripted keys): pad -> L / R / square on the
      HUD; C pressed -> both mice and R at once; L3 on the pad -> PS3 again; Start menu opened with Enter -> "arrows
      :Select E:Enter Space:Close", the pad -> "d-pad:Select cross:Enter circle:Close", a key -> keyboard again.
      The generated atlases are pixel-identical to the approved prototype's.
    - Not covered: "PRESS START BUTTON" on the title is plain text (no icon), and other languages' font pages
      (another FONT folder) keep the PS3 icons.
92. **"PRESS ENTER BUTTON" on the title while the keyboard / mouse icons are shown (2026-11-04, asked for: "since its
    plain text could you make it say press enter button instead if its mnk?"):**
    - The title's "PRESS START BUTTON" is FMG 77 ("menu other") id 30000 -- data, not code: menu.drb's T00_text dialog
      has a Text shape text_press_start_button with type byte 1 (FMG text), category 0x4D, id 0x7530, which
      DsMenuDlgTitle_vf24_007D9EE0 instantiates. The shape factory (Class018836B0_ctor_dtor_00F76308) looks the text
      up once through the menu host's GetText (Class01865EC0_vf07_0071C7E8 = func_005C2810(category) +
      func_005C2848(fmg, id)) and keeps the pointer at shape+0x30; the draw (Shared_vf02_00F9E0A8) hands that pointer
      to the font renderer on every frame. The pointer goes straight into the message manager's heap copy of the FMG
      (MSG MAN = *0x01B485D8, the FMG of category c at +4+c*4; groups {first index, first id, last id} at fmg+0x1C,
      count at +0xC, string-offset table at +0x14, made absolute by the loader func_005C3CD8; file size at +4).
    - PORT PATCH (ppu_recomp_011.cpp, the per-step hook after the fix 89 menu state): the string is found by the same
      group walk func_005C2848 does, and its 5 letters START are rewritten in place as ENTER while texpack_kbm_want()
      (the keyboard / mouse icons, fix 91: same choice, same LD_TEX_KBM) and back for the pad. "START" and "ENTER"
      are both 5 letters, so nothing moves. Written only when the choice changes and only when all 18 units plus the
      terminator still read one of the two (another language or a reload is left alone). The walk trusts a table
      only once +0x14 points inside the FMG (the loader stores the FMG pointer before it copies the file); while not
      found it looks again every 64 steps.
    - rsx_tex_pack.c: texpack_kbm_want() runs tp_ensure() first (the game thread can now ask before the renderer
      touched the texture pack).
    - Test (fake pad + scripted keys, title screen held): pad -> "PRESS START BUTTON"; C pressed -> "PRESS ENTER
      BUTTON" on the next frames; L3 on the pad -> START again; a key -> ENTER again. In game unchanged.
    - Agent review (2 lenses + adversarial verify): the walk matches func_005C2848; the two findings (a same-address
      reload, a walk during the load's copy) were judged impractical, and hardened anyway as above.
93. **Pointing in menus: the item under the mouse arrow is selected, a click confirms it (2026-11-04, asked for: "look
    into pointing now"; tried with a real mouse before release: "it works!"):**
    - Stage 0 (logging, kept behind DES_POINT_LOG=1): every menu item is a Null shape (cursor%d_%d, cursor_button0_%d,
      list_cursor%d_0, tab_cursor0_%d, button%d_%d) that the dialog draw loop (func_00F5F878, child draw at 0x00F6054C;
      func_00F5EAC0 for the alternate path) draws right after putting its world matrix at drawer+0x30 (Class01865C80):
      the GetRect output on the draw's stack (r1+0x19C / r1+0x174) through that matrix = its rectangle in 1280x720 menu
      units, at any internal resolution. Checked against frame dumps in 18 menus (title, profile select, Start tabs,
      inventory, item popup, equipment grid, R03 boxes, System, Options, Maiden talk / level-up, blacksmith Forge /
      Repair, archstone warp list + its confirm). Child name = **(child+0x1C), dialog names UTF-16BE (dlg+0xD4 variant).
      Focus: exactly one dialog asks the input gate func_00F55A18 with dlg+0xA0 bit 31 set (a list under a popup still
      draws and still calls the gate, with the bit clear). Key ids: down 0x81 (+0x79, also repeats), up 0x80 (+0x78),
      right 0x83 (+0x7A), left 0x82 (+0x7B), confirm 0x88, back 0x89, Start tab open / close 0x9D / 0x9E.
    - cellPad.c: while a menu is open a captured mouse is released (Windows arrow) and captured again on close (not after
      Esc). The arrow's place in menu units comes from ps3_host_client_to_guest (rsx_live_draw.c: the present records its
      letterbox, both branches) -- checked with the window resized to 1684x721. "Pointer authority": the arrow moved 3+
      client pixels in an unchanged client area; cleared by arrows / wheel / WASD / pad d-pad or sticks / leaving the
      picture / menu close / focus loss, and each menu opening starts without it, so a resting mouse never fights keys
      or pad. The click rule: the game publishes once per step what the arrow is over in the focused dialog; a left
      click on the selected item confirms, on another item selects it and confirms once the game has moved there, on no
      item does nothing (after waiting up to 3 reports for the state, which lags a fast move); a dialog without pointing
      support keeps the fix 89 click = confirm anywhere. A pointing-aware dialog with focus counts as a menu even with
      menu mask 0 (title, profile select).
    - PORT PATCH (ppu_recomp_086.cpp): the item table (filled by the draw hook, swapped per game step by des_pt_step from
      the ppu_recomp_011.cpp step hook; 8-step guard after a menu mask change for open / slide animations) and per-class
      steps that move the selection the game's own way, so its sound, help text and highlight follow:
      - Start tabs (048 func_0079BBF8 entry): param 0x4B via sound + func_0079B2C0(this, right, 0) steps;
      - R03 boxes (049 func_007BEA58 entry): +0x110 via vtable +0x8C / +0x90 (r4 = 0);
      - from the input gate (only the dialog with input): Listbox family (vf34 == 0x00781658 or SoulStatusList:
        +0x100 row of +0xF4 visible / +0x104 count / +0x108 top, vf33(up, 1) + vf35) = talk choices, level-up list,
        inventory, equipment lists, shops; ButtonGroup family (equipment grid, item popup, gestures: +0xF4 / +0xF8,
        vf33(1) + func_00F889E0 snap with UTF-16 names in free stack space); profile select +0xF8; warp list +0xFC;
        level-up confirm +0xF4 (OK only if byte +0x104); title +0xF8 (LOAD GAME only if byte +0xFE; func_007DAC50;
        its buttons belong to the EzMenuDialog beside it); System menu +0xFC via func_008AC558.
    - Tests (sandbox, scripted pointer PAD_TEST_CLIENT / PAD_TEST_POINT): each family hovered and clicked, keys / pad
      taking over, empty rows and disabled buttons ignored, title hover choosing LOAD GAME with the scripted move removed.
      Agent review (2 lenses + verify) -> pad / WASD clears, alt-tab, resize under the arrow, torn x / y, r4, Esc
      fixed; a list under the item popup moving with the arrow (found by a test) fixed by the input-bit check.
    - On by default; DES_POINT=0 = the fix 89 menu mouse only. Not covered (keys / wheel / click as before): Options rows
      (row and values in menu params), key config, the number spinner's value, face edit.
94. **Black screen under Wine / Proton without Microsoft's shader compiler: the depth snapshot shaders no longer
    call RWTexture2D.GetDimensions (2026-11-05, found on Ubuntu 24.04 with Wine 9.0 and WineHQ 11.0):**
    - Log: `[zetatrack] depth snapshot shader compile failed ... E5002: Type 'RWTexture2D<float>' does not have
      methods` (Wine 9.0; Wine 11.0: `E5005: Method 'GetDimensions' is not defined on type 'RWTexture2D\<float>'`),
      then `[rsx] live-draw init FAILED -- falling back to the D3D12 backend`: the fallback backend draws a black
      window (title bar `draws: 19`). Wine's d3dcompiler is vkd3d-shader's HLSL compiler, which has no methods on
      RWTexture2D; with Microsoft's d3dcompiler_47 in the prefix (`play.sh --ms-d3dcompiler`) it compiled.
    - rsx_live_draw.c: depth_snapshot_compute and depth_argb_compute read their output size from 2 root constants
      (cbuffer b0, root parameter 2 of the depth snapshot root signature, set before each Dispatch from
      snapshot_w / argb_w * sc) instead of GetDimensions. Same result on Windows (Nexus frame dump matches the
      fix 93 one).
95. **Dash in slow motion above 150 fps: the game's "pressing into a wall" check assumed 1/30 s steps (2026-11-05,
    GitHub issues #23 "with unlimited frames the player runs slower than he walks" and #22, only walking at 165 fps):**
    - Measured with a new PORT DEBUG knob, DES_FIXED_STEP=\<s>[@\<sec>] (every game step is \<s> seconds from \<sec>
      seconds on, at any real frame rate, so short steps can be tested on any PC), and per-step positions
      (DES_WHERE=0.000001). Plain running is 3.67 m per game second at every step from 1/60 to 1/480 s, whatever
      the real frame rate or PS3_CLOCK_SCALE. The DASH (circle held) is 6.3 up to a 1/150 s step, then 2.96-3.16
      at 1/160, 1/200 and 1/240: a cliff, with every step exactly half as long. Stamina is not involved.
    - Found by diffing the character object between full-speed and slow dashes (DES_CHR_DUMP=\<sec>:\<file>, PORT
      DEBUG: the player character's 0x1000 bytes and 0x800 bytes behind every pointer in it): ChrCtrl+0x128, a
      speed factor, is 1.0 vs 0.5, next to the target speed at +0x12C (6.33 dash, 3.67 run). PPU_WWATCH on it (the
      character's address changes between runs; rerun until the dump matches) gives the writer, func_002EC2B8
      (ChrCtrl): while the move speed is over 5.0 (or a virtual-call value is over 0.3), it takes |position -
      previous position| x 30.0, i.e. metres per second at the PS3's 1/30 s step. Under 1.0 (moving under
      1 m/s = pressing into a wall) the factor goes x0.8 per step down to 0.5, otherwise x1.2 per step back up to
      1.0. At a 1/160 s step a dash speeding up through 5 m/s reads 0.94, and the factor locks at 0.5, because at
      half speed it keeps reading "stuck". 5 m/s x 30 x step = 1 puts the cliff at exactly 1/150.
    - Fix (port patch, ppu_recomp_025.cpp, des_wallslow_step): x (1 / step) instead of x 30, and the two rates as
      0.8^(step x 30) and 1.2^(step x 30). The check is the same in real time at any frame rate and unchanged at
      30 fps. DES_WALLSLOW_FIX=0 = the original.
    - Result (sandbox, a Nexus save, dashing across the floor): top dash speed 6.33 m/s at 1/30, 1/60, 1/160 and
      1/240; 1/160 and 1/240 cover the same ground per game second (1.5 s: 6.57 m both); at 60 fps the fix changes
      nothing measurable (6.15 vs 6.18 m). Dashing into the statue wall still slows down: 1.0 -> 0.5 in \~0.13 game
      seconds at both 1/60 (8 steps) and 1/240 (32 steps).
    - Also checked, because the check runs for every character: the Storm King's mantas (entity ids 400-411 in the
      map's MSB, the Storm King 822; DES_TRACK=\<id>,... PORT DEBUG prints their positions with DES_WHERE) fly at
      9.02 m per game second at 1/60 and at 1/240, with the fix on and off, and their spikes fly and spawn per game
      second the same way. Not done here: the sound drifting above 60 fps (#16).
96. **Skip the intro: straight to PRESS START (2026-11-05, asked for: "a boot option that skips straight to the
    press start button screen and skips the intro logos and movie"):** DES_SKIP_INTRO=1, launcher checkbox
    "Skip the intro (straight to PRESS START)".
    - The boot sequence cannot simply be cut short, because it also sets the save system up (the autosave notice and
      "Checking SAVE DATA"). Its logos (Atlus, Sony, Japan Studio, FromSoftware, Havok) time themselves in game
      time, so the port fast-forwards them instead. Until the title screen is up, every game step is 0.25 game
      seconds (DES_SKIP_INTRO_STEP; at 1.0 the boot never reaches the title). CROSS and START are pulsed, 6 steps
      down and 6 up: CROSS confirms the autosave notice, START skips the opening movie as a player would. The
      window stays black meanwhile, then everything goes back to normal.
    - End marker: DsMenuDlgTitle_vf03 (func_007D9958, an empty function) runs on every frame of the title screen
      and on none before it (function counts, logos vs title). Its first call sets g_des_title_shown
      (ppu_recomp_049.cpp). The fast-forward runs in the step hook after the adaptive step (ppu_recomp_011.cpp).
    - Runtime: cellPad.c g_ps3_pad_inject (a button mask the port presses, PAD_SCRIPT encoding, ORed into port 0);
      rsx_live_draw.c g_ps3_present_black (while set, the swap chain buffer is cleared after the frame's copy, so
      the window shows black).
    - Result (sandbox, movies on, no input): the title screen after 293 fast steps, about 7 s after launch
      (before: about 38 s plus the opening movie); it stays on PRESS START without opening the menu; START ->
      LOAD GAME loads the save into the Nexus with the game clock normal again (0.995 game s per real s). The
      story movies still play: the movie player is not refused, only the opening movie is skipped by START.
97. **SETUP decrypts EBOOT.BIN without RPCS3 (2026-11-06, asked for after PR #30: "can we do the fetch keys for ours
    too? makes it easier on the end user"):**
    - Step 2 first runs `tools/fetch_keys.py` (from PR #30): it downloads RPCS3's `Crypto/key_vault.cpp` at a pinned
      commit, checks its SHA-256 and writes the PS3 application keys to a private per-user file outside the port
      folder (Windows `%LOCALAPPDATA%\demons-souls-recomp\keys`, macOS Application Support, Linux XDG data). Then
      `tools/decrypt_self.py` decrypts with those keys. SETUP asks before the download, as for every other.
    - The result must match the tested EBOOT.elf (`EBOOT_ELF_SHA256`) when EBOOT.BIN is the tested one. Otherwise,
      or when the download / decrypt fails, SETUP falls back to RPCS3 exactly as before. `--rpcs3 <exe>` still goes
      straight to RPCS3.
    - `decrypt_self.py` used pycryptodome. SETUP installs `cryptography`, so the same three AES modes (ECB, CBC,
      CTR with a 16-byte initial counter block) now go through it when pycryptodome is missing. Its `--selftest`
      round trip passes on `cryptography` alone.
    - Checked: the user's EBOOT.BIN decrypts in 0.24 s to EBOOT.elf sha256 `90eaa5e9...`, byte-identical to
      RPCS3's (the tested hash). SETUP step 2 in a scratch folder with only `cryptography`: "decrypted without
      RPCS3", "EBOOT.elf OK". With the download blocked (a dead proxy): "could not get the keys ... using RPCS3
      instead", no EBOOT.elf left behind.
    - What this removes for most players: the \~40 MB RPCS3 download, its Visual C++ runtime check, the Vulkan
      driver hiding and its administrator / virtual-machine crashes (NOTES fixes 81-83).
98. **Updates rebuild after Python was uninstalled (2026-11-06, reported on Discord by zackcage6: "since i
    uninstalled python and other stuff ... i thought the build will run the game normally cuz its recompiled
    already"):**
    - `.venv` points at the Python that made it. With that Python uninstalled, BUILD.bat (and so Play's rebuild
      after an update) remade `.venv` only from an installed Python or SETUP's portable `deps\python`; with
      neither it stopped with "Python 3.10 or newer is needed: run SETUP.bat".
    - SETUP's download of python.org's portable Python (the NuGet package, pinned SHA-256) moved to
      `setup\get_python.bat`; SETUP.bat and BUILD.bat both call it, so BUILD now fetches it itself.
    - Checked in scratch copies with no Python on PATH (no `py`, no `python`) and a `.venv` whose base Python is
      gone: BUILD.bat downloaded Python 3.13.17 into deps\python, remade `.venv`, installed the requirements and
      ran setup\build.py; also in a folder named "Demon's Souls test". SETUP.bat with DS_TEST_NO_PYTHON=1: same
      download, "Creating the Python environment", setup.py ran.
99. **Updates no longer send you to SETUP.bat, and a game left running is found (2026-11-06, zackcage6's videos:
    "could not update in place ... Run SETUP.bat", then "perf.txt - The process cannot access the file because it
    is being used by another process" and a launch that never starts):**
    - An update whose lifted-code.patch cannot be re-applied in place (a Code-ZIP copy has no git history to find
      the old patch in, or an update stopped halfway) made BUILD.bat stop with "Run SETUP.bat". setup/build.py
      `sync_patches()` now does that SETUP step itself: the game code recompiled from the extracted EBOOT.elf
      (`setup.step_lift()`, steps 4 + 5) or ps3recomp set up again (`step_ps3recomp()`). SETUP.bat is only asked
      for when there is no extracted game.
    - The old build with the new files stayed on a black screen and kept running without a window, so the next
      Play could not start (its recording file was taken). PLAY.bat now looks for a running DemonsSoulsRecomp.exe
      before it starts and asks whether to close it: a Y/N question, or a Yes/No message box when the launcher
      runs PLAY.bat without a window. It waits for the old one to be gone before clearing its cache. `findstr`,
      not `find`: with Git's usr\bin early on PATH, `find` is the Unix one and the check never matched.
    - Checked: the scratch release setup (relsetup) with its saved patch made unmatchable and its git history
      hidden: `sync_patches()` recompiled in 1 min 39 s and recorded the current patch. The running-game block
      (copied with a fake process name, so no real game could be closed): nothing running -> starts; running + N
      -> stops; running + Y -> the process ends, starts. The message box command parses and maps Yes/No right.
100. **Boss rush mode (2026-11-05 to -06, asked for: "I wanna do boss rush mode"; design and every step
    hand-tested by the user in a sandbox copy, prototypes 1-25):**
    - Launcher *Game: Boss rush* = DES_BOSS_RUSH=1. PLAY.bat then runs `tools/make_boss_rush.py` (game_bossrush/,
      hard links to game/ plus the files below, rebuilt when the tool or the module changes; ~12 s), plays it with
      saves in bossrush\gamedata (PS3_GAMEDATA_ROOT) and the timer's files in bossrush\ (DES_BOSS_RUSH_DIR).
    - The event-script module `tools/boss_rush/bossrush.lua`, appended to global_event.lua of the 7 script bundles
      with BR_MapLoad(proxy) at the end of g_Initialize (it runs before the map's own Initialize, so flag changes
      there decide how the map loads; a 1 s timer then replaces handlers the map script defined):
      - A character's first load (flag 4129): 7,000 souls (3,000 before 2026-11-11), the timer cleared. A new character never sees the
        tutorial or the "Would you like to play the journey to the Nexus?" prompt (menu FMG 78 id 45500): the
        lifted character start does what the answer "No" does (ppu_recomp_018.cpp, br_on()): state 29
        func_00185158 normally sends a save that has never done the tutorial (+0x34 == 0) straight there (+0x58 =
        0x08000000, state 0x21) and else shows the prompt; state 30 func_00185530 reads the answer (1 = the
        tutorial, as above; 0 / 2 = +0x58 = 0x01000000, chr type 8 = soul form, the Nexus). In boss rush state 29
        always takes the prompt branch without showing it and state 30 reads 2, so every new character starts in
        the Nexus in soul form (before, a save's first character went through the tutorial and came out in body
        form). (State table at 0x018D17FC, state at +8.) The tutorial is still skipped from the scripts as a
        fallback: its own ending (Tutorial_end, ChangeGreyGhost, WarpNextStage(1,0,0,0,-1)).
      - Every load: the Nexus traders' state groups set to "in the Nexus" (Yuria 16115, Saint Urbain 16124, Sage
        Freke 16191 -- ROGARN in the scripts --, Patches 16255, Thomas 16350, Boldwin 16440, the info seller 16341;
        not if hostile/dead; Yurt and Mephistopheles left out), and the Monumental's first visit as seen (31, 303,
        34, 36, 8802, 8030): the Maiden's talk script t0615 only levels you up after 303.
      - The Nexus world archstones (OnEvent_0..4) offer the world's next unbeaten boss, "Fight <boss>?", then the
        game's touch animation, NPC warp state and WarpNextStage to the boss map. A cleared world gets the game's
        own menu.
      - A boss map load with a boss pending (flags 4106-4110): its kill / soul / archstone flags cleared before
        the init (the map rebuilds the room with the boss alive), current boss = 4120-4124.
      - Each boss archstone's warp action (OnEvent_<w>) asks "Fight <next boss>?" / "Return to the Nexus?"
        (OnSelectMenu type 2, Yes only: they alternate per touch).
      - Arriving at the Adjudicator: the Shrine of Storms skeletons within 30 m of his fog switched off
        (InvalidCharactor; m03_01 wakes each within 30 m, one lies 2.5 m from the fog). Fool's Idol: her reviver
        (the Revival Enchanter, 500) set dead before the init (390 / 391, as RevivalEnchanterDead_390 does): her
        death only counts with 390 set (OnEvent_5123_call), else she is revived and the cutscene up to her
        archstone (410, region 2030) never comes -- found in the hand test. Arriving in the Nexus
        with a boss current (the Nexial Binding, Evacuate) clears it, so a death there is the game's own.
      - SoloPlayDeath_2 replaced: with a current boss, WarpNextStage back to its fog in body form (no
        SetChrTypeDataGreyNext, 16700 off), the boss reset unless already dead.
      - King Allant: only his fog entry (61) and death (70) are watched, for the timer; the fight and the endings
        are the game's own.
      - The timer events go out as print("BRX ...").
      - "BRX ingame" (1 s after every map load): the timer is hidden until the first one, so not on the title
        screen or character creation.
      - The run timer pauses (asked for: "the timer should pause for loading screens AND for cutscenes"): a pause
        moves the timer's start point forward, so splits and saves are unchanged. Loading: "BRX loading" at the start
        of every map load (BR_MapLoad) and before each of the module's own WarpNextStage calls, until "BRX ingame",
        which gives back its 1 s of play. (DsMenuDlgNowLoading_vf03, the loading dialog's match of the title's
        per-frame vf03, is never called: measured.) Cutscenes: br_mark(2) in the remo camera sampler func_005F71D0
        (fix 80; every frame of an in-engine cutscene). The title screen: br_mark(3) in DsMenuDlgTitle_vf03 (fix 96).
        A step within 60 ms of a mark is still paused; before the first "BRX ingame" of a session nothing counts.
        Each pause is logged ("[bossrush] timer paused 3.1 s (loading screen)"). Checked (scratch sandbox, a copy
        of the rush save, scripted load + DES_WARP_AT): title 16.1 s, not in the game yet 6.0 + 8.9 s, two loading
        screens 3.1 s each left out; 88 s counted in a 130 s session.
        Quitting to the title (2026-11-11; the user: the timer "started on the main menu", where it should be
        hidden and stopped): vf03 runs on PRESS START only, not on the title's menus (New / Load Game), so the 60 ms
        window ran out there and the clock counted; and the timer stayed on screen. Now the first title mark after
        playing makes the run "not in the game" again (g_visible false: paused, the overlay cleared by hide()) until
        the next "BRX ingame". Checked: quit to the title in a test run logs "title screen: timer hidden and paused".
    - make_boss_rush.py also: moves each boss map's archstone warp point (MSB player part) onto its fog region,
      0.5 m up, facing the fog -- landing at the archstone point started the fight (it is in the arena), and a
      teleport after the load made the area stream in at once (texture flashing) and dropped the player through
      False King's floor. False King's fog is on top of elevator 1620 (its platform is the floor there, parked at
      the bottom by his map's init): his point is on the elevator at the bottom and the module rides it up
      (LuaCallStart(1635, 3)). FMG 30 (event texts) gets 16 "Fight <boss>?" in empty slots (the Nexus stones and
      the after-kill box). Boldwin's shop (ShopLineupParam: 32-byte rows, +1 equip type 0 weapon / 3 goods, +4
      item, +8 price): row 9009 = the Dregling Merchant's Firebomb row 1002; rows 9010-9157 = copies of his own
      rows with Turpentine, the 47 named upgrade stones (goods 2000-2057 but the unused 2054) and 100 more base
      weapons / shields / catalysts / talismans / bows / ammo (id % 100 == 0 with an English name, minus the
      wandering-demon placeholders, No Equipment, the unnamed sniper arrow and the Torch, which has no weapon row);
      his talk script t0694.esd (m01.talkesdbnd) opens rows 9000-9099, now 9000-9299 (one int literal: 0x82 +
      little-endian int32). The Nexial Binding (goods 1033: behavior 3110 -> SpEffectParam 3110) and the miracle
      Evacuate (behavior 2008 -> SpEffectParam 1513) have the same effect row but for +0x2C (1 = the souls are
      lost): 0 there, and its yes/no box (goods +0x3C) is Evacuate's "Return to the Nexus?" (10010710) instead of
      "Forfeit all Souls and return?" (10010712).
    - Boldwin also sells every armour piece (72: helms 1xxxxx, armour 2xxxxx, gauntlets 3xxxxx, leggings 4xxxxx,
      minus No Equipment, the black phantoms' sets x9xxxx and the Old Monk's wrappings 180000) and every named
      ring (100-121, 123-126): ShopLineupParam +1 = 1 armour / 2 ring, rows copied from a
      weapon row with the type byte set (BOLDWIN_ARMOUR / BOLDWIN_RINGS, checked against EquipParamProtector /
      EquipParamAccessory).
    - Prices (2026-11-11, from the main PC's rebalance; were 1,000 a weapon / armour piece, 1,500 a ring, 20 ammo):
      WEAPON_PRICE / ARMOUR_PRICE / RING_PRICE in make_boss_rush.py. What normal shops charge where they sell it
      (Brushwood capped), else by tier: best weapons 40,000-75,000, strong 15,000-30,000, solid 2,000-8,000; a full
      armour set split helm 20% / body 40% / hands 20% / legs 20%, top sets 30,000-50,000; rings 5,000-30,000, the
      Ring of Avarice 50,000; pure upgrade stones 5,000 -> 10,000. Against a run's 374,382 souls from the 16 bosses
      at 1x, everything would cost 1,992,200. Checked: all 246 rows Boldwin sells match the tables. Sell-back
      (the item params' own value) not tried in game yet.
    - The Nexial Binding's texts (item.msgbnd FMG 20 description, FMG 24 story; fmg_replace) say the souls are
      kept, in our own words. The game's texts are checked by SHA-256 only and the story keeps its first
      paragraph from the player's own files: nothing from the disc in the repository.
    - Souls multiplier: the launcher's *Boss rush souls* (1x 2x 3x 5x 10x, launcher.ini boss_rush_souls) sets
      DES_BR_SOULS; make_boss_rush.py multiplies NpcParam +0x3C (an enemy's souls) and GameAreaParam +0 / +4 (a
      boss's) by it (capped at 99,999,999), and puts "souls xN" in game_bossrush's stamp, so a change rebuilds it.
      The timer shows "Souls xN" first on its second line (and in splits.txt / results.txt) when N > 1.
      The launcher's default is 2x since 2026-11-11 (the user: "for boss rush can 2x be the default"); without the
      launcher (PLAY.bat, linux/play.sh) it stays 1x unless DES_BR_SOULS is set.
    - The timer is drawn in the game's own font: make_boss_rush.py writes bossrush/timer_font.bin ('BRF1': 64 px
      glyphs from FONT/NA_ENGLISH/dsfont24 via kbm_icons.py's reader, luminance + alpha); ds_boss_rush.cpp lays out
      bare cream / gold text with a soft shadow, bottom centre, as a premultiplied RGBA picture for a new renderer
      image overlay, ps3_overlay_image (rsx_live_draw.c: a 2048x512 texture, 3 upload slots, a blended PSO on the
      swap-chain blit's root signature). It flickered while loading: the overlay took a descriptor table from the
      SRV ring, which can be full on a busy frame (the overlay was skipped) and is recycled at every flush -- it
      now has its own table after the ring (the heap is one table bigger) -- and it sampled a texel past its
      picture (an older, wider one): the UVs are inset to texel centres. Without the font file the 5x7 text
      overlay is used.
    - The BR_GC pacing (collectgarbage every 2 s) is gone: it was for the Penetrator crash, which was fix 101
      (guest setjmp/longjmp), not Lua memory -- the event scripts' heap stayed flat at ~1 MB.
    - Linux: linux/play.sh takes DES_BOSS_RUSH=1 the same way (game_bossrush, bossrush/gamedata, the timer dir).
    - The port (project/ds_boss_rush.cpp; hooks in lifted-code.patch): the scripts' print hook (func_00C02C78)
      passes "BRX" lines on; the per-step hook (func_0001B8D0) calls br_step() and adds queued souls to the player
      game data (*(*(*(TOC[-0x788C] - 0x8000)) + 8), souls at +0x78 after the 8 stat pairs). Real-time timer, state
      saved every 5 s (a restart continues, closed time not counted), splits.txt / results.txt. The clock is drawn
      by a new renderer text overlay, ps3_overlay_set (rsx_live_draw.c: 5x7 font as ClearRenderTargetView rects on
      the swap chain buffer, ONE rect per call -- 58 rects in one call failed fast with 0xC0000409); a no-op on
      the non-D3D12 builds (macOS: no boss rush yet -- mac/play.sh has no DES_BOSS_RUSH).
    - Checked: every step in the user's hand tests; the module against a mock game (all flows: first load, Nexus
      select, reset, death before / after the kill, both archstone boxes, a second Nexus visit, King Allant, the
      tutorial skip; later the Adjudicator's skeletons and the Nexus clearing the boss); make_boss_rush.py --check
      (every shop item asserted to exist in EquipParamGoods / EquipParamWeapon); a scratch release setup updated by
      BUILD.bat with the new patches (runtime + 2 recompiled files re-applied in place) and launched in boss rush
      mode to the title.
101. **Crash in Penetrator's fight: guest setjmp/longjmp (2026-11-07; the user's report: a slash, a
    death and soul pickup):**
    - Mid-fight (a slash, a death and soul pickup, \~1 min in) the game died reading NULL in luaV_execute
      (func_00CCBDD8, r26 = L gone). A log in the lifted longjmp showed one jump just before: from luaD_throw
      (func_00CAE730, lr 0x00CAE768) to a protected call's jmp_buf (setjmp at 0x00CAF1E8). Penetrator's scripts
      raise a Lua error there and the PS3 catches it; the lifted longjmp (func_01674A5C) only loaded r1, r2,
      r13-r31, LR, CR, f14-f31 and returned to its own caller, which carried on with the setjmp frame's registers.
    - The game has 14 setjmp call sites (func_01674938) and \~2,070 longjmp calls: Lua's error handling and
      "try" wrappers on a TLS flag (r13-28104) and TLS jmp_buf (r13-28648) that the allocator longjmps to.
    - Fix (project/ds_guest_setjmp.cpp + lifted-code.patch): each setjmp site arms a host jmp_buf for that guest
      buffer (ds_sj_arm) and host-setjmps on it in the lifted function's own frame; the lifted longjmp, after
      loading the guest registers, calls ds_sj_jump, which host-longjmps there (Win64: Frame = 0, no SEH unwind;
      only lifted frames lie between). Per thread, a stack of armed buffers in call order; arming drops entries
      whose functions returned (deeper host or guest frame, or the same host frame at another guest r1 -- without
      that last rule the stack overflowed 64 entries); the dispatcher's depth / vcall counters are restored on a
      jump. No match = the old fall-through, logged. DES_SETJMP_LOG=1 logs each jump.
    - Checked: the unattended repro (warp into the arena, god mode) crashed \~1 min in before; the user's hand
      test with the fix, \~7 min in the fight with no crash, logged 3 caught Lua errors (stack 4-5 entries).
102. **60 fps on a 180 Hz (or 240 Hz) monitor judders: the vblank lock only took whole multiples (2026-11-07,
    GitHub issue 31: i7-11700K + RTX 5060 Ti, 180 Hz and 120 Hz, "choppy despite high FPS"; 4 reports):**
    - At 180 Hz each 60 fps frame should stay up 3 refreshes; the reports show 3 / 4 / 2 (17-22% at 4), and
      perf_report blames "no CPU-side delay" for most hitches (658 a minute in one): frames ready on time,
      shown a refresh late. The guest's 120 Hz vblank ticks were free-running against the 179.98 Hz display:
      fix 53's lock needed a whole number of ticks per refresh (120 Hz on 120 Hz locks; 120 on 180 is 2 ticks
      per 3 refreshes and did not), so the two clocks drifted past each other -- fix 53's judder again.
    - Fix (boot_main.cpp vblank_ticker): lock when p ticks fit q refreshes for some q <= 4 (the smallest, so p
      and q share no factor): 180 Hz 2:3, 240 Hz 1:2; 144 / 165 Hz still do not fit 60 fps and stay free.
      The display fit's base is just a recent vblank and moves one refresh at a time, so ticks snap to the grid
      every such base shares, steps of refresh / p (each tick q steps on). Snapping to the tick period itself
      from that moving base was the first try: in a test its ticks ran 68.7 instead of 66.7 Hz.
    - Checked (100 Hz monitor, the same 2:3 ratio as 66.667 Hz ticks = 33 fps, present interval 1, 70 s in
      game): free-running 2.6% 2-refresh + 2.6% 4-refresh frames, 51.5 hitches a minute; locked 99.96% 3,
      0.9 a minute. q = 1 (every rate that locked before) runs the same code as before.
    - The 120 Hz report (locked) still has 11.6% frames a refresh late: those present 3-7 ms after the tick
      instead of 0-2 ms, i.e. the render side ran late, in a window (compositor); not addressed here.
103. **Key rebinding in the launcher; "PRESS ENTER KEY" on the title (2026-11-07, GitHub issue 33 "it would be great to
    have the option to customize the controls"; asked for: "you should include the remapping in the launcher" and
    "can it say PRESS ENTER KEY instead of PRESS ENTER BUTTON or press q key"; the user tried it: "hell yeah that
    worked"):**
    - cellPad.c: the souls layout's keys are a table, s_kb (24 actions: 4 move, 4 camera, the 16 buttons; up to two
      keys each; the defaults are the old layout). PAD_KEYS="\<action>=\<KEY>[+\<KEY>];..." replaces an action's keys,
      "\<action>=" unbinds it. Key names = pad_vk_from_name, which now also knows RSHIFT RCTRL ALT RALT CAPS INS DEL
      HOME END PGUP PGDN MB4 MB5 F2-F7 F10 NUM0-9 and the punctuation keys. Letters stay by position (fix 69). The
      menu mouse (fix 89 / 93) reads the mouse buttons themselves (it read "the R1 / L1 bits from LMB / RMB"), and
      clears whatever they are bound to; the capturing click clears the left button's binding.
    - The title's keyboard text (fix 92): ps3_host_start_key_text gives the start action's first key as printed on
      the keyboard (by position), and the hook writes "PRESS \<key> KEY" ("PRESS ENTER KEY", "PRESS Q KEY"; a mouse
      button or a name too long for the 18 units without " KEY": "PRESS LEFT CLICK", "PRESS BACKSPACE") over the 19
      units of "PRESS START BUTTON" (a shorter text ends earlier; the font centres it), and the original back for
      the pad -- only while the units read the original or the last text written.
    - The launcher: the Controls button opens a window with every action and two key slots: click a slot, press a
      key or mouse button (polled with GetAsyncKeyState, so mouse buttons and Space work; Esc cancels; F1 F8 F9 F11
      F12 refused), right-click clears, a key moves off another action, Reset to defaults. Kept in launcher.ini
      [controls]; PAD_KEYS gets the actions that differ from the defaults. A just-bound mouse button / Space is not
      also a click on a slot (500 ms), and focus leaves the buttons while one listens.
    - tools/kbm_icons.py: the icons follow the bindings (launcher.ini [controls]): one icon maker per bound key (mouse,
      symbol keys, arrows, letters, labelled plates; a d-pad on other keys = labelled plates), keys.txt records what
      was drawn, --if-stale draws only when the bindings or VERSION (now 2) changed; the launcher runs it before Play
      (0.1 s when nothing changed), BUILD.bat after a build (setup/build.py: up_to_date).
    - Checked: default bindings = the old icons pixel for pixel (all 3 atlases); a custom set drawn right (Q, Mouse 4,
      Alt, number keys on the d-pad); in game (sandbox, scripted keys): start=Q -> a Q press opens the title menu,
      without the binding it does not; the title reads "PRESS ENTER KEY" / "PRESS Q KEY", centred; the user's test of
      the launcher window and the game.
104. **Flashing, wrong pictures at 2x and above: the scaled present's descriptor table was overwritten while queued
    (2026-11-07; the user: "in 2x res the old monk cutscene is super flashy and wrong", "flashing a lot on the char
    select screen, this is on 2x"; "only happens on 2x and above not on 1x, and its not all the time"; a YouTube
    review of the port named the visual bugs at the higher resolutions too):**
    - Earlier dumps of the 2x surface (105 frames of the save list) never showed it: they read the picture before it is
      shrunk into the window. At 1x the present is a CopyResource; at 2x and up (and a resized / fullscreen window,
      fix 74) the box filter (ld_downsample_to) or bilinear (ld_present_bilinear) DRAWS it into the swap chain buffer,
      sampling the surface through a descriptor table from the per-frame SRV ring (srv_table).
    - Since LD_PRESENT_SPLIT (fix 50, default) the render thread waits after Present only for the frame's own work,
      not for the present's list (that one waits for the display to hand a buffer back). The next frame then resets
      the ring and its draws CopyDescriptors over the same entries -- the queued present sampled whatever texture a
      later draw put in its table. Static screens are the worst case: each frame takes the same number of tables, so
      the next frame's last draws land on the present's. (A full ring also gave no table: no scaled present at all.)
    - Measured: LD_PRES_HAZARD=1 (kept, a test switch) notes the ring table a scaled present takes (or would take)
      and its fence, and counts a later srv_table() handing it out again before that fence passed. 80 s at 2x on the
      title screen (DES_SKIP_INTRO): 8+ such overwrites (fence N, completed N-1).
    - Fix: LD_PRES_TABLES (4) descriptor tables of its own after the ring, used in turn (ld_present_table): the one
      written for a present was last used 4 presents ago, which has finished (each frame waits for its own work
      after Present and the queue runs in order). LD_PRES_OWN=0 = the ring as before.
    - Checked: the 2x run with the fix; the user's test at 2x ("way way way way better"; a flashing menu after
      quitting to it from a game is a separate, older bug, not this one); the patch section
      rebuilt from ps3recomp's blob + main's section and applied both ways (core.autocrlf=true / input).
    - Follow-up (found by the 5800X session): the regenerated section lost the CR of one context line -- upstream
      rsx_live_draw.c has 5 CRLF lines, one is line 7562 (`if (sampled < 0 && LD_DIAG_ENABLED("LD_ALIAS_DBG")) {`)
      -- so the patch failed on an LF checkout (core.autocrlf=false: Linux, Steam Deck, macOS; "patch failed:
      libs/video/rsx_live_draw.c:7559"); autocrlf=true and =input both normalise, which is why the checks missed
      it. The CR is back on that one line. Check a regenerated section with all three settings in an LF worktree
      (git -c core.autocrlf=false worktree add --detach \<dir> HEAD in deps/ps3recomp, then git -c core.autocrlf=
      false|true|input apply --check).
105. **Even frame pacing on 144 / 165 / 75 Hz screens; G-Sync / FreeSync (2026-11-07; a YouTube review of the port
    named frame timing and pacing as its biggest issue; the user picked 72 fps for 144 Hz):**
    - Auto was 60 (50 on \~100 Hz). 60 does not divide 144 or 165 Hz: each frame stayed up 2 or 3 refreshes in turn
      (2.4 on 144, 3-3-3-2 on 165), judder on camera turns -- the most common gaming monitors. The custom rates
      already made every frame stay up exactly K refreshes when K divides the refresh (vsync interval K, fix 43);
      Auto now picks such a rate (PLAY.bat :auto_fps, linux/play.sh auto_fps, launcher auto_fps): 60 when the
      refresh (or the next whole Hz, as Windows reports 59.94 / 143.98 rounded down) is a multiple of 60; 50 on \~100
      Hz; else the highest rate 45-75 the refresh is a whole multiple of (144 -> 72, 165 -> 55, 75 -> 75, 90 -> 45,
      280 -> 70); 60 when none (85, 170 -> 57 via 171). A Steam Deck stays 30.
    - G-Sync / FreeSync could not work: the launcher said vsync-off rates were "fine on G-Sync / FreeSync", but in
      a window a variable-refresh monitor needs a swap chain that allows tearing and DXGI_PRESENT_ALLOW_TEARING on
      a sync-interval-0 Present; without them the flip model composes each frame at the next refresh.
      LD_ALLOW_TEARING=1 (rsx_live_draw.c: IDXGIFactory5::CheckFeatureSupport, DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING at
      creation and in ResizeBuffers, the present flag when the interval is 0). The launcher's "My screen has
      G-Sync / FreeSync" (DES_VRR=1, launcher.ini vrr) sets it and makes Auto 60 with vsync off. Off by default:
      on a screen without VRR it tears.
    - Checked: the Auto choice for 20 refresh rates in both scripts (the batch code itself, extracted into a test
      file) and the launcher's hint; tearing on (this PC supports it) at 60 fps vsync off, with a window resize
      (LD_TEST_CLIENT): no Present / ResizeBuffers failure, 60.0 fps. Not checked here: a 144 / 165 Hz or VRR
      screen (the user's is 100 Hz, where Auto stays 50).
110. **Choppy mouse pans: the camera undid mouse turns a few frames after they were made (2026-11-05, 5800X + RTX 3070,
    60 Hz; user: "spin the camera and it's super choppy"):**
    - The user's recordings (perf6-11-05_*, keyboard + mouse) looked clean: while turning, 99% of frames were up one
      refresh (p99 17.7 ms), steps 16.0-17.3 ms apart, mouse counts per step steady. The problem was what the frames
      showed. LD_VIDEO capture (any ffmpeg: LD_VIDEO_ENC="-vf scale=480:270 -f rawvideo -pix_fmt gray"), frame-to-frame
      mean absolute difference with the HUD masked, a constant-speed pan at the Palace start: stick (rx=200) even,
      1.8% repeated frames, 95% of frames within 1.6x of their neighbours; scripted mouse (PAD_TEST_MOUSE 12 counts a
      poll) 10.7% repeated, 12.7% over 1.6x, a 29-frame cycle. (Image-shift tracking does not work for this camera:
      it orbits the player, so near and far parts of the picture move at different speeds.)
    - Why (DES_MLOOK_LOG=2 per frame, a log at every yaw store, a write watch on cam+0x134, and a per-frame log of
      the labels func_00119670 passed through, stick vs mouse): mouse look adds the counts to the camera's angles at
      loc_0011C7D8 (fix 78), but the camera's own input test at loc_0011C904 (reached from loc_00119B9C in the free
      camera) asks whether the right stick is pushed. Pushed (loc_0011CCD8): hand control, the follow timer
      cam+0x148 restarts. Not pushed: the timer runs down, then (loc_0011D734 -> loc_0011C758) the camera follows on
      its own -- its body trails the player and slides along walls, and loc_0011C96C sets the yaw to atan2(player -
      camera body) (func_00113270). With the mouse the stick is never pushed, so every turn was pulled back to where
      the camera body was: +0.0144 rad a frame for 20 frames, then -0.31 rad in 8, over and over. The stick at the
      same speed: 0.0120 a frame through full turns, loc_0011C96C never moved it.
    - Fix (ppu_recomp_016.cpp, lifted-code.patch; cellPad.c ps3_host_mouse_look_pending): the loc_0011C904 test also
      takes the stick-pushed branch when mouse-look counts are waiting this frame, or were taken in the last 6 frames
      (\~100 ms, gaps between mouse reports). When the mouse stops, the camera goes back to following like it does
      when the stick is let go. PAD_MOUSE_LOOK=0 is unchanged (pending is 0).
    - Merged on main after fix 111 (2026-11-07): same scripted mouse pan on that build: 2 repeated frames of 1800,
      95th percentile 1.07x, 60.0 fps; the walk with mouse turns: no aborts.
    - Result, same scripted mouse pan: yaw +0.0144 every frame through full turns (3 off = the +-pi wrap); video
      repeated frames 193 -> 1 of 1800, frames over 1.6x 228 -> 70, 95th percentile 1.86x -> 1.08x (the stick:
      1.63x); 59.9 fps. Walking with mouse turns and PAD_MOUSE_LOOK=0 runs: no aborts. BUILD from the fix 90 state
      reports both patches current and makes the exe that was measured.
111. **Latria 4-2 53.5 -> 55.7 fps on a 5800X: the SPU dispatcher's no-op PUTLLC skips the lock-line lock
     (2026-11-07, 5800X + RTX 3070, 60 Hz):**
    - Baseline on main 5a72f0d (this PC): the Palace heavy spot (fixes 75/77) is at the 60 cap now (59.7 / 59.4,
      p99 21.6 / 21.9 ms), so Latria 4-2 (fixes 88/90, DES_WARP_AT=140:4,0,998, 150-200 s) is the benchmark: 51.0 /
      52.5 fps, HighGraphics 86-88%, 32.6% of its stack samples in the 0x9023 wait (func_00ACAFA8 + usleep), 10.9%
      in semaphores. Dispatcher ("spu job") RIP: lifted code 49%, spu_channels 32% (spu_wrch 16.6%), coherency 11%.
    - Where the dispatcher's time goes (rdtsc per state in its lifted loop, TEMP probe): the queue protocol --
      4808 -> 3C90/3D18 bookkeeping -> 4618 (WrEventMask 0x400, GETLLAR of the control line 0x01B51080 into LS
      0x13480) -> 4694 (producer word vs the cursor at LS 0x13400; empty -> 5120: RdEventStat, WrEventAck, GETLLAR
      again; else PUTLLC of the unchanged line, a 128-byte GET of the entry line, the entry to LS 0x13560, cursor
      += 16, a 16-byte PUT of the cursor via C358/C438/C490/C408/C418, jump table on the command byte) -- 60%; the
      command handlers 28% (command 33: 11%, 3.5 us each, \~32k/s; 34: 3%; 7 and 8, 83% of all commands: 46 ns
      each); the empty-queue wait 12%. Command 35 (0x9023) takes 3C90's 4130 branch, which PUTs the done words.
    - Fix (runtime/spu/spu_channels.c, spu_coherency.c/.h; lifted-code.patch: spu_0001_at_0176C200 4694): that
      PUTLLC goes through spu_wrch_light. When the SPU did not change the reserved data it cannot change memory:
      it succeeds iff memory still equals the snapshot (the locked compare's answer), PPU reservations on the
      line end first (a stwcx. after it fails as against the exact commit), the reservation is consumed, the
      commit hooks run, and only when another SPU slot (or an unslotted context) or a watch could be on the line
      does it take the lock and notify (spu_coh_line_needs_notify). Diagnostics (spu_wrch_diag_on), the barrier
      sync watch, SPU_LOCKGUARD and SPU_COH_STATS keep the exact path; DES_DISPQ_LIGHT=0 = off. The per-thread
      flag is taken and cleared at spu_mfc_atomic's entry: the taskset-shutdown halt longjmps out of it.
    - A/B at Latria 4-2 (same exe, off / on, alternating, 3 each): 53.5 / 53.5 / 53.4 -> 55.8 / 56.1 / 55.1 fps,
      p99 23.5 / 23.3 / 24.8 -> 22.2 / 22.6 / 22.6 ms, frames over 25 ms 14 / 15 / 24 -> 11 / 6 / 12, HighGraphics
      82-84% -> 74-81%; the reviewed build, 2 each: 54.7 / 55.1 -> 57.1 / 56.8. Tour (Shrine 3-1 x2, Latria 4-1 / 4-2, Boletaria 1-1, Valley 5-1, the Nexus; camera turns
      + a walk at each): every stop 58.8-60 mean, Latria 4-2 58.0 -> 59.3 (worst second 42 -> 53), no aborts or
      halts either way. test_spu_coherency 195 passed, test_mfc_resume_elements OK in all four modes.
    - Review (2 agents: atomic semantics; code paths / builds / diagnostics): no semantic defect -- every reported
      success or failure matches one the exact path could give, nothing is lost. Fixed from it: the PPU break
      moved before the compare; SPU_COH_STATS, the barrier sync watch and SPU_LOCKGUARD take the exact path; the
      PPU break goes through spu_coh_break_ppu_line (no second, non-weak declaration of ppu_resv_break_line).
      Accepted (latency only): a store racing the compare can leave a stale SPU_EVENT_LR (one extra empty-queue
      pass); a late notify can cost a peer one retry.
    - Tried, dropped: a light GETLLAR too (copy + snapshot without publishing a holder slot or fencing). The
      dispatcher then read a bad queue entry within a minute -- HALT-ASSERT at 0x0C614 (a DMA helper, r3 =
      0xC4FCC970) or at 0x03E88, then HighGraphics spins in the 0x9023 wait forever. Light PUTLLC alone never did
      (DES_DISPQ_LIGHT bit test). Not understood yet: something depends on the published reservation beyond the
      LR event (rdch/rchcnt of RdEventStat already poll the snapshot). A first version also left the flag set
      after the halt longjmp, which made every later atomic on that host thread light.
    - Next: a native pop for the queue protocol (and commands 7 / 8), on an A/B switch with a lifted-vs-native
      compare mode, once the GETLLAR dependency above is understood.
112. **Latria 4-2 52.3 -> 58.5 fps on a 5800X: the SPU dispatcher's per-command chain runs as one native loop
     (2026-11-08, 5800X + RTX 3070, 60 Hz):**
    - Fix 111's probe put the queue protocol at 60% of the dispatcher's time: per command a chain of \~15 small lifted
      functions (4808 with the 3C90/3D18 bookkeeping, 4618 GETLLAR, 4694 compare / PUTLLC / entry GET, the cursor PUT
      through C358/C438/C490/C408/C418, the jump table; commands 7 and 8, 83% of all, run 4958 / 49C0+4A08 and come
      back to 4808), each hop a lifted call or tail call with the drain loop's bookkeeping around it.
    - Fix (lifted-code.patch, spu_0001_at_0176C200): des_dispq_native, hooked at the top of func_00004808, is those
      functions' own bodies copied statement for statement by a generator (scratch gen_dispq.py, kept out of the
      repo); only the transfers changed: tail calls inside the chain are gotos (pc set as SPU_DIRECT sets it), the two
      host calls (3C90 at 0x4818, C358 at 0x4734) jump to their callee and return to a label that restores the image id
      as spu_img_restore does, SPU_RET inside them sets pc = r0. Every channel / MFC operation is still spu_wrch /
      spu_rdch (fix 111's spu_wrch_light included), so reservations, events and DMA behave as before.
    - It hands back exactly where the lifted code transfers: at 4808 every 256 commands (the drain loop gets its step)
      and whenever 3C90 would leave its inlined call (3D68: LS[0x13384] <= LS[0x13388], no free job slot; 4130: command
      35 = 0x9023's done words) -- both tested from local store before any side effect; at 5120 after 64 empty polls;
      at every handler other than 7 and 8 (the indirect branch, as before). Commands 7 / 8 are entered directly only
      when the indirect branch would be a plain lookup (no policy module, resident task / overlay / module image, the
      lookup returns this image's handler). It runs only while the tail-call path would be taken anyway: direct
      transfers on, a step counted, interrupts off, lockstep off, no stack-reset hint on its 15 entries; gcc / MSVC
      builds (no musttail) never take it. DES_DISPQ_NATIVE=0 = the lifted chain.
    - A/B at Latria 4-2 (same exe, off / on, alternating, 3 each): 52.4 / 52.1 / 52.3 -> 58.3 / 58.6 / 58.5 fps, p99
      25.5-27.0 -> 23.7-23.9 ms, frames over 25 ms 38 / 47 / 59 -> 14 / 10 / 8 (this batch ran with the vblank thread
      spinning, NOTES fix 111 / Windows 26300, in both modes); the first build, another batch: 54.8 / 57.0 -> 58.3 / 59.4
      / 59.8, HighGraphics \~77% -> 59%. Tour (Shrine 3-1 x2, Latria 4-1 / 4-2, Boletaria 1-1, Valley 5-1, the Nexus;
      turns + a walk): every stop 59.0-60, no aborts, halts or [dispq] lines either way.
    - Review (2 agents: equivalence with the lifted chain; liveness + builds): no semantic defect; bounded loops, no
      recursion (hand-offs only set the trampoline), stop requests still reach it (every pass reads channels). Changed
      from it: the direct entry to 7 / 8 needs the plain-lookup test; the inlined calls leave pc as the host call did;
      no pc write on entry. Accepted: the steps counter advances differently (only zero / non-zero is used).
    - Next: the channel operations themselves (spu_wrch / spu_rdch per LSA / EAL / size / tag write) as direct field
      writes, one at a time with A/B; then the cmd 33 / 34 handlers (11% / 3% of the dispatcher).
113. **Latria 4-2 uncapped 61.8 -> 65.2 fps on a 5800X: four more SPU channel writes skip spu_wrch
     (2026-11-08, 5800X + RTX 3070, 60 Hz):**
    - After fix 112 the dispatcher ("spu job") is still HighGraphics' critical path (uncapped Latria: HighGraphics 98%
      busy, 38% of its samples in the 0x9023 wait). Its RIP profile: des_dispq_native 25%, spu_wrch 18%,
      mfc_do_transfer 6%, mfc_channel_write 5%. Fix 34's inline channel path in lifted code (spu_helpers.h) already
      covers LSA / EAH / EAL / size / tag / tag mask; the per-command MFC_Cmd (the entry GET, the cursor PUT),
      MFC_WrTagUpdate (twice) and SPU_WrEventMask writes still went through spu_wrch: the diagnostics test, the
      atomic-command classification in spu_mfc_atomic, channel_is_mfc and the switch, each time.
    - Fix (runtime/spu/spu_helpers.h, spu_channels.c): with spu_wrch's fix 77 diagnostics off -- its lazy flag is now
      the exported g_spu_wrch_diag; -1 = not looked up yet, so the first write still goes through spu_wrch and looks
      them up -- the lifted fast path does SPU_WrEventMask as the field store, channel 69 as the no-op it is in
      spu_wrch, MFC_WrTagUpdate through spu_wrch_mfc_tagupd and a non-atomic MFC_Cmd through spu_wrch_mfc_dma. Those
      two are spu_wrch's own statements for those channels in the same order (mfc_channel_write, then the tag event
      and wake; for a DMA command spu_mfc_atomic only cleared fix 111's flag and returned 0). GETLLAR / PUTLLC /
      PUTLLUC / PUTQLLUC (compared on the full 32-bit value, as spu_mfc_atomic does) still go through spu_wrch. It
      applies to every lifted SPU image, not only the dispatcher. SPU_NO_CHANNEL_FAST turns the whole path off.
    - A/B at Latria 4-2 uncapped (PS3_VBLANK_HZ=480 DES_MAX_FPS=240 LD_PRESENT_INTERVAL=0; main bd25367 vs this,
      alternating, 3 each): 61.0 / 62.1 / 62.3 -> 65.0 / 65.2 / 65.5 fps, p99 20.6-22.2 -> 19.5-20.5 ms.
      At the 60 cap, 2 each: 58.9 / 58.8 -> 59.2 / 59.2, frames over 25 ms 6 / 5 -> 1 / 2. Tour (Shrine 3-1 x2,
      Latria 4-1 / 4-2, Boletaria 1-1, Valley 5-1, the Nexus; turns + a walk): every stop 59.2-60 mean, no aborts,
      halts or [dispq] lines.
    - Review (2 agents + a completeness critic: exact equivalence per channel; builds, links, tests, patch): no
      divergence. Noted: with SPU_LOCK_SITES the lock-line acquisitions of plain PUTs are attributed to
      spu_wrch_mfc_dma instead of spu_wrch (counts unchanged); the externs are C-linkage only for C (no C++ unit
      defines SPU_USE_DISPATCH_MT).
114. **The SPU dispatcher's GETLLAR / PUTLLC skip spu_wrch, and commits skip wake-up scans that cannot match (2026-11-08, 5800X + RTX 3070, 60 Hz):**
    - After fix 113 the dispatcher's reservation protocol is the next block (uncapped Latria, its RIP profile):
      spu_wrch 15% -- by now almost only the GETLLAR and light-PUTLLC bodies of spu_mfc_atomic, each behind
      spu_wrch's full prologue and the four-way command classification -- plus spu_coh_reserve_fast 3.7%,
      spu_taskset_line_committed 1.6%, spurs_commit_hook 1.3% and spu_taskset_is_down 1.0%. Per command: two
      spu_wrch prologues, two taskset-down calls, and after the PUTLLC two scans (parked taskset tasks; event
      flags and SPURS instances) that can never match the queue line 0x01B51080.
    - Fix (runtime/spu/spu_channels.c, spu_helpers.h, spu_workload.c, spu_coherency.h; libs/spurs/cellSpurs.c):
      - spu_mfc_atomic's body after its classification is spu_mfc_atomic_line (one always_inline function, so its
        function-local statics stay single objects); with spu_wrch's diagnostics off (g_spu_wrch_diag == 0) the
        lifted fast path sends GETLLAR / PUTLLC to spu_wrch_mfc_getllar / spu_wrch_mfc_putllc and spu_wrch_light
        takes the same shortcut for its PUTLLC -- the same statements as spu_wrch -> spu_mfc_atomic for those
        commands, including fix 111's flag (taken and cleared before the body). PUTLLUC / PUTQLLUC still go
        through spu_wrch.
      - A commit-interest filter: one bit per line index mod 2^15 (g_spu_commit_interest, set-only). Every writer
        of a key a post-commit scan matches marks that line first -- spu_taskset_parked_add (the taskset's
        signalled line), cellSpurs ef_sync_alloc (the event flag) and spurs_initialize_common (the SPURS
        instance) -- with a release fence before the key store. A commit whose line bit is clear skips
        spu_taskset_line_committed and g_spu_line_commit_hook: their scans could not have matched. Any new hook
        or key writer must mark its lines the same way.
      - spu_taskset_is_down's memo hit is tested inline in the atomic body (the same reads in the same order;
        the scan stays out of line with the generation already loaded).
      - Not done: a cheaper GETLLAR fence -- this clang already emits a locked stack OR, not MFENCE.
    - A/B at Latria 4-2 uncapped (fix 113 vs this, alternating, 3 each): 63.0 / 63.6 / 65.5 -> 64.1 / 64.7 / 65.2 fps
      (a noisy batch: the vblank thread's spin, fix 111, came and went). Fixes 113 vs 114-116 together, 3 each:
      65.0 / 65.2 / 65.1 -> 65.6 / 65.7 / 65.9 fps, render CPU 10.7 -> 10.2 ms/frame.
    - Review (3 agents + a completeness critic: equivalence of the entries and the memo; every key writer and
      hook installer for the filter, x86 / aarch64 ordering; builds and POSIX fixtures): no divergence, race or
      build break. Noted: with SPU_LOCK_SITES the GETLLAR / PUTLLC lock sites are attributed to the new entries
      (counts unchanged); ef_sync_free's transient (initialized, ea = 0) state no longer gets a wake for guest
      line 0 (unreachable; it was a wake on a critical section being deleted).
115. **Boletaria 1-1 render CPU 12.1 -> 11.8 ms/frame on a 5800X: per-draw pipeline lookup without scans or repeat
     decodes (2026-11-08, 5800X + RTX 3070, 60 Hz):**
    - Boletaria 1-1's start (warp 2,0,999; \~1000-1200 draws) is limited by the render thread, not the PPU / SPU side:
      frames whose render CPU passes 16.7 ms miss the vblank (avg 12.4 ms, slow frames 15-21 ms). Its stack samples
      there: sink_end_impl 52% inclusive, get_pso 7.8%, fetch_batches_hoisted 11.4%, texture_srv_slot 5.0%.
    - Fix (libs/video/rsx_live_draw.c, the D3D12 renderer's per-draw path; presentation untouched):
      - get_pso found a pipeline by scanning g.psos front to back (nothing is ever removed, so the scan grows over a
        session). A hashed index (g.pso_index, linear probing at load <= 0.5) returns the same slot: keys are unique
        (an entry is appended only after its lookup missed) and slots never move. LD_PSO_INDEX=0 = the scan.
      - get_pso decoded the 16 texture units up to three times (cube mask, shadow compare, UNNORM sizes); once now.
      - get_pso's vertex-program memo (fix 48) is shared with ld_current_vertex_layout, which re-ran the input
        analysis and the size walk on every draw, and memoises the branch-bit scan too (same values; keyed on the
        start slot and rsx_dispatch_vp_generation; reset at renderer init / shutdown, whose memsets of vp[] do not
        bump the generation).
    - A/B at the 1-1 arrival (fix 114 vs this, alternating, 3 each, 150-170 s): render CPU 12.0 / 12.1 / 12.1 ->
      11.9 / 11.7 / 11.8 ms/frame; walking (170-200 s, warm caches) frame-time jitter 1.17 / 1.05 -> 0.90 / 0.88 ms.
    - Review (2 agents + critic): no output change, race or build break. Noted: under YZ_PERF_PROFILE pso_probes counts
      index probes instead of scan steps.
116. **Texture and sampler binding without scans or per-call heap queries (2026-11-08, 5800X + RTX 3070, 60 Hz):**
    - More per-draw work in the texture / sampler binding (libs/video/rsx_live_draw.c), all with identical results:
      - sampler_slot / sampler_slot_tp scanned every sampler key and sampler_table compared the draw's 16 sampler slots
        with every table in the ring (up to 128 memcmps). Verified hints go first: keys and ring tables are unique in
        their live range, so a hint that still holds the same key / slots is exactly the scan's answer.
      - texture_srv_slot's lookup memo (fix 55) indexed on the low bits of a product of the offset, so height and
        location fell out and textures at aligned offsets shared a few slots and fell back to the full scan. Now a
        mixed hash of all eight key fields, 4096 slots; a hit is still checked field by field.
      - The descriptor signature (a byte-wise FNV-1a of the draw's 32-48 descriptor slots, \~500-770 cycles) was
        computed on every draw for the recent-draw crash history only. The ring keeps the slots and
        ld_dump_recent_draws computes the same value when it prints.
      - sink_end_impl decoded all 16 texture units to find the enabled ones; it tests the enable bit (control0 bit
        31, what rsx_dsp_get_texture reports as enabled) first.
      - srv_cpu / smp_cpu / srv_table / sampler_table asked the descriptor heaps for their start handle on every call
        (\~20 COM calls per draw); the starts are read once when the heaps are created.
    - A/B at the 1-1 arrival (fix 115 vs this, 150-170 s): render CPU 12.8 -> 12.5 / 11.6 ms/frame, 58.9 -> 59.1 /
      59.9 fps (one fix 115 run with the display coming back on is left out). With fixes 114 and 115, Latria 4-2
      uncapped 65.1 -> 65.7 fps (fix 114's entry).
    - Review (2 agents + critic): no output change, race or build break; every writer of the sampler keys, ring tables,
      texture keys and descriptor heaps checked. Noted: with LD_MEMO_CHECK=1 the texture memo's check counter moves
      at a different rate (more memo hits).
117. **Render thread -1 ms/frame: the FIFO walker hands the live renderer whole runs of method words (2026-11-08, 5800X + RTX 3070, 60 Hz):**
    - With the live renderer on, every FIFO data word took the walker's per-word loop (cellGcmSys.c): about a dozen
      env-gated diagnostic tests, gcm_io2ea, rsx_live_draw_method (its trace / serialisation / readiness / movie-mode
      checks, an ld_occ_method call, rsx_dispatch_method) and gcm_3d_method -- at Boletaria 1-1 \~150k words a frame,
      the walker plus method dispatch \~18% of the render thread's samples.
    - Fix (libs/video/cellGcmSys.c, rsx_dispatch.c/.h, rsx_live_draw.c):
      - rsx_dispatch_method_run: a header's words in one call. A method rsx_dispatch_method would only store (seen /
        regs) is stored directly, the transform-program and -constant upload windows run their own statements (the
        constant window only with RSX_CONST_LOG off); everything else is rsx_dispatch_method and the run returns
        after it (a sink, an immediate-mode fold or vertex may follow). Movie mode and readiness are re-checked
        before every word.
      - ld_method_run (registered as g_gcm_live_method_run at renderer init; LD_METHOD_RUN=0 = not registered)
        sends a word through rsx_live_draw_method whenever one of its other paths could apply (vertex-state trace,
        movie composite / debug layer, not ready, movie mode, an occlusion method), else through the run. The
        occlusion filter is tested inline before ld_occ_method is called.
      - The walker uses it when the live renderer is the only reason for the per-word loop (no GCM_* /
        RSX_LIVE_FEED_DBG diagnostic, no draw-engine mirror, no legacy state; subchannel 0, or 1 without
        GCM_SUBCH1_2D; one 1 MB IO page): runs of words gcm_3d_method does nothing for go to the run; the other words
        (SET_REFERENCE, report DMA / GET_REPORT, notify / semaphore / label methods) go word by word through
        rsx_live_draw_method then gcm_3d_method as before.
    - A/B on one exe (LD_METHOD_RUN=0 / on, alternating, 3 each): Boletaria 1-1 arrival render CPU 11.7 / 11.5 / 11.4 ->
      11.0 / 10.4 / 10.3 ms/frame, walking jitter (warm) 0.99 / 0.91 -> 0.78 / 0.85 ms; Latria 4-2 uncapped render
      CPU 10.3 / 10.4 / 10.2 -> 9.3 / 9.4 / 9.5 ms/frame at the same fps (64.5 -> 64.8: Latria is bound by the SPU
      dispatcher, not the render thread). Tour: every stop 59.2-60 mean, no aborts or halts.
    - Review (2 agents + critic): no output change, race or build break. Noted: like the existing non-live fast
      path, the run reads FIFO words from guest memory directly, so a PPU read-watch on FIFO addresses
      (vm_read32's hooks) no longer sees them.
118. **Render thread: per-draw D3D12 state calls that repeat the last draw's are skipped (2026-11-08, 5800X + RTX 3070):**
    - sink_end_impl recorded \~15 state calls on every draw (render targets, descriptor heaps, PSO, root signature,
      sampler table, viewport, scissor, stencil ref, topology), most of them setting what the list already held, and
      decoded the surface registers up to four times plus a full decode_render_state for two zeta-counter bits.
    - Fix (libs/video/rsx_live_draw.c): g.gs remembers what sink_end_impl last recorded on g.list; a call that would
      set the same value is skipped (render targets compared by RTV/DSV handle AND resource pointer -- a recreated
      surface or zeta gets a new resource, and the old one is only released after a flush, so a pointer cannot be
      reused while g.gs holds it). g.gs is dropped when g.fence_value changes (every list Reset follows a fence bump)
      or g.gfx_epoch does -- bumped by ld_downsample (guest blits), ld_scaled_blit, zdepth_snapshot and zdepth_argb,
      the only other recorders of graphics or compute state; the present path's ld_downsample_to /
      ld_present_bilinear are always followed by the present flush (not edited: presentation is the other machine's
      area). CBV b0/b4 and tables 1/3 stay unconditional (fresh every draw). One surface decode per draw; the zeta
      counters read the two registers (with LD_NO_DEPTH) directly. LD_STATE_ELIDE=0 = every call, as before.
    - A/B on one exe at the 1-1 arrival (LD_STATE_ELIDE=0 / on, 3 each): render CPU 10.6 / 10.3 / 10.3 -> 10.2 / 10.2 /
      10.3 ms/frame -- small: the driver already filters most repeated state.
    - Review (2 agents + critic): no output change, race or build break; every recorder of state on g.list and every
      list Reset checked. Noted: with a debug layer / PIX the recorded setter count drops.
119. **Latria 4-2 uncapped 63.4 -> 65.4 fps on a 5800X: the SPU dispatcher's plain DMAs skip the MFC engine's general path (2026-11-08, 5800X + RTX 3070):**
    - Every plain DMA of lifted SPU code (fix 113: spu_wrch_mfc_dma) still went through mfc_channel_write's switch,
      mfc_submit and mfc_do_transfer: \~20 lazy getenv / diagnostic tests, title hacks, the malformed and EA-commit
      checks, a 5-argument out-of-line call with a large frame. At Latria 4-2 the dispatcher (\~4M DMAs and tag updates
      a second) spent \~15% of its time there.
    - Fix (runtime/spu/spu_dma.h, spu_channels.c): four blocks move verbatim into static inline helpers --
      mfc_get_ls_watch, mfc_put_coherent (the reserved-line copy and notify), mfc_put_sync_watch (its log cap) and
      mfc_repeat_watch (mfc_submit's repeat watchdog with its thread-local and static state) -- so the old path and the
      new one run the same code and share the same objects. mfc_submit_lean handles a plain GET (0x40) or PUT (0x20)
      outside every special case (DMA diagnostics on, policy-module trace, the YDKJ cri-chain pair, malformed,
      EA < 0x10000, outside LS, 368-byte GETs whose EA feeds the DSP-image log, the wws-batch probe, a PUT into the
      POISON region, an EA page not yet marked committed) with exactly mfc_submit's and mfc_do_transfer's remaining
      statements in order. spu_wrch_mfc_dma uses it unless SPU_MFC_LEAN=0, any of the DMA-related diagnostic
      variables is set, the barrier sync watch is armed, SPU_LOCKGUARD is on or an LS watch exists;
      spu_wrch_mfc_tagupd likewise sets the tag status directly (mfc_tag_wait) instead of mfc_channel_write.
    - A/B on one exe at Latria 4-2 uncapped (SPU_MFC_LEAN=0 / on, alternating, 3 each): 63.5 / 63.7 / 63.1 -> 64.6 /
      65.8 / 65.7 fps, p99 21.7-22.0 -> 20.0-20.6 ms. Tour (with fix 118): every stop 59.3-60 mean, no aborts or halts.
    - Review (2 agents + critic): no divergence, race or build break; the moved blocks are byte-identical and their
      statics stay one object per TU. Noted: the lean path starts after the first exact transfers settle the LS-watch
      count and the SPU_LOCKGUARD gate; with SPU_LOCK_SITES the PUT path's lock sites may be attributed to
      mfc_put_coherent.
120. **Latria 4-2 uncapped 65.7 -> 67.5 fps on a 5800X: GETLLAR reads the reserved line once (2026-11-08):**
    - An instruction-level profile of the dispatcher (llvm-objdump of the exact exe against its RIP samples) put
      spu_wrch_mfc_getllar at 11.8% + spu_coh_reserve_fast 3.5%, and showed two things in it:
      - the taskset-down memo hit (fix 114) costs \~3.6%: under clang-cl every extern thread-local access carries an
        on-demand TLS guard and its own TLS-base chain, five of them per GETLLAR;
      - the snapshot copy `memcpy(ctx->resv_line, ls, 128)` was compiled as a SECOND read of guest memory (clang
        forwarded it through the first copy), on both the lock-free and the locked path -- the stale-LS / fresh-
        snapshot window the comment above the copy describes, back in the binary.
    - Fix (runtime/spu/spu_channels.c, spu_workload.c, spu_context.h):
      - the line is read once, with volatile 16-byte vector loads, and each 16 bytes is stored to LS and to the
        snapshot from the same register (checked in the disassembly: 8 loads, 16 stores, no memcpy);
      - the memo is one thread-local struct (struct spu_ts_memo), so a lookup is one TLS access;
      - the [spu-spin] counter is one thread-local struct and its report is a cold function (same text, same point).
    - A/B at Latria 4-2 uncapped (fix 119 vs this, alternating, 3 each): 64.6 / 66.5 / 66.1 -> 66.5 / 67.9 / 68.1 fps.
      Tour: every stop 59.2-60 mean, no aborts or halts.
    - Review (2 agents + critic, with the disassembly): no divergence, race or build break; only spu_wrch and
      spu_wrch_mfc_getllar contain the copy, both with one read. Not done: building C with /Zc:tlsGuards- (would remove
      the TLS guards everywhere; needs its own review).
121. **Two SPU helpers without store-forwarding stalls (2026-11-08, 5800X):**
    - The instruction-level profile of fix 120 showed failed store-to-load forwards in commands 7 / 8 (spu_cwx: the
      scalar form stored the 16-byte base pattern, then one word over it, and the shufb that follows read all 16) and
      wherever a channel read returns a preferred-slot value (spu_make_preferred_u32: memset 16, store 4).
    - Fix (runtime/spu/spu_helpers.h, spu_context.h): spu_cwx(a, b) is spu_cwd(a, b's word) -- the same position, so
      it takes cwd's SSE4.1 / NEON form; spu_make_preferred_u32 builds the value with one movd on x86-64. Bit-identical.
      spu_cwd_ref (the scalar builds) now adds unsigned: cwx passes a full register, and a signed add could overflow.
    - A/B at Latria 4-2 uncapped (fix 120 vs this, 3 each): 67.4 / 68.4 / 67.9 -> 68.4 / 68.3 / 68.2 fps (small).
      Tour: every stop 59.2-60 mean, no aborts or halts.
    - Review (2 agents): bit-identical on every build branch; the scalar-path signed overflow found there is fixed.
122. **The four fast VMX float ops without the scalar fallback's register saves (2026-11-08, 5800X):**
    - Paired RIP profile at Latria 4-2 uncapped (the dispatcher and HighGraphics sampled back to back; HighGraphics
      waits on the dispatcher 29% of the time): vmx_vaddfp 2.8%, vmx_vmaddfp 2.4% and the other float helpers \~2% of
      HighGraphics' in-exe samples, each an out-of-line call whose prologue saved and restored xmm6-xmm14
      (callee-saved on Windows) only because the per-lane scalar fallback sat in the same body.
    - Fix (runtime/ppu/ppu_vmx.h): vaddfp / vsubfp / vmaddfp / vnmsubfp keep their fast path (fix 54) in a static
      noinline wrapper and call the scalar form through a separate noinline cold function. Same functions under the
      same conditions; only the code layout changed. Tried first: letting the wrapper inline into lifted code, which
      was 1.4% SLOWER (65.7 -> 64.8 fps, 3 each; the big lifted functions then save vector registers on every entry).
    - A/B at Latria 4-2 uncapped (3 each, rotating with fix 124): 67.5 / 67.6 / 67.2 -> 67.4 / 67.8 / 67.1 fps --
      no measurable change; kept for the smaller code (exe 319.6 -> 297.3 MB).
123. **No on-demand TLS init guards in C++ (2026-11-08, 5800X):**
    - clang-cl (as MSVC since VS 2019) checks the CRT's __tls_guard, and calls __dyn_tls_on_demand_init when it is
      clear, in front of every access to an extern thread_local. The lifted code reads g_trampoline_fn after every
      guest call (DRAIN_TRAMPOLINE), so the exe carried 872k of these checks; the PPU loader's indirect-call path
      had five per call.
    - Fix (project/CMakeLists.txt): /Zc:tlsGuards- for C++ in every target (add_compile_options before the runtime
      subdirectory). The guard exists for DLLs loaded after their threads started; in an exe the CRT's TLS
      callback initialises each thread as it starts. The only C++ thread_local with a constructor or destructor
      (ppu_loader.cpp's cb_slot_owner) is constant-initialised. exe 297.3 -> 273.2 MB.
124. **The TOC check after every guest call made inline (2026-11-08, 5800X):**
    - DRAIN_TRAMPOLINE called ds_toc_check (project/stubs.cpp) after every lifted call site -- 1.2% of
      HighGraphics' samples in the call alone, for a check that returns at once unless r2 is off.
    - Fix (patches/lifted-code.patch, all 129 PPU chunks): the macro compares r2 with the three TOCs itself and
      calls ds_toc_check only when it matches none, so the report is unchanged.
    - A/B with fix 123 (Latria 4-2 uncapped, 3 each, rotating): 67.4 / 67.8 / 67.1 -> 69.0 / 68.7 / 68.9 fps (+2.1%).
    - Review of 122-124 (3 agents, one per change, adversarial verify): no findings.
    - Tried and dropped (it was going to be fix 125; the number stays unused): moving ps3_indirect_call's
      PPU_CSCHECK / PS3_ICALL_GATE half out of line (its 400-byte buffer gives every guest function-pointer call
      a 0x268-byte frame and a stack cookie) was 2.8% SLOWER (69.4 / 69.2 / 69.4 -> 67.3 / 67.9 / 66.9 fps), cause
      not found.
    - Tour (7 stops, fixes 122-124): every stop 58.9-60 mean, no aborts or halts.
126. **Host threads reused for short SPURS tasks (2026-11-09, 5800X):**
    - Demon's Souls starts \~1000-1500 short SPURS tasks a second (taskset 0x179ED800 tasks 0-3 running images 10 and
      7, taskset 0x18394800 images 3 / 4 / 6), and spu_workload_dispatch_async gave each a new host thread:
      CreateThread with a 256 MB stack reservation, then thread start and exit in every loaded DLL (the graphics
      driver's included). In test logs these are the "dispatch HIT (async) ... spawning thread" lines.
    - Fix (runtime/spu/spu_workload.c, Windows): a finished task thread parks for up to 2 s on an idle list and runs
      the next task. A task never waits for a thread: with none idle, the dispatcher creates one as before, so the
      thread count is the peak number of tasks at once and tasks that wait on each other cannot starve. Between
      tasks the thread does what its exit did (the forget-range calls) and puts back the per-run thread-locals a new
      thread starts with (spu_async_task_tls_reset; spu_channels_task_tls_reset clears the DMA repeat watchdog and its
      log counts -- moved to file scope in spu_dma.h -- the cri task's EXIT count and fix 111's flag). A thread a deep
      task left with more than 16 MB of committed stack exits instead. SPU_TASK_POOL=0 = a thread per task.
    - Audit of every thread-local on the task path (3 agents + adversarial verify) found the watchdog and the cri
      count. Review of the code (2 lenses + verify) found a real race in the first version: a dispatcher taking a
      thread just as its 2 s wait timed out left a signal on the event, and that thread could later exit while
      still listed. Fixed: the not-listed path always consumes the signal; a wake without a job aborts.
    - A/B at Latria 4-2 uncapped (same exe, SPU_TASK_POOL=0 / 1, 3 each): 67.7 / 69.1 / 68.2 -> 70.5 / 71.3 / 71.1 fps
      (+3.9%); process CPU 488% -> 443%. Fixed build, 2 each: 68.7 / 69.4 -> 72.1 / 71.8.
    - Tour (7 stops): every stop 59.2-60 mean, no aborts or halts. Boletaria 1-1 (load-in, walk, turn): 59.9 fps, p99 19.1 ms, worst frame 49.9 ms (fix 124 build: p99 19.7, worst 112 ms).
    - Not changed: the perf log's per-thread CPU table now lists "spu job" pool threads (short threads were never
      seen), so its numbers do not compare directly with older logs; SPU_TASK_POOL=0 gives the old picture.
127. **SPU gather-bits ops without store-forwarding stalls (2026-11-09, 5800X):**
    - Instruction profile of the dispatcher while HighGraphics waits on it (fix 126 build, paired samples): its 8E18
      loop (8% of that time) and 7348 stalled on failed store-to-load forwards. spu_gb's x86 form was the scalar
      reference -- a zero vector with word 0 stored over it -- which clang compiled into a 4-byte store, and the
      ceqi / and that reads the register next loads all 16 bytes.
    - Fix (runtime/spu/spu_helpers.h, x86 block only): spu_gb, spu_gbh, spu_gbb (shift each element's LSB to its
      top bit, reorder, movemask) and spu_orx (two shuffle-ORs) build their one-word result in a register (movd), so
      the register is stored whole. Checked against the _ref forms: 80 M random and LSB / mask-pattern inputs each,
      with -mavx2 and with -msse4.1, 0 mismatches.
    - A/B at Latria 4-2 uncapped (fix 126 vs this, 3 each): 73.2 / 73.2 / 73.2 -> 73.5 / 74.8 / 73.3 fps (small).
      Tour: every stop 59.3-60 mean, no aborts or halts.
128. **First-sight pipelines built off the render thread: pop-in instead of freezes (2026-11-09, 5800X; the user
     chose this visible change):**
    - The remaining hitches walking into Boletaria 1-1 were the driver's CreateGraphicsPipelineState for pipelines
      never seen before: 20-50 ms each, up to 12 in one frame (176 ms). Shaders already compiled (disk cache), so
      fix 62 built them right on the drain thread. Once the driver cache has them they take \~1 ms, so only a first
      visit to an area (or a new driver) hitched -- 13 and 18 frames over 60 ms in two cold 1-1 runs.
    - Fix (libs/video/rsx_live_draw.c): LD_PSO_ASYNC_CREATE (default on; 0 = fix 62 as it was) sends those builds
      to fix 62's workers too (default 4 workers instead of 2), and their draws skip until ready: the object shows
      a frame or a few late. A driver-only build first gets up to LD_PSO_WAIT_US (default 3000) per frame of
      waiting, so warm builds still show at once. Never skipped (built or waited for, as before): display-buffer
      targets and full-screen passes (fix 62), plus draws into a colour target no draw rendered into this frame or
      the last (a render-to-texture done once and sampled later would otherwise be lost, not late), depth-only
      passes (a skipped shadow map changes the receivers' pipeline keys -- the whole lit scene would blink), and
      draws inside an occlusion count. The live-draw test harness sets LD_PSO_ASYNC_CREATE=0 (one-shot draws).
    - Review (2 lenses + verify) found the one-shot render-to-texture loss and the shadow-map blink (both fixed as
      above); the rest was within the pop-in trade-off or refuted.
    - Cold 1-1 (a fresh exe name per run, so the driver cache is empty), 140-290 s, frames over 60 ms: off 13 / 18,
      worst 292 / 316 ms; first version on 5 / 4, worst 159 / 123 ms, almost all at the load-in itself (141-145 s).
      After the load-in (146-290 s): off 9 / 14 frames over 60 ms (worst 167 / 220 ms); this version 3 / 2 (worst
      94 / 75 ms) with no render-thread pipeline wait after 146 s -- what is left is not a pipeline build.
    - Tour (7 stops): every stop 59.1-60 mean, no aborts or halts.
129. **Slow GPU submits and fence waits in the perf log; what the last 1-1 stalls are not (2026-11-09, 5800X):**
    - After fix 128, warm 1-1 runs still had 0-4 whole-frame stalls (60-190 ms) on the walk, with no perf-log line
      from any thread during the gap and the render thread leaving rsx_live_draw_present -> ld_kick_now.
    - Diagnostic (libs/video/rsx_live_draw.c, always on, a QPC read per submit): "ecl k|f \<ms> vram \<use>/\<budget>
      sys \<use>/\<budget>" for an ExecuteCommandLists of 10 ms or more (kick / flush) and "fwait p|f \<ms> ..." for a
      fence wait of 30 ms or more, with the adapter's memory use and budget in MB (IDXGIAdapter3, now fetched in
      every build). WDDM makes a list's resources resident inside ExecuteCommandLists, so a long one near budget is
      paging. The notes also land in players' F8 recordings (REPORT.bat).
    - Findings: in 8 instrumented warm 1-1 runs not one slow submit or fence wait was logged; Present and the GPU
      wait in the LD_PRESENT_LOG lines stayed under 3 ms through the stalls. An external 1 ms heartbeat process
      (scratchpad hb.exe) never stalled while the game did, so it is not the machine (drivers, power states).
      Not the cause either: logging (PS3_VERBOSE), the stack sampler (DES_PERF_STACKS=0 runs stall the same), the
      boot watchdog (8 s / 15 s only), the per-thread CPU sampler (holds no lock). 7 of those 8 runs had no frame
      over 60 ms (one had four of 40-56 ms on the dragon fly-over stretch, with no single hot path); the morning's
      runs had 2-4 each -- intermittent, still open.
130. **Logs: per-event lines capped (2026-11-09):**
    - PLAY.bat sends stdout / stderr to logs\last_run_out.txt / last_run_err.txt, and a redirected stderr makes
      ps3_log_verbose() true, so every per-event line printed: a 5-minute 1-1 session wrote \~119 MB of stderr
      ([WAIT] event_queue_receive 450k lines, the three per-task lines of every async SPU task \~230k each, port
      sends, semaphore waits, SPURS job pairs) and \~41 MB of stdout ([cellSpurs] CreateTask / task attribute /
      signal / job-chain lines, some printed even on a console) -- roughly 1.9 GB an hour of play.
    - Fix (runtime/ps3_log.h, sys_event.c, sys_semaphore.c, spu_workload.c, libs/spurs/cellSpurs.c): ps3_log_hot
      (the verbose-only lines) and ps3_log_capped (lines that printed always) let each call site print its first
      PS3_LOG_HOT_FIRST (200) lines, then nothing; PS3_VERBOSE=2 = every line, as before. Milestone and error lines
      are untouched, so REPORT.bat's head / tail / notable lines keep what they had.
    - Measured: a 5-minute 1-1 session 0.8 MB stderr + 0.4 MB stdout (was \~119 + \~41 MB); the 10-minute tour 1.4 + 0.8 MB.
      Latria 4-2 uncapped, same exe, PS3_VERBOSE=2 vs default: 71.6 / 70.8 / 70.9 -> 71.7 / 71.0 / 71.8 fps.
131. **Hot code aligned to 64 bytes: speed no longer hostage to where unrelated edits land (2026-11-09, 5800X):**
    - A same-batch check after fix 130 found Latria 4-2 uncapped 74.0 fps with fix 128 but 71.3 with 129 + 130,
      although each of those alone measured 73.2 / 73.1 (bisect builds) and neither touches a hot path. Like the
      dropped fix-125 experiment (-2.8% for moving a debug block out of a function), the cause is code placement:
      unrelated edits shift where the linker puts the dispatcher and lifted code.
    - Fix (project/CMakeLists.txt, clang-cl): /clang:-falign-functions=64 /clang:-falign-loops=64 for every C and
      C++ file. exe +3.6 MB. (The LLVM-level -align-loops option no longer exists in clang 23.)
    - A/B at Latria 4-2 uncapped (3 each, rotating): fix 128 72.5 / 73.5 / 73.2; fix 130 68.8 / 69.9 / 66.7; fix 130
      aligned 71.3 / 71.9 / 72.3 -- most of the drop back.
    - Tour (7 stops): every stop 59.7-60 mean, no aborts or halts.
    - Tour (7 stops): every stop 59.9-60 mean, no aborts or halts.
132. **Hot cores: the render thread and the SPU dispatcher get a physical core each (2026-11-10, 5800X):**
    - Uncapped, the frame is paced by one hand-off. A thread sampler (destest/stallcatch.cs, scbusy.py) at Latria 4-2,
      72.7 fps: the SPURS command dispatcher (an "spu job" pool thread) 99% busy with no waits; HighGraphics 98% with
      30% of its samples in usleep waiting for it; ppu main 31%, the other SPU pool threads \~10% each. Building every
      lifted PPU unit at -O2 (DS_PPU_O2_UNITS = all 128) did nothing: 73.0 vs 73.3 fps.
    - In-run affinity lever (destest/pin.cs, segfps.py: the same session, layouts switched every 12-14 s): left to the
      scheduler 73.4; the two on SMT siblings of one core 48.5; on two separate cores 75.8; each on a whole core with
      every other thread kept off both 77.4.
    - Fix (runtime/syscalls/sys_ppu_thread.c ps3_hot_thread, DES_HOTCORES=0 = off): Windows CPU sets. HighGraphics
      claims slot 0 when its thread starts; the dispatcher claims slot 1 at the entry of its native chain (fix 112's
      des_dispq_native, patches/lifted-code.patch). A claimed slot's thread selects its core and the core leaves the
      process default set (every other thread, driver threads included). The cores: the fastest efficiency class
      (Intel P-cores), best scheduling class (preferred cores) and then highest-numbered, inside the process affinity
      mask (fix 65). Off with fewer than 6 usable cores of that class or with several processor groups. A slot that
      moves to another thread takes its core along (the dispatcher task stays on one pool thread for the whole run).
    - A/B at Latria 4-2 uncapped (3 each, rotating, player-like kit below): main 75.9 / 75.7 / 75.9, fix 132 79.1 /
      78.8 / 79.3 fps (+4.3%), render CPU 8.7 -> 8.5 ms/frame.
    - 1-1 at 60 fps (b11.sh 150-285 s, dropped frames by DXGI stats, destest/dropclass.py, 4 each): main 4 drops
      (4 refreshes lost), fix 132 4 (9): no difference. The scripted walk barely drops at all; the user's 38-minute
      session had 120 (69 with a late game step, 41 present/GPU side, 10 renderer), so 1-1 is no test for those.
    - Test-kit finding: destest/run.sh set DES_PERF_STACK_EVERY=2, so the in-game sampler suspended HighGraphics
      every 2 ms. Suspended while it held the lock line, it left the SPU pool threads spinning on it: whole-game
      freezes of 50-90 ms in clusters 1.36 s apart (an external kernel/user-time poller, destest/ktimes.cs: five
      "spu job" threads 60 ms of user time each, HighGraphics 5 ms). Players never run that mode (PLAY.bat samples
      only steps already 28 ms late), and their recordings show no such clusters. run.sh now leaves it off
      (STACK_EVERY=2 for profiles); 1-1 comparisons from fixes 128-131 and the first runs here had it on.
    - Review (3 lenses + a refuter per finding): the core count included E-cores (a 2P+8E laptop would have put
      every other thread on E-cores), cores parked at start were left out for the run, a reserved core stayed empty
      for a slot nobody claims, and groups were matched against the wrong mask. All fixed before the A/B above.
    - Ideas from other games' PS3 recomps (God of War Ascension, MaChInEgUn3/God-of-War-Ascension-Recompiled, MIT;
      Ratchet & Clank Tools of Destruction, Re-TeRo17/ratchet-tod-recomp): the in-run lever above follows the
      former's alternating-window A/B. Not taken yet: ppu_gcm_pump's empty check before its atomics (upstream
      ps3recomp v0.19.0), -march=x86-64-v3 for lifted code, a lock-line long-wait log.
    - Profile-guided build (clang -fprofile-instr-use, profile from one recorded test run): Latria uncapped 72.8 ->
      73.6, render CPU 9.0 -> 8.4 ms/frame; 1-1 at 60 fps 21 -> 7 dropped refreshes over 3 runs (with the
      every-2-ms sampler on, see above). Not shipped: the
      profile (44 MB) is built from the disc's code, so it stays off the repo for now.
133. **Guest clock locked to the display by the swap chain's own vblank times, not WaitForVBlank (2026-11-10, 5800X + RTX 3070, 60 Hz TV):**
    - User: "choppy", the whole picture "as if we're delivering frames at the wrong time" (a reviewer's video says the
      same about frame pacing). In the recordings every frame was up exactly one refresh, one game step per present,
      steps evenly timed, player motion per step even (DES_WHERE=0.001: 61 mm every step walking), and F8 marks fell
      in perfect stretches -- nothing the game logs showed it.
    - PresentMon 2.6.0 (Intel, signed; destest/tools/presentmon, run as admin, destest/pmrep.py): Hardware
      Composed: Independent Flip, display changes 16.67 ms (p1 16.62, p99 16.71), but the present-to-display latency
      stepped 16 -> 24 -> 33 -> 41 -> 49 ms in 8.3 ms (one 120 Hz guest tick) jumps, 16 in 2.5 min: game time sliding
      against screen time, and up to 3 frames queued.
    - Cause: fix 53's lock fits the display's vblank grid from a thread woken by IDXGIOutput::WaitForVBlank. The wake
      times are late by a varying amount (and the call spins a core on Windows 11 26300): from run to run the fit
      put the same display at 60.004-60.030 Hz, where its frame statistics say 60.001-60.004. The guest clock
      wandered 59.89-60.00 Hz over 20 s windows (destest/lockrep.py: vblank-handler rate against steps, presents
      and the swap-chain queue depth), the queue filled and drained, and every change of depth was a slip.
    - Fix (libs/video/rsx_live_draw.c ldvb_from_stats; LD_VBLANK_STATS=0 = the old source): after each Present,
      IDXGISwapChain::GetFrameStatistics -- SyncRefreshCount and SyncQPCTime, the driver's own vblank count and
      time -- is the fit's sample (one per new refresh count; the fit and the ticker are unchanged). The
      WaitForVBlank thread parks while those samples come, and takes over again after a second without them
      (before the first present, minimized). A DISJOINT result, or a sample whose time does not match the
      refreshes counted since the last (another monitor, another mode), starts a new series. Tearing presents
      (VRR, LD_PRESENT_INTERVAL=0 with tearing) keep the WaitForVBlank source: their statistics follow the game's
      own flips.
    - User, same walk from the tutorial spawn with PresentMon: "felt better for sure", still a little choppy;
      latency slips 16 in 158 s -> 8 in 191 s, queue-depth changes 26.2 -> 3.3 a minute.
    - Test kit, 1-1 at 60 fps (player-like kit, 3 valid runs each side, destest/dropclass.py + rpf.py): fix 132
      14 / 2 dropped frames, 0.48 / 0.06% frames not one refresh; fix 133 3 / 2 / 1, 0.19 / 0.04 / 0.07%. Latria 4-2
      uncapped 74.1 / 76.8 -> 76.4 / 77.2 fps (the lock holds 8 ticks per refresh there too). Tour: every stop
      59.8-60 mean, one 51 ms step at 3,1,997, no aborts.
    - Review (3 lenses + a refuter each): series not reset on a monitor or mode change, and VRR -- both fixed above;
      the rest refuted.
    - Tried and left out: a queue drain (hold the clock back a frame when 2+ frames stay queued for a second). With
      its threshold right it never fired in the user's walk, so it is unproven; the first version, off by one
      (the depth read right after a Present counts that frame too), fired constantly and cost 17 drops a run.
    - Ruled out on the way: the perf recorder's once-a-second thread table (fix 58; CreateToolhelp32Snapshot maps
      a view per Thread32Next -- 9 freezes in 6 runs with it off, as with it on); a main-thread / render-thread
      race (frames whose picture jumped had the same flip-to-step timing as the rest); the 30 fps mode felt worse.
      LD_PRESENT_PACE cannot be changed from the launcher's Extra settings: PLAY.bat sets 0.85 after them.
    - Still open: the user still sees some choppiness in perfect stretches. Next suspect is the camera's own motion
      (a capture of the vertex constants, LD_VPC_DUMP in a test build, found the shadow camera updating in 30 Hz
      pairs; the view camera is not identified yet). Found later: frames shown out of order, fix 136.
134. **Present-to-screen delay in the perf log; an opt-in frame-queue cap (2026-11-10, 5800X + RTX 3070, 60 Hz TV):**
    - Perf notes "lat \<min\> \<median\> \<max\>" (ms, once a second) and "slip \<from\> \<to\>" (a move of over 2 ms):
      each Present's number and time go in a ring, and when the frame statistics name the present a vblank showed,
      the delay is that vblank's time minus the present's (libs/video/rsx_live_draw.c ld_pres_ring_note,
      ld_pres_latency). Always on with the perf recording.
    - LD_FRAME_LATENCY=1..3: a frame-latency waitable swap chain; before a vsync Present the drain thread waits
      until the queue has room. Off by default: the wait runs on the thread that also ticks the guest clock, and
      with fix 135 on it held a frame a whole extra refresh every \~2.4 s (guest clock 59.75-59.95 Hz). In a menu
      run it cut latency slips 97 -> 24 per 100 s, but the user saw no difference.
135. **LD_DPI_AWARE=1: full screen at the screen's real size under Windows display scaling (2026-11-10, 4K TV at 200%):**
    - The game exe was not DPI aware (only the launcher is). With 200% scaling its borderless full-screen window
      (fix 69) was 1920x1080, the swap chain followed it (fix 74), and Windows stretched it to 3840x2160 on a
      scaling overlay plane: PresentMon showed "Hardware Composed: Independent Flip" for the whole of every
      session, never the plain full-screen flip.
    - Fix (libs/video/rsx_null_backend.c, off by default): LD_DPI_AWARE=1 makes the process per-monitor DPI aware
      (V2) before the window exists. Full screen is then the monitor's real size (swap chain 3840x2160); the
      windowed size is scaled by the system DPI so the window looks the same, and WM_DPICHANGED takes the size
      Windows suggests when the window moves to a monitor with other scaling. The OSK name box
      (libs/misc/cellOskDialog.c) keeps its thread DPI unaware: it is laid out in 96-DPI pixels.
    - Measured: 60 fps, GPU wait p99 4.4 -> 5.9 ms; frames not one refresh in a spin 4 / 0 of 2399 (noise).
      User: "better", still "a lil choppy" -- fix 136 was that.
    - Review (3 lenses + a refuter each): the OSK box at half size with its buttons cut off, WM_DPICHANGED not
      handled -- both fixed; the window sized from the system DPI rather than its monitor's (stays: WM_DPICHANGED
      corrects a move); mouse-camera sensitivity changing -- refuted.
136. **Frames shown out of order: a flip now waits for its frame's last commands (2026-11-11, 5800X + RTX 3070):**
    - User, walking forward from the start of 1-1: "the camera just isn't keeping up sometimes", "as if the
      camera is being warped forward". Not the TV.
    - Everything the game computed was even: the follow camera (a temporary per-update dump of the camera
      object: eye 0.0613 every update, 150 updates in a row before an F8 mark), the camera position the GPU got
      (vertex constant c[158], dumped per present), one camera update per present, every frame up one refresh.
    - The pictures were not. LD_VIDEO at LD_VIDEO_FPS=240 (240x135 grey; at 60 the capture grid itself can drop
      or double a frame), identical slots collapsed back into presents (destest/vidrep.py): 7-10% of frames
      changed about twice as much as their neighbours, over the whole picture, brightness-normalised too. Block
      matching (destest/flow.py) gave the direction: forward, back one step, forward two -- frames out of order.
    - A per-present log (temporary) of the surface shown and when it was last drawn: in 194 of 1604 presents of
      the walk the buffer shown was last drawn before the one shown just before it -- a display buffer still
      holding the frame from two flips ago.
    - Cause: Demon's Souls flips with _cellGcmSetFlipCommand(ctx, buf). gcm_flip_into_fifo never had room for
      its marker (the context reads current far past end every frame: 0x1A2xxxxx against end 0x1A00FFEC), so
      every flip fell back to the immediate cellGcmSetFlipCommand. But the frame's tail -- \~48 KB between put and
      ctx->current, the last draws into the display buffer among them -- was not flushed yet, and the ticker,
      woken by the flip (fix 62), often presented first.
    - Fix (libs/video/cellGcmSys.c; GCM_FLIP_AT_WRITE=0 = the old immediate flip): such a flip is queued with the
      IO offset of ctx->current, and the walker fires it when get reaches that offset -- where the real RSX would
      meet the flip command -- doing what the in-FIFO 0xFEAD marker does (buffer, count, present before draining
      further, HSYNC completion). A flip not reached in GCM_VFLIP_TIMEOUT_MS (34) fires anyway; one that a resync
      or recycle moved get past fires on the next pass. Perf note "vflip \<buf\> reached|timeout|skipped \<ms\>" for
      each that waited 2 ms or more.
    - Measured (scripted 1-1 walk, b11.sh): presents older than the one before 371 -> 0 a run; 12124 of 12127 flips
      reached the write head, wait p50 0.19 ms, p99 5 ms (the long ones are shader builds: that frame really was
      not finished), 2 timeouts in the area load; video frames jumping 153 -> 17 of 1615; frames not one refresh
      9 / 9 of 2937.
    - Scenarios (one run each unless noted): title screen with the intro movies, camera spin, uncapped and 30 fps
      settings, an area load: no aborts, no stuck flips; flips that waited are shader builds and loads (one 394 ms
      in a load). In the menus the walker first slept on to its next 4 ms wake after the title's flush (a PPU
      put store does not kick it): one present in five came 4-5 ms late. While a write-head flip waits it now
      looks every 0.25 ms (cellGcm_fifo_kick_wait_us, high-resolution timer only): menu present gaps over 20 ms
      23 against 20 with the old flip. Latria 59.8-60.0 fps and 8.8 ms render either way. Frames up two refreshes
      in the 1-1 walk, 3 runs each: 15 / 21 / 39 on, 8 / 28 off -- run to run noise of the same size, and they do
      not line up with flips that waited.
    - Review (3 lenses + a refuter each, then a second pass over the result): fixed -- the ring-recycle guard for
      a pass that stops at a flip with the next frame queued now covers this stop too and wins over the overrun
      case (titles whose ring the drain recycles; Demon's Souls sets GCM_NO_TITLE_RECYCLE); the NOP fast-skip
      stops at the queued position; the streaming put pickup goes back to the loop top; resync / recycle
      teleports fire the queued flips on the next pass; the flip is WAITING before the walker can see it; the
      0.25 ms polling only on the high-resolution timer (else it would spin). Refuted: a timeout cascade (the
      game waits for each flip before the next), out-of-order fallbacks with a full queue, completion of a later
      queued flip by an earlier one (the 0xFEAD path does the same; one flip status, as on the real RSX).
137. **Full screen at the screen's real size is the default now (fix 135's switch, 2026-11-11):**
    - User, after fix 136 on the 4K TV: "YOU DID IT" -- with LD_DPI_AWARE=1 on. The game is DPI aware by default
      now (libs/video/rsx_null_backend.c); LD_DPI_AWARE=0 = the old stretched window.
    - Checked (4K TV, 200% scaling): full screen swap chain 3840x2160; windowed 2560x1440, which looks the size the
      1280x720 window did before; LD_DPI_AWARE=0 full screen 1920x1080. At 100% scaling nothing changes.
138. **Character portraits on the load screen showed without their face (2026-11-11, at 2x):**
    - User: after quitting to the title, "the first character in the menu has a missing face texture". With
      LD_TEX_HASH_EVERY=1 (every bound texture hashed in full every frame, as before fix 48) it was gone.
    - Cause: fix 48's adaptive refresh -- a texture unchanged for 8 checks gets only a sparse probe (64 bytes of
      every 4 KB) per frame and a full hash every 16th frame. A texture the title rewrites in place (the portraits,
      movie frames) can change only between the probe's samples, and kept its old picture for up to 16 frames.
    - Fix (libs/video/rsx_live_draw.c texture_srv_slot): only a texture that has never changed in place
      (refreshes == 0) gets the probe; once rewritten it is hashed in full whenever it is used.
    - Measured: Latria at 2x render 9.1 -> 9.0 ms a frame, the same fps. The user's portraits: fine.
139. **The title logo flashed at 2x after quitting to the title (2026-11-11; fix 104 had called it a separate,
    older bug):**
    - User: "the demons souls logo starts flashing", also during its first animation, only at 2x and above.
    - F12 captures: on a bad frame the logo draws sample a 1280x720 A8R8G8B8 texture at local 0x4123480 and come
      out black; on a good frame the 1024x1024 logo, or another of the movie's buffers. The title logo is a
      movie (ds_title.pam); cellSail fills the game's four frame buffers (0x4123480, 0x44A7500, 0x482B580,
      0x4BAF600, one frame apart) in turn. Temporary probes in the user's build: every frame the player wrote had
      a picture, buffer 0 included; but each draw of buffer 0 went to a cached render surface at that address --
      a 64x64 target the game had rendered there earlier (218 times in one reproduction).
    - Cause: when no surface at a texture's address has the texture's size, the most recently drawn one is
      sampled anyway (kept for ps1_netemu, which samples its 720x512 surface as a 1024x512 texture). A 1280x720
      movie frame then read a leftover 64x64 surface: black, every fourth movie frame.
    - Fix (rsx_live_draw.c, the sampled-surface choice): a surface of a sixteenth of the texture's area or less is
      no candidate; the texture reads guest memory. Checked: a 200 s 2x walk never hits that case (logged), and
      its binds stay real 38.8 M / surface 0.38 M as before.
106. **patches/lifted-code.patch would not apply to a freshly recompiled game (2026-11-09):**
    - Measured: a full relift of the game + main's patch stopped at SETUP step 5 ("patch does not apply") on nine files
      (ppu_recomp_010, 023, 033, 045, 052, 064, 073, 084, 126). The patch's sections for those files, regenerated for
      fix 101, had CRLF lines; step 5 turns the lifted code into LF first, so their context lines cannot match. Nothing
      showed it on a PC whose recompiled files were already CRLF. Release v2026.11.08 (no CRs in this patch) is fine.
    - An update hits the same thing: the new patch fails, patch_sync falls back to a relift, step 5 fails. That failure
      leaves no port/.lifted, so the next BUILD sees "not set up", skips the patch and compiles the unpatched game
      without a word. That trap is not fixed here; without this bug nothing reaches it.
    - Fix: every CR out of patches/lifted-code.patch (781 bytes, one of them a stray "+\<CR>\<CR>" line). The lifted code
      is always LF when the patch goes on, so this file should have none; check for that when regenerating a section.
    - Checked: a copy of the lifted code put back to the fresh-lift state and made LF as step 5 does. The old patch fails
      on the nine files and the new one applies, each under core.autocrlf=false, true and input.
107. **BUILD no longer compiles the game without its patches after a recompile that stopped (2026-11-09):**
    - The trap from fix 106: step_lift removes port/.lifted before recompiling and writes it back only after the patch
      is on. If that stops in between (patch failure, power cut, closed window), the next BUILD got 'none' from
      sync_lifted ("not set up yet") and compiled the lifted code as it was. Found when a scratch build came out
      without boss rush's code and reported success.
    - Fix (setup/patch_sync.py sync_lifted): no mark but out/, recompiled/ or spu/ on disk returns 'relift', so BUILD
      recompiles and applies the patch again, or stops with the patch's error. A folder with none of those stays 'none'.
    - Checked on a separate SETUP install, sync_patches() only: mark removed and a broken patch stops with the error at
      step 5, twice in a row, without reaching the compile; the good patch then recovers on a real fresh recompile
      (patch on, mark written, sync_lifted 'current').
108. **1600x900 and 1920x1080 internal resolutions: fractional scales 1.25x and 1.5x (2026-11-11, user request):**
    - The launcher's Resolution list gains "1.25x 1600x900" and "1.5x 1920x1080" between 1x and 2x;
      DES_RES_SCALE / LD_RES_SCALE take any quarter step from 1 to 4 (atof, rounded to quarters). The launcher saves
      res_q (quarters) and still reads an older launcher.ini's res_scale (1-4); it also writes res_scale = the
      whole part for older launchers.
    - rsx_live_draw.c: surface_t / zdepth_t's integer sc (fix 74) became sq, the scale in quarters (4 = 1x, 6 =
      1.5x). Every guest -> host size or coordinate goes through ld_sd(v, sq) = (v*sq + 2) / 4, used for BOTH
      edges of a rectangle, so neighbouring copies still meet exactly: resources, swin, viewport / scissor,
      scaled-blit rects, transfer copy boxes (clamped to the destination's own rounding), depth snapshot / argb
      compute sizes. A transfer that downsamples (k > 1) at a fractional scale is drawn (ld_scaled_blit) instead
      of box-filtered, since a guest pixel is no whole number of host pixels. Occlusion counts are divided by
      (sq/4)^2. WPOS in guest pixels at a fractional scale: new rsx_fp_apply_wpos_scale (floor(pos / scale) +
      0.5; the integer path keeps rsx_fp_apply_wpos_grid and its shader text, so 1x-4x shader keys and the disk
      cache are unchanged); the shadow UNNORM compare's uv factor is printed as %.2f. The window title reads
      "x1.5 = 1920x1080" (rsx_live_draw_get_res_scale_q).
    - Checked (boss rush sandbox, Boletarian Palace, recorded at the internal size): 1x / 1.25x / 1.5x / 2x all
      60 fps, no device errors; downscaled to 1280x720 the 1.25x and 1.5x frames differ from 1x no more than 2x
      does (mean 1.5 / 1.5 / 1.7), HUD identical, no seam or dark line on the right / bottom edges. The new
      ps3recomp-local.patch applies to a clean 4e8f3ca8 checkout and gives the tested files exactly (one context
      line keeps its CR: generate sections with git diff, not through sed, which drops it).
    - The Mac's Metal renderer has no internal resolution setting (DES_RES_SCALE is D3D12 only): unchanged.
130. **lifted-code.patch applies again outside Windows: CRs removed (2026-11-08, MacBook M2 Pro):**
    - Measured: on main (a730e6f) `mac/rebuild.sh toolkit lift build` stopped at step 5, "patches/lifted-code.patch
      did not apply", with 9 of its files failing (ppu_recomp_011, 023, 033, 045, 052, 064, 073, 084, 126), also on a
      fresh relift.
    - Cause: those sections carried CRLF lines (780 CRLF plus one stray `+\r\r\n`; v2026.11.08's patch had none). Step 5
      of the setup turns every recompiled file into LF, and git apply on a non-Windows host compares bytes, so the
      context cannot match. Same family as 6a85700 (the runtime patch), but on the lifted-code side. Not tested on
      Linux; it runs the same step.
    - Fix: the 781 CRs are out of the patch; every other byte is unchanged. The files it targets are always LF, so the
      added lines are LF everywhere.
    - Checked: the result is byte-identical to a copy that `git apply --check` passed against a freshly lifted
      port/, and `mac/rebuild.sh` then runs clean through lift and build. Windows not run; its recompiled files are
      LF as well, and v2026.11.08's all-LF patch applied there.
    - Main's fix 106 made the same CR removal; after the rebase this entry's patch change is theirs.
131. **macOS links again: non-Windows stand-in for ps3_host_mouse_look_pending (2026-11-08, MacBook M2 Pro):**
    - Measured: linking DemonsSoulsRecomp failed on arm64, `_ps3_host_mouse_look_pending` undefined, referenced from
      func_00119670 (ppu_recomp_016.cpp).
    - Cause: fix 110 added the function in cellPad.c's Win32 keyboard block and calls it from lifted code on every
      host. Its siblings have stand-ins in the `#ifndef _WIN32` block; this one had none.
    - Fix: `int ps3_host_mouse_look_pending(void) { return 0; }` in that block, next to ps3_host_mouse_look_take, which
      also answers "no mouse look" there. Windows does not compile that block.
    - Checked: only the cellPad.c section of ps3recomp-local.patch was regenerated, and it differs from the old one by that
      line (plus its index and hunk line numbers). The whole patch passes `git apply --check` under core.autocrlf
      false, true and input on a clean worktree. Built with plain `mac/rebuild.sh`; a 70 s sandbox boot with no input played the
      title's opening movie with no crash. Mac keyboard and mouse look still go through the host_window path, untouched here.
132. **Metal: real ZPASS occlusion counts, lens flares no longer blow out (2026-11-08, MacBook M2 Pro):**
    - Measured: the Metal backend had no occlusion path, so every ZPASS report was the walker's 0xFFFF. In the Nexus (sandbox
      save, DES_WARP_AT=60:1,0,999) a huge white flare with coloured rings shone through the ceiling. That is
      fix 38's bug, on Metal.
    - Fix: rsx_metal_backend.m eng_occ_*, following ld_occ_* (fix 38). Each draw made while 0x17CC is on gets a slot in a
      65536-slot visibility result buffer (counting mode). A report is the sum of the slots since the last clear, stored
      with gcm_report_store_value when the command buffer has completed, so at most a frame late. Sets
      g_gcm_zpass_by_host. A draw never encoded (its pipeline still building) counts 0. The engine passes raw methods
      through g_rsx_engine_method_observer in rsx_draw_engine.c, which only the Metal backend sets, so Windows and Linux
      are unchanged. RSX_ENGINE_OCCLUSION=0 = the old 0xFFFF; RSX_ENGINE_OCC_DBG=1 logs reports (3 = all).
    - Checked, same save and spot, 100 s each: RSX_ENGINE_OCCLUSION=0 draws the blow-out; a temporary build with the probe's
      depth test forced open read exactly 576 (24x24, the probe's area) on all 2066 reports and drew a small soft flare at
      the ceiling; the real count read 0 on all 1942 reports and drew no flare, the probe being behind the ceiling
      as fix 38 found on D3D12. Shrine of Storms also read 0 on every report (576 on 1551 of 1561 with the depth test forced).
      Boletaria (start and 2,0,999) and the Stonefang archstone (6,0,999) sent no flare reports at that camera.
      No crash or command buffer error. The temporary control is not in the patch.
    - Not seen yet: a partly visible flare (a count between 0 and 576) or a side-by-side with the Windows picture. No spot with
      the light in open sky was found here either.
    - Seen on the way: Boletaria at 21-34 fps when moving with live input, 28-29 at the 2,0,999 start and 48-52 at the save's
      spot, standing still. The render settings did not change these: step 3 of the Mac list.
133. **macOS: the mouse in the menus (2026-11-08, MacBook M2 Pro; fixes 89 and 93 on the Mac):**
    - Before: the menu hooks in cellPad.c's non-Windows block were stand-ins, so the mouse did nothing in menus: left / right click stayed
      R1 / L1 and there was no arrow or hover.
    - Fix: the fix 89 / 93 rules in cellPad.c's off-Windows block (pad_menu_mouse; the lifted pointing code is the same on every host).
      Left click = confirm, right = back, wheel = d-pad, side buttons and PageUp / PageDown = L1 / R1, the same click rule (hit state), notch
      queue, pointer authority and dead buttons across a menu's edges. The input block (host_input.h) gains PS3_HOST_INPUT_MENU and
      pointer_x / y / valid in its reserved bytes (still 64); host_input_cocoa.h frees the cursor in a menu, recaptures it on close (not after
      Esc) and maps it to menu units through the centred 16:9 picture. mouse-moved events are turned on while a menu is open.
    - Test (sandbox, a copy of the save; new PAD_TEST_GUEST / PAD_TEST_MBTN / PAD_TEST_WHEEL replace the real mouse and keys): title, hover moved
      NEW GAME -> LOAD GAME; left click on it opened the Profile List; 3 wheel notches down moved row 4 -> row 3 (wrapping); right click
      backed out to the title. Frame dumps and DES_MENU_LOG / DES_POINT_LOG agree.
    - Not tested: a real mouse. The scripted test covers cellPad and the game side but not host_input_cocoa.h's cursor release, recapture and
      event mapping. PAD_MENU_MOUSE=0 and DES_POINT=0 as on Windows.
134. **macOS: keyboard / mouse button icons (2026-11-08, MacBook M2 Pro; fix 91 on the Mac):**
    - Fix: rsx_draw_engine.c (`__APPLE__` only) scans textures/kbm, computes the same key as Windows for textures of an icon atlas's exact size
      (texpack_key over texture_content_hash, both repeated there, so the files and keys are shared) and binds the icons while
      ps3_host_kbm_active() (cellPad.c, off Windows: no pad, or a key / mouse button / captured mouse used after it). texpack_kbm_want moves there
      on macOS, so the title says "PRESS ENTER KEY" as on Windows (fixes 92 / 103; the Mac's start key is Return, ps3_host_start_key_text answers
      ENTER). mac/rebuild.sh's build step draws the icons with tools/kbm_icons.py --if-stale.
    - This is the basic texture replacement of the Mac list: PNG, keyed files for icons only, not texture packs.
    - Checked: all three keys came out equal to the Windows file names (CE4F0427E62376F5, 073A392EE5388F44, 0740A345421ED259 logged by
      RSX_ENGINE_KBM_LOG=1). In-game frames: L / R / square on the HUD become mice and R; the Start menu's help line shows E and Space; the Profile
      List's E / Space / R; the title PRESS ENTER KEY. Switching to a pad and back was not run (no pad here, Mac stand-in for fix 91's rule).
    - LD_TEX_KBM=0 / 1, LD_TEX_DIR, LD_TEX_KBM_DIR as on Windows.
135. **macOS Boletaria 28 -> 32 fps: NEON vertex decode and a dense index remap (2026-11-08, MacBook M2 Pro):**
    - Measured (PS3_FTRACE plus `sample`, standing at the Boletaria start, DES_WARP_AT=60:2,0,999, 60 fps mode): a median frame 35 ms, of which the RSX
      thread's FIFO drain was 27.8 ms, the GPU itself ~4 ms and the SPUs mostly idle. RSX thread self time: rsx_vertex_fetch_many 30%,
      rsx_vertex_remap_build 18%, memmove 10% (eng_stage_copy, nearly all the decoded vertices going into the stage buffer).
    - Fix (rsx_vertex_compact.c, `__aarch64__` only; the x86 code is unchanged): the FLOAT, UNORM8, UINT8 and SINT16 loops as NEON, components
      read at fixed sizes and blended over 0,0,0,1 in one step; rsx_vertex_remap_build uses a stamped array over the draw's index range when
      every reference shares one base and the range is at most 1 M (nearly every indexed draw) -- same output, in the same order, as the hash table it skips.
    - Gotcha: this macOS SDK's fortified memcpy stays a __memcpy_chk call even at a constant size through a void* parameter. The first NEON
      version lost 7 fps to it; __builtin_memcpy compiles to loads (`nm -u` on the object shows no mem* left).
    - A/B on one binary with temporary env switches, Boletaria start, alternating, 3 pairs: on-screen fps 28 / 28 / 28 -> 32 / 32 / 32, drain 29.7 / 31.4 / 31.5 ->
      26.7 / 26.7 / 26.5 ms/frame. Separately-built runs varied by several fps; compare only inside one binary here. Final build, single runs: Valley
      54 -> 55, Latria 47 -> 52 (not A/B'd). Frames in all three areas look right; no crash. The switches are not in the patch.
    - Left for the next step: decoded vertices are still built and copied per draw per frame (most of what remains on the RSX thread); `gpu wait (flush)`
      ~5 ms a frame; no frame pacing yet. The spu_async thread spends ~27% of its samples in mach_absolute_time and _tlv_get_addr while busy (macOS thread-local
      and clock costs in the SPU runtime): for the SPU side, not changed here.
136. **macOS Boletaria 32 -> 57 fps: decoded vertices kept across frames (2026-11-09, MacBook M2 Pro):**
    - Rebased on main first (fixes 106-129). Their speed-ups alone did not move the Mac here: Boletaria start 26 / 32 / 31 fps in three cache-off runs
      against 32 before (inside the run-to-run spread). Profile, same spot: the RSX thread ~60% in rsx_vertex_fetch_many (25%), memmove (23%),
      rsx_vertex_remap_build (7.5%) and rsx_draw_engine_write_topology_indices (4.4%) -- every draw decoded and copied again each frame, though
      nearly all of them are unchanged level geometry.
    - Fix (rsx_draw_engine.c under `__APPLE__`, rsx_metal_backend.m; the Mac counterpart of rsx_live_draw.c's ld_vc cache, Windows / Linux compile
      as before): the Metal backend lends the engine a 256 MB shared buffer (touched pages only: 24-60 MB in the areas tried). A draw's key is a
      hash of its layout, batches, index bytes and offsets; its decoded vertices and built indices are stored in the buffer and later frames draw
      straight from it, skipping fetch, remap, index build and stage copy.
    - Staleness: the guest source bytes are hashed before decode. A hit re-hashes them in full until it has matched 8 times, then in full every
      16th frame with a sparse probe in between. A key changing 3 times is left uncached for 120 frames. A key is stored on its second
      sighting (about 215 draws a frame in Boletaria have keys that never recur; storing them first cost 118 MB). Freed blocks are reused only
      after the command buffers that read them have completed.
    - A/B on one binary (RSX_ENGINE_VCACHE=0 against default), on-screen fps median over the last ~40 s, DES_WARP_AT=60:<area>, 60 fps mode:
      Boletaria 26 / 32 / 31 / 32 -> 58 / 53 / 57; Valley 55 -> 58; Latria 49 -> 59. Boletaria per 300 frames: ~231,400 hits, ~64,600 not
      cacheable or first sightings, ~1,000 stored, 2-5 found changed, 0 marked dynamic; 53 MB held.
    - Checked: frames with the cache on and off look the same in Boletaria, Valley and Latria; no crash or Metal error in the logs. The character
      only stood at each warp point: walking, fighting and area transitions with the cache on were NOT run. Not run on Windows or Linux (the
      code is not compiled there).
    - RSX_ENGINE_VCACHE=0 turns it off; RSX_ENGINE_VCACHE_STATS=1 logs the counters every 300 frames.
    - Left: `gpu wait (flush)` ~5 ms a frame and frame pacing. spu_async still spends much of its busy time in mach_absolute_time and
      _tlv_get_addr (SPU runtime, not changed here).
137. **Boss rush on macOS (2026-11-09, MacBook M2 Pro):**
    - The private `boss-rush` branch (fix 100) was 26 commits behind main, and git could not merge the two patch
      files as text (145 conflicts in ps3recomp-local.patch, 2 in lifted-code.patch, most of them line endings).
      Merged at source level instead: for rsx_live_draw.c and the five lifted files boss rush changes
      (ppu_recomp_011, 018, 040, 049, 070), three copies -- the code with the patch as it was at the branch point,
      with main's patch and with boss rush's -- went through `git merge-file` (no conflicts), and only those patch
      sections were regenerated from the result. Checked: the new lifted patch on a pristine copy of the lifted code
      gives exactly the merged files and leaves every other file as main's patch does; the new runtime patch on
      ps3recomp's commit gives exactly the files on disk, and applies under core.autocrlf false / true / input.
      The rsx_live_draw.c section is regrouped by this (same resulting file, different hunks), so the main PC should
      make its own merge for the release rather than take this one. Not built or run on Windows or Linux.
    - `mac/play.sh` takes DES_BOSS_RUSH=1 as PLAY.bat does (game_bossrush from tools/make_boss_rush.py, saves in
      bossrush/gamedata, DES_BR_SOULS); DES_BOSS_RUSH_DIR moves bossrush/ for a test run. make_boss_rush.py runs
      unchanged on the Mac game files (`--check` ok).
    - project/ds_boss_rush.cpp built its file names with a backslash, which on macOS is part of the name (the font
      was looked for as `bossrush\timer_font.bin`, the state written to such a file): BR_SEP, "\\" on Windows and
      "/" elsewhere. Windows' strings are unchanged.
    - The timer was D3D12 only. rsx_metal_backend.m now has ps3_overlay_image (the stub in rsx_live_draw.c's
      non-Windows part is off under __APPLE__): the picture is kept under a lock, each new one gets a texture of its
      own (a frame still on the GPU keeps the one it was encoded with), and the present's pass draws it last,
      premultiplied alpha, linear, in a viewport + scissor at the same place as on Windows (centre cx, bottom edge,
      height as fractions of the target). ps3_overlay_set (the 5x7 text fallback without the font file) stays a
      no-op on the Mac.
    - DemonsSoulsLauncher.app: Game: Boss rush and Boss rush souls (launcher.ini game=3, boss_rush_souls, as the
      Windows launcher), and the bossrush folder in Folders.
    - Checked (sandbox: DES_BOSS_RUSH_DIR, the HDD folders and the logs in a scratch folder, a copy of a normal
      save, scripted load): "[bossrush] in game: timer shown", "timer font: 71 letters, 64 px", "3000 souls queued",
      "+3000 souls (3539 -> 6539)", state.txt written in the sandbox's bossrush folder; the presented picture
      (a temporary capture of the present's target, removed again) shows "0:00.0" and "Souls x2" at the bottom
      centre in the game's font. Not tested: a new character's start in the Nexus, the archstone "Fight <boss>?"
      prompts, a boss fight, splits and results, the pause on loading screens and cutscenes.
140. **macOS: the HDD1 cache goes before every run -- Boldwin's shop was the old one (2026-11-11, MacBook M2 Pro):**
     - User, in boss rush after the update that widened Boldwin's shop and rebalanced its prices: the shop's
       items "aren't updated".
     - game_bossrush was right: gameparamna.parambnd(.dcx) has ShopLineupParam rows 9000-9255 and the talk script
       m01.talkesdbnd.dcx.sdat has the 9299 bound (read back with make_boss_rush.py's own readers). But the user's
       run never opened gameparamna.parambnd.dcx or the msgbnds from /dev_bdvd: it opened /dev_hdd1/cache/..
       files instead. The game copies what it reads from the disc into its HDD1 cache and trusts that on the
       next run; hdd1/cache dated from 2026-11-08 and was shared by the normal game and boss rush.
     - Cause: PLAY.bat and linux/play.sh remove hdd1/cache before every run; mac/play.sh never did.
     - Fix: mac/play.sh removes "$PS3_HDD1_ROOT/cache" before the run.
     - Checked (sandbox boss rush run with a copy of the user's stale hdd1): the log now has the opens of
       item.msgbnd.dcx, menu.msgbnd.dcx and param/gameparam/gameparamna.parambnd.dcx from /dev_bdvd, which the
       user's run lacked. Not checked: the shop's list itself on screen.
141. **macOS: bushes drew as black boxes -- 2D transfer words landed in the 3D registers (2026-11-11, MacBook M2 Pro):**
     - Seen in a capture of the Boletarian Palace start: every bush on the right is its whole quad, black around
       the leaves. Not new: the capture from the day before has it too.
     - Measured (RSX_ENGINE_PASS_DUMP + _DRAWS, RSX_ENGINE_REGDUMP_FP on the bush's fragment program): the register
       file at the bush's draws had 0x0300 = 0xB, 0x0304 = 4, 0x0308 = 0x00010004, 0x030C = 0x00010004 -- no alpha
       function at all, and alpha test off (bit 0 of 4) for the blended draws. Those are an NV3062 2D surface's
       words (colour format 0xB = A8R8G8B8, pitch, offsets), not NV4097 state.
     - Cause: rsx_draw_engine_method (the Metal path's register feed) stripped the subchannel from every method
       below 0xE000 (& 0x1FFC). Demon's Souls has NV4097 on subchannel 0 and its 2D objects on the others
       (NV0039 0x2000, NV3062 0x6000, NV309E 0x8000, NV308A 0xA000, NV3089 0xC000), which use the same low
       addresses, so every transfer overwrote 3D registers 0x300..0x328: alpha test enable / function / reference
       and, for NV0039, the blend enable, factors, equation and colour mask. rsx_live_draw.c (Windows) keeps the
       subchannel in the address and never had this.
     - Fix (rsx_draw_engine.c): the address keeps its subchannel (method & 0xFFFC), as on Windows.
       PS3RECOMP_ENG_STRIP_SUBCHANNEL=1 is the old behaviour. The draws log of RSX_ENGINE_PASS_DUMP_DRAWS also
       prints the alpha function and reference now ("af", "ar").
     - Checked (sandbox, same warp and save): at the bush's draw 0x0308 = 0x204 (GREATER), 0x030C = 0x80, and
       0x0300 / 0x0304 are no longer set by transfers; the capture shows the bushes cut out against the wall and
       the rest of the picture as before. Two 120 s runs, no errors. The runtime patch's rsx_draw_engine.c
       section was regenerated; the whole patch applies under core.autocrlf false / true / input and gives the
       built files. Not checked: other areas, where the same overwrite may have changed blending.
142. **Hot cores only with 8 or more physical cores (2026-11-11, GTX 1070 Max-Q laptop, i7-8750H 6 cores):**
    - User, on the laptop: sound "slightly slowed down and delayed from when it's supposed to happen"; with
      DES_HOTCORES=0 the frames were better. Its report (72 fps mode, 144 Hz): the whole process at ~5.5 cores,
      game time 0.87-1.00x of real time per minute (the 72 steps a second not held), 814 hitches a minute, mostly
      game threads waking late.
    - Cause: fix 132 reserves two whole physical cores (HighGraphics, the SPU dispatcher) once there are 6; on a
      6-core CPU everything else -- synth2 (88% of a core), the main thread, the mixers, Havok -- shared four.
    - Fix (runtime/syscalls/sys_ppu_thread.c): at least 8 physical cores of the fastest class; under that the
      scheduler places every thread, as with DES_HOTCORES=0. Checked: the 5800X (8 cores) still reserves.
    - Sound "behind" with the game under real time is the game's own pacing: what it triggers comes late. A run
      with AUDIO_RATE=1 (blocks a second, underruns, device queue) tells the output path apart from that.
143. **synth2 a third cheaper: SPU float fallback in vectors, native resampler passes (2026-11-11, same laptop):**
    - Still "slowed down and behind" after fix 142, also at 60 fps. Its reports: the output path is perfect
      (AUDIO_RATE=1: 187.5 blocks/s, 0 underruns, device queue 15 ms), but synth2 (libsynth2, the SPU thread that
      renders every voice once per 5.33 ms block) is at 94% of a core (p90 97, max 99) on the i7-8750H: saturated,
      so the voices it renders come late / get dropped (as in fix 59). The 5800X here: 72-74% walking in 1-1.
    - Profile (map exe, RIP + stack samples of synth2, 1-1 walk): resampler 1090 / 1120 ~45% of its busy time,
      the gain ramp 2C20 ~30% of which most was spu__x8_fa_fix / _fm_fix / spu__sf_sum, 63C8 ~12%.
    - 2C20 (per sample: gain = min(gain + step, 1.0), out = in * gain). A probe of its setup (2BE0): lane 0 is
      gain 0x3F7FFF00 (0.99998) + step 0x2F5BE6FF (2e-10) -- 32 binades apart, outside the vector fast path's
      29-binade window, and too small to ever move the truncated gain -- and lanes 1-3, loaded from neighbouring
      fields, hold words with biased exponent 255 (0xFFFF0000) that cvtps_pd cannot widen. So every sample of
      every ramped voice took the per-lane 128-bit integer path, for fa and fm.
    - Fix 1 (runtime/spu/spu_helpers.h, AVX2): the fix functions are now a second vector tier, exact by
      construction: words widened to double by hand (exponent 255 included), results packed by hand (below
      2^-126 +0, 2^128..2^129 exponent 255, 2^129 and up +-Smax), fa / fs terms 30+ binades apart by the exact
      rule (the big word, or the big word minus 1 when the signs differ: the small term is under 1/64 of its last
      place). Only fma lanes whose double sum rounded onto a 24-bit boundary still go one by one. The fast path
      is unchanged. SPU_X8_FIX_SLOW (compile-time) = old fallback. Checked: test_spu_float_exact.c as is (447 M
      lanes) and with every lane forced through the new tier (447 M, then 1.7 G at scale 6): 0 mismatches; an
      agent review's own adversarial generators (gaps 25-40, exponents 254/255, results at 2^-126 / 2^128 / 2^129,
      fma boundaries; 918 M lanes): 0 mismatches. synth2 walking 74 -> 67%.
    - Fix 2 (port/spu/spu_0010_at_01818080/spu_recomp.c, lifted-code.patch): the resampler, one output sample
      per pass of 1090 -> 1120 (or -> FB0 -> 1090 when the position does not advance), a 4-tap filter fm + 3 fma.
      A C loop at the top of 1090 runs every pass that is certain to come back to 1090 -- the lifted statements in
      order, the filter in lane 0 only (spu__fm_any / spu__fma_any): the store takes r3's lane 0 (cwd mask),
      r84 / r3 are overwritten in the same pass, r13 / r7 by the next 1090 before any read. The pass that leaves
      (last sample, advance 2+, refill at r80+0x90 > 27, a direct hop that would fall back to the trampoline) is
      left to the lifted code, so LS and every register leave 1090 exactly as before. SYNTH2_RESAMPLE=0 = off.
    - Checked against the lifted code itself: SYNTH2_RESAMPLE_CHECK=1 replays every 16th call's passes with the
      lifted functions on a copy of the context (steps = 0: each SPU_DIRECT returns after one body) and compares
      the whole LS and all 128 registers: 1-1 walk, 1.96 M calls, 46.6 M passes, 0 mismatches. Control:
      =2 also compares r13 / r7 lanes 1-3 and reports mismatches there, as it must. Agent review: no defects.
    - Result (1-1 walk, 175-280 s, this 5800X): synth2 74% (fix 142 build) -> 67% (fix 1) -> 50% (both); fast
      loop off in the same exe 66%. The laptop's 94% should land near 64%. Its sound is still to be heard there.
109. **The live renderer picks the high-performance GPU on two-GPU laptops (2026-11-11, GTX 1070 Max-Q laptop):**
    - Report: the tutorial "crashed" in full screen on an i7-8750H + GTX 1070 Max-Q laptop whose screen is driven by
      its Intel UHD 630 (Optimus). Perf log: ~36 fps while GPU-bound at 1x, then three PSO creations failing
      (E_FAIL, device not removed), 8.5 fps, and a last 8.5 s fence wait: a GPU hang. Nothing named the GPU.
    - Cause: rsx_live_draw.c created its device with D3D12CreateDevice(NULL): Windows' default adapter, on such a
      laptop usually the integrated chip unless the exe is set to "High performance" in Windows' graphics settings.
      rsx_d3d12_backend.c already asked for the high-performance adapter; the live renderer (the one in use) never did.
    - Fix: IDXGIFactory6::EnumAdapterByGpuPreference(HIGH_PERFORMANCE), first non-software adapter that takes a
      feature level 11_0 device; DES_GPU=integrated / LD_GPU=integrated asks for the low-power one; no
      IDXGIFactory6 (Windows before 1803) falls back to the default adapter. Every run logs "[gpu] <name> (<MB> own
      memory, vendor <id>)", so a report shows which GPU ran.
    - Checked on the 7950X3D desktop, which also has two (RTX 4090 + the CPU's Radeon): default -> "[gpu] NVIDIA
      GeForce RTX 4090", boss rush sandbox 60 fps; DES_GPU=integrated -> "[gpu] AMD Radeon(TM) Graphics", 60 fps,
      no errors (a far newer chip than the laptop's UHD 630 with its 2018 driver). The laptop itself still to test.
200. **Autosaves lost on restart on PCs that place the guest memory below 4 GB (2026-11-12, Discord report):**
    - Report: saves load from the main menu in the same session, but after quitting the game starts a new one;
      after deleting the saves and on v2026.11.11 the title says "Failed to load SAVE DATA". Their log:
      `AutoSave2(version=0, dir='BLUS30443DEMONSS005')` then `AutoSave(version=0, dir='')`, `SAVE dir=''`.
    - Cause: cellSaveDataAutoSave2 maps dirName from a guest address to a host pointer (savedata_host_str) and
      passed the mapped pointer on to cellSaveDataAutoSave, which maps it again. savedata_host_str takes anything
      below 4 GB for a guest address, so wherever Windows reserves the 4 GB guest arena below 4 GB (it can, from
      0x80000000: KUSER_SHARED_DATA at 0x7FFE0000 is the floor), the second mapping read an empty string. Every
      autosave went loose into savedata/ itself, and AutoLoad2 (mapped once, correctly) found no folder after a
      restart. This desktop's arena sits at 0x16B'xxxxxxxx, so it never showed here. hle_cellSaveDataUserAutoSave
      already avoided AutoSave2 for this reason; the _2 entry itself was never fixed.
    - Fix (patches/ps3recomp-local.patch):
      - cellSaveDataAutoSave2 hands AutoSave the pointer exactly as the title passed it.
      - boot_main.cpp reserves the arena with MEM_TOP_DOWN, so it is always above 4 GB on Windows (and under
        Wine/Proton) and the other "below 4 GB = guest" tests (cellRtc, the loader) cannot misread a host pointer
        either. Every run logs `[vm] guest memory at <address>`.
      - Recovery: the first time a run names a save folder, loose save files in savedata/ (a PARAM.SFO there can
        only be this bug's leftovers) are moved into it. A folder holding an older save is renamed to
        `<dir>.before-move` first; if the folder's PARAM.SFO is the newer one, the loose files go to
        `savedata/_misplaced_saves` instead. Nothing is deleted.
    - Checked (test install, boss rush sandbox): arena forced to 0x80000000 reproduces the report's log exactly
      and leaves 6 loose files in savedata/; with the fix at 0x80000000 the autosaves go to BLUS30443DEMONSS005 and
      the loose files are moved back. A save staged as 14 loose files (the reporter's state) on the fixed build
      with the default arena (now 0x7FF3'xxxxxxxx): moved back, Profile List shows the profiles, loads into
      Boletarian Palace. Not built on macOS/Linux (POSIX branch of the recovery uses opendir/readdir).
    - Fix numbers: this desktop now uses 200 and up (104-109 used up; 110-199 belong to the other PCs).
201. **Install on a NAS / network share (\\server\share, GitHub #45):**
    - Report: on an SMB share the launcher does not work and SETUP.bat stops with "UNC paths are not supported".
    - Cause: cmd.exe cannot make a UNC path its current folder. Every top-level bat starts with `cd /d "%~dp0"`, which
      fails and leaves cmd in C:\Windows, so .venv, deps, setup\ and the game's cwd-relative saves, shader cache and
      texture packs all pointed there. The launcher also started cmd with the UNC folder as its current directory,
      and its update script did `cd /d <folder>`.
    - Fix: SETUP, BUILD, REPORT and PLAY.bat start with a stub: when `%~d0` is `\` they `pushd "%~dp0"` (cmd maps
      the share to a free drive letter for as long as the window is open), run themselves again from that letter with
      the same arguments, popd and return its exit code. Local installs skip the stub. The launcher starts its bats
      in the system folder when its own folder is UNC (no cmd warning), the update script uses pushd/popd, and the
      launcher's git calls and the update's git pull trust the checkout (safe.directory=*, as patch_sync does), for
      shares git sees as owned by another account.
    - Checked: the real stub (BUILD.bat's, with an echo body) run from \\localhost\C$\...\it's a dir\ re-ran
      from Z:\..., kept the arguments ("my iso (1).iso" --key 12), wrote into the share folder, returned the exit
      code, and left no drive mapping behind (net use). The launcher compiles. A full SETUP on a real NAS is untested
      (building ~2 GB over SMB will be slow); keeping the install local and only the disc image on the NAS already
      worked before this fix.
202. **SETUP's git clone survives a broken Git certificate file (GitHub #49, 2026-11-15):**
    - Report: step 3 stopped at `git clone ... ps3recomp` with "error adding trust anchors from file:
      C:/Program Files/Git/mingw64/etc/ssl/certs/ca-bundle.crt": the player's installed Git (found first on PATH)
      cannot read its own certificate bundle, so every HTTPS clone fails.
    - Fix: setup.py's git() retries a failed clone/fetch whose error is about certificates once with
      `-c http.sslBackend=schannel`, which checks GitHub's certificate against Windows' own store.
    - Checked: with GIT_SSL_CAINFO pointing at a junk file, plain `git clone` fails ("error setting certificate
      file"); setup.git('clone', ...) prints the retry line and clones (octocat/Hello-World).
203. **GPU power smoothing for PCs that switch off while the port runs (LD_GPU_WARM, 2026-11-15):**
    - Report: a PC (RTX 4090) that runs other modern games maxed out for hours powered off within minutes of play
      in the port, in no particular scene. Windows logs Kernel-Power 41 (no shutdown, no crash dump): the power
      supply cut out.
    - Measured (LD_GPU_TS, new): a D3D12 timestamp at both ends of every command list. In Boletaria the GPU is busy
      only \~11% of each second, in short bursts. Between frames it goes idle for up to \~24 ms (the frame waits on
      the game thread, the present pacing, then the first kick of the next frame). A big card ramps from idle to
      full clocks and back dozens of times a second, and those current steps are what a power supply can trip on.
      Other games keep the GPU loaded steadily.
    - Fix: LD_GPU_WARM=\<0..4> (default 0 = off). A "rsx gpu warm" thread fills the GPU's idle gaps with a small
      compute dispatch (a mad loop into a 64 KB buffer, \~0.3 ms each, sized on the fly). It submits on the same
      queue, only after the game's last submitted work has finished, and only while frames are being presented
      (it stops 250 ms after the last Present: menus that stop presenting, minimised, quit). Higher levels make
      each chunk wider. It does not touch the game's frames, and when the game has work the warm chunk only
      delays it by up to one chunk.
    - Result, level 2, sandbox install, 1-1 through 1-3 then 2-1 (\~75 min): no power-off (before: within
      2-8 min). nvidia-smi at 10 Hz: GPU power held at a mean of 260 W (max 288), with the 99th-percentile step
      between samples at 14 W. Cost: the warm thread uses \~17% of a CPU core, and the GPU draws its loaded power
      the whole time.
    - The perf log (LD_PRESENT_LOG) gets a line once a second: `gpu <busy%> <idle ms> <max idle ms>
      <idle gaps over 2 ms> <submits> <warm chunks> <warm ms>`, plus `info gpu_warm <level>` at start.
      LD_GPU_TS=1 prints the same line to stderr without a perf log.
    - Use: the launcher's "Smooth GPU power (if your PC switches off)" box (LD_GPU_WARM=2, launcher.ini
      gpu_smoothing=1). If it still happens, add `LD_GPU_WARM=3` in Extra settings, which wins over the box. A
      launcher.ini without gpu_smoothing that has `LD_GPU_WARM=2` in Extra settings gets it moved into the box once.
      Lowering the GPU's power limit is the other workaround.
204. **An Xbox pad in XInput slot 2-4 drives the game (GitHub #47, 2026-11-15):**
    - Report: an original wired Xbox 360 pad did nothing in the port (it works elsewhere); an MSI GC30 wireless
      pad worked; with the MSI unplugged, the 360 pad still did nothing.
    - Cause: pad_poll_xinput (cellPad.c) made XInput slot i PS3 port i, and the game reads port 0 only. XInput
      numbers pads in the order Windows found them and keeps the numbers when one goes away. So a pad in slot 1-3
      (slot 0 empty, or held by a wireless receiver, Steam Input, DS4Windows or another virtual pad) reached a
      port nothing reads.
    - Fix: port 0 follows the pad in use: a button, a trigger, or a stick pushed past halfway (a resting or
      drifting stick does not count). Otherwise it keeps the pad it had, else takes the lowest connected slot.
      The slot it takes from swaps with port 0, so every pad keeps one port. Rumble goes to the slot behind the
      port. XInput holds a motor at its last setting, so a slot that changes port is sent that port's current
      level at once: a rumble running at the swap stops on the old pad and goes on on the new one. The map is
      built aside and stored once per change, so SetActDirect on another thread never reads a half-built one.
      One line in the log when it changes: `[cellPad] port 0 <- XInput slot N (follows the pad in use)`. PAD_PORT0_FOLLOW=0 gives
      the old slot = port. The choice is in libs/input/pad_xi_route.h.
    - Checked: libs/input/tests/test_pad_xi_route.c runs the real pad_poll_xinput over fake XInput slots. A pad
      alone in slot 1 is port 0, with its buttons and stick, and rumble reaches slot 1. An idle slot-0 pad loses
      port 0 to the pad pressed in slot 1 and does not take it back by stick drift. Unplugging falls back.
      A rumble running when port 0 moves to slot 1 or 2 stops on slot 0 and continues on the new pad, the
      game's stop reaches it, and polls with no change send nothing.
      PAD_PORT0_FOLLOW=0 is the old mapping. Built from the patch on a clean base. Not tried with a real second
      pad (none here).

205. **Sound loop at the start (GitHub #48): logs to settle it (2026-11-15):**
    - Report (v2026.11.11, i7-4770 4 cores / 8 threads, unlimited fps, 165 Hz, skip-intro): the sound loops
      right at the start, every run. Not settled from the report. The host output cannot replay a block:
      cellAudio clears each block after mixing it and drops a backlog over 50 ms. Still open:
      - the CPU (the synth2 thread at 86-96% of a core from ~37 s; fixes 143-145, which free CPU on exactly
        such a machine, came after that release);
      - a late music stream (cellAtrac answers NODATA, and MagicOrchestra's stream handler then stops the loader);
      - the movies this PC refuses (no MPEG-2 decoder in Windows).
    - Diagnostics, so the next report shows which:
      - cellAtracDecode logs its first 16 "frame not received" answers without ATRAC_STREAM_LOG, with bytes
        received of the file.
      - tools/make_report.py keeps `[cellAtrac]`, "ran dry", `[audio-rate]`, `[cellSail]` and `[cellPad] port 0 <-`
        lines in log_notable.txt (the report keeps only 400 head and tail lines of each log).
    - Asked of the player: update, then compare 60 fps with unlimited, and say what repeats (a short piece or the
      song restarting).

206. **Shiny bumpy layer on some surfaces (GitHub #46): a log for the texture colour flags (2026-11-15):**
    - Report: bricks and buckets at the start of Stonefang Tunnel (2-1) have a shiny bumpy layer that RPCS3 does
      not show. The report predates fixes 146-149 (cube-map face stride, anisotropy).
    - Lead: the D3D12 path does not apply two per-texture flags that the fragment-program translator supports
      and the shared draw engine (macOS) applies. These are SET_TEXTURE_ADDRESS gamma (sRGB decode, bits 23:20)
      and UNSIGNED_REMAP_BIASED (bit 12, normals as -1..1). Every live-draw shader is built with NULL masks. It is
      not known whether the game sets them on these materials. Applying gamma decode alone would also need the
      draw engine's sRGB output (shader packer 0x1FEC) to match.
    - Diagnostic: LD_TEXFLAG_LOG=1 logs the first 64 program/unit pairs that sample a flagged texture:
      `[live-draw] texture colour flags: fp <loc>:<offset> unit <n> fmt .. gamma .. expand .. wrap .. filter ..
      remap .. packer .. colour fmt ..`. Log only, nothing changes. It costs a little CPU per draw until its 64 lines are out, then nothing. Next: run at the 2-1 start with it on. Then
      compare with the macOS build at the same spot, which applies the flags.
    - Also not applied on Windows: the texture LOD bias (SET_TEXTURE_FILTER bits 12:0). If it is added, it goes
      into sampler_key at bits 51-63 (anisotropy uses 48-50).
207. **GPU power smoothing warms the boot too (LD_GPU_WARM, 2026-11-15):**
    - Report: the same PC powered off at once in another title's port on this runtime, with LD_GPU_WARM on: the
      warm thread had filled no gaps, because it only ran within 250 ms of a Present and the game was still
      booting (no frame shown yet). Long loads that stop presenting had the same hole.
    - Fix (rsx_live_draw.c ld_warm_thread): it runs whenever the renderer is up and the game window exists and is
      not minimised, frames or not; a minimised or closed window still stops it unless frames are being presented.
    - Checked (sandbox copy, LD_GPU_WARM=2 LD_GPU_TS=1, 45 s from start): the first one-second line already shows
      853 ms of warm chunks, then 960-1000 ms in every second while the game itself used 0.1% of the GPU.
208. **Crash at the first Nexus arrival (GitHub #50, #44): the render thread dies in free(); Windows' crash record
     in the REPORT zip (2026-11-16):**
    - #50 (i7-9700F, RTX 3080, v2026.11.15, 30 fps): tutorial -> Vanguard -> the first arrival in the Nexus. At
      (0, 479.8, -32.15), turning the camera left, the game closed. #44 (i5-1334U, Iris Xe) crashed at the same
      coordinates with an access violation on the render thread.
    - Symbolised: the player's stall-sampler RVAs match the v2026.11.15 SETUP build exactly. All 96 return
      addresses land after call instructions; the exe was relinked with /MAP and is byte-identical apart from its
      timestamp.
    - Where each thread was:
      - The render/vblank thread sat in _free_base <- ld_pso_harvest (free(j->ps) of a finished pipeline job),
        9 ntdll frames deep, from 1 ms after the last present.
      - The main thread and HighGraphics were in waits downstream of that.
      - Then every thread stopped for about 4.4 s, the audio mixer and the perf thread included. HighGraphics'
        Sleep(0) poll used 4% instead of 100%. The process ended with no [CRASH] line.
    - That is Windows ending the process on heap corruption (0xC0000374 via Windows Error Reporting), which
      skips our exception filters. Inferred, not proven: the sampler keeps no ntdll frames.
    - The pipeline-job lifecycle reviewed clean (state and SetEvent under g_ld_pq_lock, harvest only on finished
      jobs). So free() only found damage done elsewhere: the renderer, the runtime or the driver, all on one heap.
    - Tried and dropped: HeapValidate before those frees (and a whole-heap LD_HEAP_CHECK mode).
      - A standalone test on Windows 11 26300 (clang-cl, /MT and /MD; the CRT heap is GetProcessHeap()): blocks
        of 40 B to 600 KB, overrun by 8-64 bytes into the next block.
      - HeapValidate called every block, its neighbour and the whole heap valid, every time. The next free()
        then ended the process with 0xC0000374, no message.
      - So that check would never fire. It does show the #50 signature: a silent death in free() with that
        code.
    - Shipped:
      - tools/make_report.py adds crash.txt to the REPORT zip: Windows' event-log entries (1000/1001/1002) and
        Windows Error Reporting lines for DemonsSoulsRecomp.exe from the run's start to 5 min after its last log
        line. The next report says the exception code and the faulting module.
      - Checked on this PC: it finds a Nov 6 test crash (nvwgf2umx.dll, 0xc0000409), with the user name scrubbed.
      - Review fixes in the same change:
        - PowerShell output comes back base64-encoded UTF-8; localised text in the console code page crashed the
          decode.
        - Events match on their insertion strings too; Message is empty when the provider's text cannot load.
        - The WER file lists are dropped, and the 8.3 short home path is scrubbed as well.
        - Per-user WER folders are searched.
        - A run folder name written in a non-Gregorian calendar falls back to the folder's creation time.
      - README troubleshooting: "The game closes by itself with no message: run REPORT.bat right away".
    - Next: catch the damaging write itself.
      - Use full page heap on a TEST copy only. Image File Execution Options for DemonsSoulsRecomp.exe with
        UseFilter + FilterFullPath set to the test copy's exe, so the player's own install is untouched. It
        needs admin, so the user sets it up.
      - Play the tutorial into the first Nexus arrival (a warp does not replay it; fix 148's warp repro never
        crashed) and turn the camera at that spot.
      - Page heap faults at the overrunning write, and our crash filter then names it.
      - Do this on the RTX 3070 PC.
- **Test runs vs the user's game:** a test helper's `taskkill /F /IM DemonsSoulsRecomp.exe` killed the
  user's PLAY_DEMONS_SOULS.bat session (exit code 1). Test runs now live in DemonsSouls\testenv (own
  gamedata/saves and hdd0/hdd1, cwd there), end only their own process, run with AUDIO_MUTE=1,
  PAD_MOUSE=0 and no live keyboard.
- **Methodology:** every run is killed, and a run killed mid-copy leaves truncated files in hdd1/cache that the
  next run trusts -- this caused much of the run-to-run variation. Wipe hdd1/cache before every run
  (run_capture.ps1 does). `logs/ref_order.txt` = RPCS3's 148 distinct disc files in boot order; compare a run's
  last `/dev_bdvd` open against it.
- Debug switches added this round: SPU_ATOM_EAS=\<ea,...> (per-task lock-line trace), SPURS_TASK_WATCH_ELF=\<hex>,
  LFQ_DBG also dumps the polled queue line.

144. **Havok's SPU semaphore wait sleeps instead of spinning (2026-11-12, GTX 1070 Max-Q laptop, i7-8750H):**
    - Laptop, Boletaria 1-1 start: "spu job" threads (SPU dispatcher + SPURS pool) at 215-244% of a core, 218% of it
      user time. In game the CPU holds only \~2.5 GHz (idle 3.3-3.7; a firmware power limit: Windows reports no limit
      flags), so every busy-waiting core costs every other thread clock.
    - Profile (an outside sampler suspending the threads every \~1 ms, weighted by QueryThreadCycleTime, symbolised
      against a /MAP relink of the exact exe): image 6 func_1781C <-> 178B8 = 11.5% of spu job cycles, almost all in
      spu_rdch(SPU_RdEventStat) + the memcmp of spu_resv_lost_poll; the dispatcher (image 1) 39%.
    - What it is (agent workflow, read-only): image 6 is Havok's hkpIntegrate SPU task (taskset 0x179ED800, run on
      pooled "spu job" threads). When its job queue is empty it waits on a semaphore at queue+0x74 (low 16 bits =
      count): GETLLAR the line, count 0 -> event mask 0x400 (Lr), rdch RdEventStat, ack, GETLLAR again. Released by
      func_17638 (PUTLLC add + sys_spu_thread_send_event to wake PPU waiters). The same P() is in images 7 / 8
      (hkpCollide / hkpCollisionQuery) and 9 (hkaSpu, anim sampling). On hardware that rdch stalls; here it returns
      at once (SPU_CH_BLOCK off), so the task spun \~1 us passes for as long as the queue stayed empty.
    - Fix (runtime/spu/spu_channels.c spu_rdch_lr_wait, called from the four lifted sites 0x178B8 / 0x11BF8 / 0x13F18 /
      0xB538 via lifted-code.patch): when only Lr is enabled, a reservation is held and the line is unchanged, spin
      50 us (SPU_LR_WAIT_SPIN_US), then sleep with WaitOnAddress on a new per-context lr_seq. The wake is the existing
      one: every coherent writer (PPU store / stwcx., SPU PUTLLC / PUTLLUC / DMA PUT) raises Lr on the holder and
      calls spu_ch_wake, which now bumps lr_seq when lr_waiting is set -- no lock (it runs under the lock-line lock).
      Waiter: lr_waiting = 1, read lr_seq, check Lr / resv_valid / memcmp, sleep (all seq_cst), so a notify between
      the check and the sleep changes lr_seq and WaitOnAddress returns at once. Writers that bypass the notifier:
      memcmp re-poll every SPU_LR_WAIT_POLL_MS (1). Every wait ends by SPU_LR_WAIT_MAX_MS (16), so a task of a
      shut-down taskset still reaches its next GETLLAR and halts. Then the normal spu_rdch runs: the guest sees the
      same values. Image 9 off by default (SPU_LR_WAIT_IMG9=1): HighGraphics waits on the anim tasks every frame.
      Off under SPU_LOCKSTEP. SPU_LR_WAIT=0 = old spin. SPU_LR_WAIT_STATS=1 = "[lr-wait]" every 5 s per image
      (how waits ended, length histogram, wake latency after a notify).
    - Result (laptop, test copy of the save, DES_WARP_AT=140:2,0,999, stand / walk / camera spin, 72 fps mode, 60 s
      cool-down before every run; 3 runs on, 5 off): spu job 176-197% (on) vs 215-244% (off), process 492-534 vs
      534-583, i.e. \~0.4 of a core less. fps 28-34 vs 30-35, within run-to-run noise; CPU clock unchanged
      (2.52 vs 2.47-2.57 GHz: the spin was mostly PAUSE, which costs little power); synth2 still at its ceiling
      (93-96% walking). Image 6: 110-146 waits/s, 85-90% of them 1-5 ms long, woken by notify (re-poll \~0-2 per 5 s,
      cap 0), wake latency mean 14-27 us. Images 7 / 8 did not wait on this route. Same warning lines in the log as
      with SPU_LR_WAIT=0 (one [spu-spin] img=2, 16 shut-down-taskset stops).
    - Reviewed by an agent workflow (design + 2 adversarial reviews, then 3 review lenses on the diff with each
      finding verified): the reviewers' changes are in (no lock in the waker; claim-once settings; stats tied to
      the bump that woke the wait; PS3_FTRACE logs the whole wait as one SPU_WAIT span). Known: SPU_IDLE_STATS now
      counts these waits as work, not idle.
    - Next on this laptop: the dispatcher (image 1, 39% of spu job): it acks with 0, so Lr stays set and its idle
      loop never pauses; a sleeping idle wait there needs the same care plus an fps A/B (HighGraphics hand-off).

145. **The SPU command dispatcher sleeps while its queue is empty; on this laptop 1-1 is the game's frame skip, not 31 fps (2026-11-12, GTX 1070 Max-Q laptop, i7-8750H):**
    - What 1-1 really shows here (PS3_FTRACE + the perf log's draw count, 72 fps mode, walking at the Boletaria start): 31-35
      presents a second, but every second one is a catch-up frame without its 3D scene (1 draw) 1-2 ms after a full one --
      fix 72's frame skip, which fires once a frame takes over 36 ms of real time. Full pictures 15.7-17.6 a second, 95th
      percentile gap between them 73-83 ms. In 30 fps mode 20-21 full a second. GPU 13-25% busy at 746 MHz: not the GPU.
      The chain per full frame (\~58 ms): HighGraphics runs \~26 ms, polls \~13 ms for the dispatcher's reply (0x00ACB0A0),
      waits \~7 ms on the vblank semaphore and 13-23 ms in cond_wait (0x00B5D65C) for the game step and the SPU anim
      tasks (image 5, \~10 ms single task). The CPU runs at 2.5-2.8 GHz with the ACPI thermal zone at \~92 C.
    - DES_FRAME_SKIP=0 (fix 72's switch, no code change), A/B 2 + 2 runs, frame skip on / off, walk window: full pictures
      15.7 / 16.1 -> 29.5 / 28.0 a second, 95th percentile gap 83 / 76 -> 44 / 46 ms; game time 0.98 / 0.99 -> 0.96 / 0.93
      of real time (the adaptive step holds speed only down to 30 steps a second). HighGraphics then 96-98% busy: its own
      CPU (\~34 ms per frame at this clock, a flat profile over lifted PPU code; \~10% lock-line coherency) is the limit.
      Not made the default: it trades \~5% game speed for twice the pictures, a pacing call (players can set it in Extra
      settings).
    - The dispatcher (image 1, fix 112's native chain or the lifted 0x5120 -> 0x4694 loop): idle, it reads RdEventStat,
      acks with r5 = 0 (so Lr stays pending), GETLLARs the queue line and compares word 0 with its cursor (LS 0x13400) --
      it spins on hardware too, which costs an SPU nothing; here a host core between HighGraphics' bursts. Fix 144's wait
      cannot be used (its predicate accepts the stale Lr).
    - Fix (runtime/spu/spu_channels.c spu_rdch_dispq_wait, called at both 0x5120 sites via lifted-code.patch): spin
      SPU_DISPQ_SPIN_US (200), then sleep on fix 144's lr_seq until the reserved line loses its reservation or its bytes
      differ from the GETLLAR copy; 1 ms re-poll and 16 ms cap as fix 144. Then the normal spu_rdch: same guest values.
      spu_coherency.c: both notifiers store resv_valid = 0 before the locked OR now (review finding: stored after it, a
      same-bytes write could clear resv_valid unseen by a waiter while later writers, seeing no holder, skipped the wake --
      up to one re-poll late). SPU_DISPQ_WAIT=1 / 0; unset = on only on Windows without fix 132's hot cores (fewer than 8
      physical cores, or DES_DISPQ_NATIVE=0): with its own core the spin costs nobody anything. Stats: SPU_LR_WAIT_STATS=1
      ("dispq img1" line). sys_ppu_thread.c: ps3_hot_cores_reserved().
    - A/B (frame skip off, 2 + 2 runs, on / off, walk): full pictures 25.4 / 28.0 vs 26.0 / 26.6 (noise), spu job 153-158%
      vs 169-174%, process \~0.2 core less. \~150 waits a second, \~125 ending inside the spin, \~25 a second (one a frame)
      sleeping 5-16 ms and woken by notify, wake latency mean 18-42 us; re-poll 0, cap 0.
    - Reviewed (agent workflow: wake / semantics / performance lenses, each finding verified by a refuter): two confirmed and
      fixed (the notifier order above; the default with DES_DISPQ_NATIVE=0). Rejected: the standalone SPU fixtures do not
      link -- they already did not before this fix (lv2_spu_receive_event).
    - Tried, not changed: HighGraphics alone on one physical core (an outside CPU-set pin at 40 s, every other thread
      off that core; frame skip off, 2 + 2 runs): walk 27.8 / 27.9 vs 25.5 / 27.1 full pictures a second -- maybe +5%,
      inside the noise; synth2 unchanged. A one-slot fix 132 for 6-7 core CPUs would need more runs first.
    - 60 at 1-1 on this laptop would need HighGraphics' own frame (\~34 ms) about halved; fixes 144 / 145 free CPU
      (\~0.6 core together) but this CPU's clock is held by heat / power, not by how many cores are busy.
146. **Cube maps read with the RSX's face stride: full mip chain per face, 128-byte aligned (2026-11-12, GitHub #24):**
    - #24: with the PC Remaster mod the character creator's textures are garbled. The desktop found the
      mechanism: the mod sets g_LightingType 3 on player materials, which samples the env-specular cube. In the
      Create Profile scene that cube is 64x64 DXT1 with 7 levels (LD_CUBE_LOG: face 2728 -> 2816 bytes).
    - Cause (libs/video/rsx_live_draw.c): faces were read back to back at total / 6, and the DXT path also cut the
      chain at 4x4 before sizing a face. The RSX stores each face as the FULL declared chain and starts every face on
      a 128-byte boundary (disc TPFs: 5 * align128(chain) + chain). rsx_texture_cube_face_stride already said so for
      rsx_draw_engine and the Metal backend.
    - Fix: ld_cube_face_stride (that helper) for both cube decode paths, and texture_source_span covers 5 strides +
      the last face's chain (never less than before). 0 (no layout for the format) keeps the old reading.
      LD_CUBE_LOG=1 prints each cube's old and new face stride once.
    - Checked on the vanilla game (1-1): 128x128 DXT1, 8 levels: 10920 -> 11008; 32x32 DXT1, 6 levels: 680 -> 768;
      32x32 ARGB, 1 level: unchanged. A raw dump of the 128x128 cube is 65976 bytes = 5 * 11008 + 10920; decoded
      offline, faces 1-5 at the old stride start early (a stripe of the previous face's mips on top, picture shifted),
      at the new stride they are clean. Vanilla shiny surfaces were subtly off too.
    - Confirmed with the mod (PC Remaster 0.95, tools/install_remaster.py, fresh profile, DES_SKIP_INTRO=1, keys
      ENTER, ENTER, E, E, DOWN, E, 11 x DOWN, E to reach Create Profile): the fix 145 build shows the knight's face
      and chest covered in blotchy, garbled patches; with this fix both are clean. Remaster gameplay (1-1 start):
      armour reflections clean, no crash. destest/run.sh now takes DES_GAME and GAMEDATA_SRC (gamedata_empty).
    - The Load Game screen's character portraits (drawn live from the model) had the same pale, blotchy face with
      the mod (user report); fixed by the same change (fix 145 build vs this one, same save). The loading screens'
      art (Yurt, Old King Doran) is unchanged by it and identical with and without the mod.
147. **A full diagonal on an Xbox pad jogs: radial stick deadzone (2026-11-12, GitHub #42, #43, #22):**
    - Report: on an XInput pad a full push off the straight line walks; the keyboard's W+D jogs.
    - Cause (libs/input/cellPad.c): the 24% deadzone (7849) and its rescale were applied to each axis on its own, so
      a full 45-degree push read (206, 50) -- magnitude 0.865. The game takes sqrt(x^2 + y^2) through its own 0.37
      radial deadzone (func_001C3000).
    - Measured in the game (1-1, PAD_STICK_SEQ holds of 3 s, mirrored so the player goes back and forth;
      DES_WHERE=0.1, median speed per hold): walk vs jog is a switch, not a slope -- walking ~1.7 m/s, jogging
      ~3.8 m/s. Threshold: a stick magnitude of ~0.945 ((b - 127.5) / 127.5 per axis): 128,8 walks, 128,7 and
      128,248 jog; 218,38, 214,42 and 216,40 (diagonals) jog; 206,50, 212,44, 200,56 and 128,20 walk.
    - Fix: pad_xinput_stick treats each stick as one vector: radial deadzone, the rest rescaled along the stick's
      direction, a push 0.95 out or more counts as full (PAD_STICK_OUTER=<0.5-1> changes that, for round gates
      that stop short on a diagonal). Y is still reflected about 128 (256 - v), so a centred stick is never 127.
    - Checked (the function on its own): a full push jogs in all 3600 directions tested (the old mapping walked in
      2316); centre and drift give 128,128; a stick that only reaches 0.92 on the diagonal still jogs. The right
      stick changes too: the diagonal camera speed goes from 0.615 to 0.707 per axis. SDL (macOS) is unaffected.
    - Still to check with a real Xbox pad: 30 / 45-degree full pushes jog, camera, menus, drift at rest.
148. **Crash lines identify themselves without a PDB; the render thread is named "rsx render" (2026-11-12, GitHub #44):**
    - #44: an access violation reading 0x1B on the render thread in the Nexus (Iris Xe, 1.5x, 30 fps) could not be
      symbolized: players have no PDB and the build was patched in place.
    - runtime/ppu/tests/boot_main.cpp, the crash filter now also prints: all 16 registers (first, before anything
      that could touch bad memory), the .pdata function range of rip, the 16 code bytes at rip (ReadProcessMemory --
      a __try around an inlined copy catches nothing under clang-cl /EHsc, found by review), or for a bad rip the
      return address on the stack; "execute fault" for jumps to bad addresses; and on host threads the thread name.
      rsx_live_draw.c names its render thread "rsx render", so the crash line and the perf "thr" lines say so.
    - Checked with a temporary forced fault on the render thread: a bad read (the line shows 'rsx render', the
      registers, the function range and 0F B6 04 25 1B 00 00 00 = the read of 0x1B) and a call to 0x1B (execute
      fault, code unreadable, return address rva). The hook is not in the build.
    - Repro attempt: Nexus (warp) at 30 fps, 1.5x and 2x, ~4 min each: no crash on the RTX 3070.
149. **Anisotropic filtering as the game asks for it (2026-11-12, GitHub #19):**
    - decode_sampler always used MaxAnisotropy 1. TEXTURE_CONTROL0 bits 4-6 hold the RSX's max anisotropy (0..7 =
      1, 2, 4, 6, 8, 10, 12, 16x), and Demon's Souls sets 2x, 4x and 16x on many of its trilinear textures
      (LD_ANISO_LOG=1 lists each setting once) -- likely why it looked less crisp than RPCS3.
    - Fix: D3D12_FILTER_ANISOTROPIC at the game's level for samplers linear in min, mag and mip (point-filtered and
      unmipped ones -- UI, fonts, lookups -- unchanged); the level is part of the sampler cache key. LD_ANISO=<2-16>
      raises it everywhere that qualifies, LD_ANISO=0 turns it off (1x, as before; for weak integrated GPUs).
    - Checked at 1-1: the stone floor shows clearly more detail at a distance, HUD identical; 59.5 vs 59.2 fps at
      the 60 cap on the RTX 3070 (no measurable cost there). A launcher option is the main rig's (launcher) side.
300. **macOS: internal resolution (DES_RES_SCALE; 2026-11-13, MacBook M2 Pro; was "fix 150" until the merge
     with the native Linux branch, which has its own 150 -- Mac fixes number from 300):**
     - User: on the Mac a bigger window was only the 1280x720 picture stretched; the Windows build has had a
       resolution scale since fix 74.
     - How (rsx_metal_backend.m, a hook in rsx_draw_engine.c): the draw engine keeps working in the guest's
       pixels. The Metal backend creates every colour and depth target at the scale times the size the engine
       names and scales what the engine says in pixels: viewport, scissor, clear rectangles (both edges of a
       rectangle through the same rounding, so 1.5x has no gaps). What goes back to the guest is at the guest's
       size again: colour readback takes the mean of each guest pixel's host pixels (whole scales; the exposure's
       small float targets, fix "float targets to guest"), depth readback and depth-as-colour take the depth at
       each guest pixel's centre, a new target's seed from guest memory is repeated up. ZPASS counts are divided
       by the scale squared (never to 0 for a visible draw). The engine keeps WPOS in guest pixels through
       rsx_fp_apply_wpos_scale (fix 108's), keyed into the pipeline; g_rsx_engine_res_scale is 1 unless a backend
       sets it, so the Vulkan and D3D12 engine backends are unchanged.
     - The scale is per target: square targets of 1024 or more a side (the 2048x2048 shadow map and its colour
       target) stay at the guest's size. Scaled too, 2x cost 38 fps instead of 45 at the Boletarian Palace start.
       PS3RECOMP_METAL_RES_SHADOWS=1 scales them.
     - Settings: DES_RES_SCALE / LD_RES_SCALE as on Windows (quarter steps 1-4; mac/play.sh passes them
       through); DemonsSoulsLauncher.app has Resolution (1x, 1.5x, 2x, 3x), saved as res_q / res_scale like the
       Windows launcher.
     - Checked (sandbox, Boletarian Palace start, the game's surface captured at its internal size): 2560x1440
       and 1920x1080 pictures; downscaled to 1280x720 they differ from 1x by a mean of 2.2 / 2.3 of 255 (edges),
       mean brightness 33.3 / 38.8 / 34.5 against 33.2 / 38.7 / 34.4 (so the exposure reads back right), no dark
       or bright line on the right and bottom edges, HUD and bushes as at 1x. Frame rate there, 120 s runs:
       1x 58, 1.5x 47, 2x 45 fps. Not checked: 3x, other areas, cutscenes, the menus' render-to-texture
       (character preview), fog gates, boss rush's timer at a scale (it is drawn at the present, so it should
       be unaffected), a long play session.
     - Also in this commit: fix 200's new line in cellSaveData.c read `ds.st_mtime` on a host stat, which that
       file undefines for macOS and glibc (the Mac build stopped there after the 2026-11-12 update):
       HOST_STAT_MTIME picks st_mtime (Windows, unchanged), st_mtimespec.tv_sec (macOS) or st_mtim.tv_sec.
       Not built on Linux.
301. **macOS: 2x from 42 to 60 fps -- the exposure read-back no longer waits for the GPU; dispatcher sleep on (2026-11-15, MacBook M2 Pro):**
     - User: a stable 60 and beyond on Apple silicon. Measured at the Boletarian Palace start (sandbox, 120 s runs,
       `sample` of the game for 8 s): no frame thread was at its limit on its own -- HighGraphics 74% busy, the
       RSX thread 67% busy and 31% inside -[MTLCommandBuffer waitUntilCompleted]; one SPU thread (the command
       dispatcher, image 1) at 99.6%.
     - Cause 1: eng_float_targets_to_guest (the Mac's own fix for the exposure, MACOS.md) stores the small float
       targets to guest memory every frame through submit_and_wait + readback, so the RSX thread waited out the
       whole frame's GPU time once a frame. With RSX_ENGINE_FLOAT_WRITEBACK=0 (no store, wrong exposure) 2x ran
       at 59.9 fps instead of 40.6: the wait was the entire cost of 2x.
     - Fix 1 (rsx_metal_backend.m): the Metal backend implements readback_begin / readback_end, the two
       optional entries the native Linux build added to rsx_draw_engine.h for the same store (its Vulkan
       backend has them; they arrived on main while this was being measured, and the engine side here is
       theirs). The copy of the target is a record in command order, into a shared buffer, so it goes out
       in the frame's own command buffer; the engine collects it at the next flip, when that command buffer
       has normally completed (readback_end waits when it has not), scaled back to the guest's size at an
       internal resolution above 1x. The value reaches the guest one flip later than before.
       RSX_ENGINE_FLOAT_DEFER=0 is the old wait. Measured with an engine-side version of the same idea
       (a fetch that never waited); the adopted one was run again after the merge, see the last line.
     - Cause 2 / fix 2: fix 145's dispatcher sleep is opt-in outside Windows ("measured on Windows only").
       mac/play.sh now sets SPU_DISPQ_WAIT=1 unless it is set. Stats on the Mac: about 900-1250 waits a second,
       about 100 a second ended by a notify, wake latency mean 19-24 us, re-poll 0.
     - Result (same spot, old = RSX_ENGINE_FLOAT_WRITEBACK_WAIT=1 SPU_DISPQ_WAIT=0 on the same build):
       1x 57.7 (lowest second 55) -> 59.8 (54) fps, CPU time 6:55 -> 5:46 of a 120 s run;
       2x 42.4 (37) -> 60.0 (59) fps, CPU time 6:22 -> 5:52. Captures at 1x and 2x: mean brightness unchanged
       (33.2 / 38.7 / 34.4), mean difference from the earlier captures 0.5-0.7 of 255. 3x (3840x2160): 59.9 (55)
       fps, no capture looked at.
     - After it (2x, sample): HighGraphics 84% busy with 11% in its own frame limiter's sleep, the RSX thread 83%
       busy (texture and fragment program hashing 20% of it), synth2 61%. Not done: that hashing; rates above 60
       (needs present pacing the Metal path does not have). Not checked: other areas, a long session, how the
       later exposure value looks when walking from dark to bright.
302. **macOS: frame rates above 60 (DES_FPS=unlimited / a number); less hashing on the RSX thread (2026-11-15, MacBook M2 Pro):**
     - User: an unlimited test, as high as it goes. PLAY.bat's unlimited mode is not D3D12-only: DES_60FPS=1,
       PS3_VBLANK_HZ=480, PS3_CLOCK_SCALE=200 and DES_MAX_FPS=240 (fix 43: the adaptive step's floor; without it
       the game itself runs fast above 60 steps a second -- the first Mac run at 70 fps did).
     - mac/play.sh takes DES_FPS=unlimited and a whole number 31-240 with PLAY.bat's arithmetic; the launcher's
       Frame rate has "120 fps" (custom_fps) and "Unlimited", saved with the Windows launcher's codes 5 and 4.
     - Measured (sandbox, 1x, god mode, per archstone: stand 10 s, camera spin 15 s, walk 12 s, walk and turn
       13 s, walk back 10 s; frames the game published a second, mean / lowest second):
       Nexus 145/136, 131/122, 128/114, 135/126, 117/103; Boletaria 1-1 74/71, 96/91, 99/79, 93/78, 99/92;
       Shrine of Storms 131/128, 135/117, 134/129, 131/127, 135/132; Latria 4-2 74/71, 110/99, 119/114, 118/117,
       116/110; Valley 135/131, 165/145, 185/177, 169/151, 182/169; Stonefang 146/125, 155/152, 165/160, 157/153,
       154/147. The window shows at most the screen's 120.
     - Game speed (DES_STEP_STATS, 5 s windows over the last minute of each stop): mean 1.00-1.03 of real time,
       but single windows from 0.84 to 1.43 (Latria 4-2) -- the adaptive step chases a rate that moves. Not
       compared with the same statistic at the 60 cap.
     - What holds Boletaria at ~70 standing (sample, uncapped): HighGraphics 84% busy (14% of it in
       spu_coh_notify_write_ppu) and 15% in its usleep poll for the SPU dispatcher; the dispatcher 79% busy; the
       RSX thread 82%. HighGraphics and the dispatcher hand work back and forth, so both are the limit.
     - RSX thread (rsx_draw_engine.c), 82% -> 73% busy at that spot, the rate unchanged there, measured with
       two changes: (a) a memo for the fragment program's structural hash, computed twice per draw before;
       the native Linux merge brought its own program memo (eng_prog_memo) for the same cost, and that one
       is what is in the tree. (b) Textures: one whose bytes have ever changed under the engine is hashed in
       full on every frame it is used, as rsx_live_draw.c does since fix 138; one that never has gets the
       sparse check each frame and the full hash every 16th frame (was every 8th, and every frame up to
       16 KB; now every frame only up to 2 KB). PS3RECOMP_ENG_TEXHASH_FULL=1 is still the full hash every
       frame.
     - Not done: present pacing above 60 (frames go to the window as they finish), the game-speed swings,
       HighGraphics' own time. Not checked: a picture comparison after the texture hashing change beyond the
       tour's runs finishing without renderer errors; menus and movies above 60.
303. **macOS: frame pacing -- the game's clock on the screen's refreshes, frames held for theirs (2026-11-15, MacBook M2 Pro, 120 Hz):**
     - User: pacing so that above 60 looks smooth. Measured first (new in the window host's stats line: how
       many refreshes each shown frame was up, from the drawables' presented times): at 60 fps on the 120 Hz
       screen only 67-80% of frames were up 2 refreshes, the rest in 1 + 3 pairs (raw gaps over 200 frames:
       134 x 16.7 ms, 33 x 8.3 ms, 33 x 25.0 ms), in stretches as the guest's free-running 120 Hz vblank clock
       drifted across the display's. So 60 was uneven too. At 120 fps in Stonefang 99.5% were up 1.
     - Fix, three parts (rsx_host_surface.h, tools/host_window/host_window.m, rsx_metal_backend.m; one
       stand-in in rsx_live_draw.c):
       (1) The window host writes the vblank of every frame it shows (the drawable's presented time) and the
       refresh period measured between them into the shared control page; rsx_live_draw_display_vblank on
       macOS returns them, so boot_main's existing display lock (fixes 53 / 102) runs the guest's vblank ticks
       on the real refresh grid. Nothing shown for 0.25 s = no grid, the ticker free-runs.
       (2) Alone that was worse (39% uneven with ticks on the vblank itself: frames then arrive right at a
       deadline). The host also reports where in a refresh interval frames arrive (circular mean over about
       half a second); the game shifts the grid it hands the ticker by a third of the error per report until
       they arrive at the aim (PS3RECOMP_METAL_PACE_TARGET, default 0.55 of an interval, 0.05 when the host
       holds frames for an even number of refreshes). Fixed phases measured at 60 fps: 0 -> 38.8% uneven,
       0.25 -> 24.9, 0.5 -> 2.8, 0.75 -> 19.5; the steered version 3.6% at 0.55.
       (3) The host holds each frame for its refresh: when the game publishes a whole number K >= 2 of
       refreshes apart (60 fps on 120 Hz: 2), a frame is presented at the vblank K after the last one's
       (presentDrawable:atTime:), not at the next one; a frame too late for that goes out at once and the
       cadence restarts. K = 1 (120 fps on 120 Hz, or no whole ratio) is shown as it comes.
     - Result (sandbox, 120 s runs, last 30 s): 60 fps at the Boletarian Palace start 99.6% of frames up
       exactly 2 refreshes (0.4% uneven, most of that single long frames); at 2x 98.6% against 96.2% unpaced
       in the same session. 120 fps in Stonefang 99.5% up 1 with or without it (already even when held). 120
       fps mode at the Palace start, where the game makes about 74: it settles on 60 with 90.5% up 2.
     - Cost: publish-to-screen delay at 60 fps 19.0 -> 24.0 ms on average (the hold), at 120 fps 23.9 -> 25.0.
     - LD_VBLANK_LOCK=0 (clock), PS3RECOMP_METAL_PACE=0 (steering), HOST_WINDOW_PACE=0 (hold) turn the parts
       off; PS3RECOMP_METAL_PACE_LOG=1 logs the steering.
     - Not done: rates that do not divide the screen's (72, 90, unlimited) stay uneven -- that needs a variable
       refresh the windowed layer does not get. Not checked: a 60 Hz external screen, moving the window to
       another screen mid-game, by eye (all of this is from presented times), fights and menus.

304. **Android: the APK builds on macOS too (2026-11-17, MacBook M2 Pro, macOS; scripts shared with Linux):**
     - The four android/*.sh scripts assumed a Linux PC: the SDK in ~/Android/sdk, the NDK's host tools under
       toolchains/llvm/prebuilt/linux-x86_64 (build_apk.sh's llvm-strip: "no llvm-strip in the NDK" on a Mac,
       where the folder is darwin-x86_64, a universal binary despite the name), `sort -V`, and messages that
       name linux/native/build.sh. macOS's /usr/bin/java is a stub, so gradlew found no Java either.
     - Fix: android/env.sh, sourced by all four (NOT Mac-only files: the Linux build runs through it too). It
       picks by `uname -s`: the SDK default (~/Android/sdk, ~/Library/Android/sdk on macOS,
       %LOCALAPPDATA%\Android\Sdk under Git Bash / MSYS2), the NDK host folder and an .exe suffix, the
       prefix and source folders beside the SDK folder (Linux: ~/Android/prefix-arm64 and ~/Android/src, as
       before), JAVA_HOME on macOS when unset (Homebrew's openjdk@17, else /usr/libexec/java_home -v 17),
       and the lift command to name in messages. The newest NDK / build-tools are picked by a numeric sort
       on the folder names instead of `sort -V`. Every value can still be set from the environment.
     - No change was needed in the C/C++ sources, CMake, Gradle or the patches: Homebrew's cmake 4.4.5 and
       ninja 1.13.2 configure SDL2 2.30.12, glslang 15.4.0 and the game with the NDK toolchain as they are.
     - Built here from origin/main da498ec in a separate worktree, lifted with mac/rebuild.sh toolkit lift:
       libmain.so 2.0 GB with debug info, 330,474,144 bytes stripped (aarch64, exports SDL_main and the touch
       pad's JNI function, LOAD segments 16 KB aligned); app-debug.apk 322 MB, both libraries stored
       uncompressed, `zipalign -c -P 16` passes, minSdk 29 / compileSdk 35.
     - Slow here: the compile took 68 min wall (42,671 s of compiler time over 326 steps; the four largest
       lifted files 23-28 min each) against 10 min 41 s / 8,294 s on the Ryzen 7 5800X. The Mac has 16 GB
       and ninja ran 12 jobs of up to 2 GB each; memory pressure is the suspect, NOT measured. Try JOBS=6.
       The APK step took 43 s (first run, with Gradle's downloads).
     - NOT tested: the APK was not installed or run anywhere (no phone connected, no emulator), so nothing
       says a Mac-built APK behaves as the Linux-built one. The Linux and Windows paths of env.sh were not
       run: Linux keeps its old defaults by reading; Windows (Git Bash) is written blind, and gradlew.bat is
       not in the repository.

305. **macOS: the internal resolution reaches the window; MetalFX, window modes, colour LUTs, texture packs; SPU,
     SPURS and Metal fixes; native regression tests (2026-11-19, branch macos-perf-2 merged over fixes 300-303):**
     - Internal resolution on the window launcher: fix 300 renders at the scale, but the host surfaces were asked
       for at the guest's size (host_attach(s_width, s_height)), and tools/host_window makes what it is asked for,
       so the present point-sampled 2560x1440 down to 1280x720 and the window stretched that. The display surfaces
       (host surfaces, the backend's own drawable, the headless target) are now res_px() of the guest's size, with
       the scale from rsx_draw_engine_res_scale_wanted(), so the picture leaves at the internal size. The scale
       itself is fix 300's (per target, shadow maps at the guest's size, ZPASS and readback at guest pixels).
     - The polygon offset's slope term is multiplied by the target's scale at encode: it multiplies the depth
       change per pixel, which a target rs times finer has rs times less of (decals and other offset geometry
       kept half their offset at 2x).
     - PS3_UPSCALE=metalfx (MetalFX spatial, macOS 13+, loaded at run time), PS3_WINDOW_MODE / PS3_DISPLAY /
       PS3_VSYNC / PS3_WINDOW_ICON (tools/host_window and the backend's window), PS3_LUT / PS3_LUT_PRESET /
       PS3_LUT_STRENGTH / PS3_VIGNETTE / PS3_GRAIN (a present pass built only when one is on), PS3_MODS /
       PS3_MODS_DIR / PS3_MODS_DUMP (texture packs through the backend's image_load / image_save; Mac and Linux).
       The keyboard / mouse icons (fix 134) are separate and unchanged. mac/launcher drives them and now passes
       DES_RES_SCALE (and clears LD_RES_SCALE) instead of its own variable.
     - SPU / SPURS: WAIT_SIGNAL consumes its bit under the lock-line lock and rechecks through an epoch, so a
       signal between the test and the sleep is not slept through; the taskset shutdown and parked registries
       grow and are read under a lock (a fixed 64-entry table stopped tracking later tasksets), keeping fix 120's
       exported memo and fix 114's commit-interest marks; SPU ELF and SPURS job descriptors are bounds-checked
       before anything is copied; csflt / cuflt in NEON with the SPU's truncation and extended range; ordinary
       lifted programs unwind on stop. ds_guest_setjmp.cpp's stack grows instead of dropping the oldest entry.
     - Metal: pipeline compiles drain before teardown and a released pipeline is never published by a late
       compile; samplers indexed by key instead of a linear scan (1M lookups 43 -> 2.6 ms).
     - mac/test.sh: 30 synthetic regressions (no game files), optionally under ASan / UBSan.
     - Checked: mac/test.sh 29 of 30 (test_subchannels embeds the SDK's engine suite, whose check "a write between
       the sampled blocks is noticed by the full hash (0 frames)" fails on main alone since fix 302's 16-frame full
       hash); the SDK's test_metal_poly_offset 276 / 276 (it needed stubs for fix 134's icons and the report
       store to link); mac/launcher cargo test 70 / 70. Not checked on this merge: the game itself (2x on the
       window, MetalFX at 2x, texture packs, long sessions).

306. **An idle dispatcher sleeps: the title screen no longer keeps a core at 100% (adaptive fix 145; Power saving
   option; GitHub issue #59, 2026-11-29, RTX 3070 / 5800X PC, Windows build through Proton):**
   - **Report:** a laptop (i7-14650HX) ran at 95 C with its CPU boost on, even before loading a save.
   - **Measured** (headless, 60 fps as PLAY.bat, per-thread CPU over 60 s): title screen 1.72 cores, of which the
     SPU command dispatcher ("spu job") 99.6%: fix 145's empty-queue sleep is off whenever fix 132 reserved hot
     cores (it has a core of its own, so its spin takes nothing from other threads) -- but it is still a core at
     100% for the whole run. Standing in 1-1: 4.1 cores, dispatcher 99.4%. Fix 145 always on: title 0.73 cores
     (dispatcher 5.7%), but Latria 4-2 uncapped 63.4-63.9 -> 58.8-59.6 fps (3 runs each), the wake latency.
   - **Fix:** a third mode, adaptive, the default where fix 145 was off (spu_channels.c, SPU_DISPQ_WAIT=2): per
     200 ms window the share of time the dispatcher waited on an empty queue; above 85% it sleeps (spin
     SPU_DISPQ_SPIN_US, then wait, as fix 145), below 70% it spins until work comes and never sleeps.
     SPU_DISPQ_WAIT=0 is the old spin, =1 always sleeps. Result: title 0.76 cores ("idle, sleeps (waiting 99%)");
     Latria uncapped 63.9 / 64.4 / 64.0 fps against 64.0 / 64.3 / 63.2 with the old spin (same); standing in 1-1
     at 60 fps it stays mostly busy (waiting ~45%, a short idle stretch now and then): 4.07 cores, no change there.
   - **Power saving (laptops):** a launcher option (Windows; DES_POWER_SAVE=1 in PLAY.bat / linux/play.sh) sets
     SPU_DISPQ_WAIT=1: the dispatcher sleeps whenever its queue is empty, in play too -- cooler, up to ~6% fewer
     frames in the heaviest areas. macOS and native Linux already default to SPU_DISPQ_WAIT=1.
   - Not measured on Windows or an Intel laptop; the audio mixer's ~21% of a core with sound muted is still open.
307. **The AppImage kit ships mods/, translations/, models/ and textures/ (2026-12-16).** linux/appimage/build-appimage.sh
    copied only setup tools patches project linux docs fonts, so in the AppImage's data folder there was no mods/ (linux/play.sh
    skips mods when `$D/mods` is missing) and no translations/. The pathspec now includes the four folders (tracked files only:
    mods/models/textures are their README, translations/ is 1.8 MB); AppRun already copies the whole kit share into the data
    folder with `cp -rf`, which leaves the player's own archives in mods/ alone. The workflow's path filter covers them too.
    tools/tests/test_appimage_kit.py checks, offline, that the pathspec expands to those files (fails on 5dbb8ff, passes now).
    Not run: the AppImage build itself and its selftest (needs downloads: python-appimage, LLVM, xwin, appimagetool; none cached).

308. **The Tk launcher (linux/native/launcher.py) gets a Saves window, an Updates window and a mod list (2026-12-16):**
     it had none of the Tauri launcher's saves page, and its Update button only worked in a git clone. The logic is
     in `linux/native/launcher_data.py` (no Tk): the save slots, backups through `tools/make_mods.py backup_saves`
     (mod_backups, newest 10), restore (the saves are backed up first, the backup copied aside so the prune cannot
     take it), export / import .zip in the Tauri layout (refuses a console's and an RPCS3 save, bad paths, big
     archives), `setup/run.py update --check` read through the `@@DS` events, and the mods/ archive list. Update
     installs a git clone by `git pull --ff-only` and a release-ZIP copy by `setup/run.py update --install`, then
     the build steps. Not done, and written down in docs/LINUX_NATIVE.md: RPCS3 copy, controls editor, texture packs,
     the saves of Boss rush / Random / Co-op. Tests: `python3 -m unittest discover -s linux/native/tests` (11,
     headless; the window test skips without a display). Run: the windows on :0 against a temp gamedata, with the
     check as --dry-run. Not run: `update --install` of either kind, a check against GitHub, a restore with a real
     save, the pad in the new windows.

309. **Mod menu panel in a 4:3 picture (DES_SCREEN=4:3; 2026-12-16):** the panel was placed for a 16:9 picture (left margin
     3% of the picture, 500 texels at 1/1280 of the picture width each), but in a 4:3 picture the image keeps its own
     aspect and 1 texel is 1/960 of the width, so it took 52% of the width and the clamp against the picture's edge
     (rpf_overlay_image_rect) pushed it to the edge, no margin. project/ds_modmenu.cpp now asks des_screen_picture for
     the picture's shape and, when narrower than 16:9, shows the panel at A / (16/9) of its size (0.75 in 4:3, the same
     factor as the HUD fix) with the left margin and the top at the same fractions of the picture as in 16:9: width
     39% (as 16:9), margin 3%. 16:9 and no DES_SCREEN: unchanged (a wider shape keeps the panel's own aspect, so it is a little narrower). Row text and header scale with the image.

310. **Final polish on the Mac for the release: the engine suite's stale texture check, the launcher's Run box
     (2026-12-16, MacBook M2 Pro, on next-release 5dbb8ff):**
   - **test_subchannels** (mac/test.sh exited 8 since fix 302; the same check fails on Linux): the SDK's engine
     suite still expected "a write between the sampled blocks is noticed by the full hash" after 7 frames. Not a
     renderer bug: the check wrote to a texture it had already rewritten three times, and since fix 302 a texture
     whose bytes have ever changed is hashed in full on every frame it is used (as fix 138), so the write is seen
     at once (0 frames). The 16-frame interval, for a texture that never changed, was not checked at all. The
     check is now three (libs/video/tests/test_rsx_draw_engine.c, a new section in ps3recomp-local.patch): a
     changed texture notices such a write at once; a fresh engine's first texture (slot 0, no stagger) notices it
     exactly 15 presents after a write made one present after its upload, not before; after that it is a changed
     texture too. The engine is untouched.
   - **Native launcher:** the Run box cut its name off ("Run 1 (items + ene..."). It is now as wide as its
     longest name (160 to 210), and Enemy HP takes the rest of the row with the label "HP".
   - **Tauri launcher, seen in its window on the Mac:** the rows of the other systems (data-os) were never
     hidden there. main.ts applied a system's rows only when the status named another system than the words
     start with, and they start as the Mac's; so the Mac showed Windows' key rebinding ("No game folder yet",
     for ever), True aspect ratio (DES_SCREEN, off on the Mac), the mod menu, G-Sync, Power saving and the 360p /
     480p sizes. The first status is applied always now. "What this computer needs" called Python missing with
     python.org's Python installed (only Homebrew's folder was looked at), and Install refused until Homebrew had
     one too: /usr/local/bin counts, where mac/env.sh finds it. The runner's test of ending a backend that
     ignores cancel is Windows' (win::Job does nothing elsewhere); with a `python` on the PATH it ran on the Mac,
     failed and left its fake backend running: ignored off Windows.
   - **Mod menu on the Mac** (DES_MODMENU=1; it was in the Mac build already, never tried): in the sandbox, US
     disc, from a save copy at the Boletarian Palace, with tools/make_item_catalog.py's list: Select + L3 opens
     the panel and R1 goes through its 5 pages (seen in the game's window; the Metal frame dump reads the game's
     surface and never shows an overlay); through the test hooks, the same code as the rows: 2x Crest of Vinland
     given (save backup made first, inventory count 0 -> 2), a Dregling and a Soldier spawned and Despawn all
     removed both (the 7 other groups: "not near enough", as meant), boss 0 put the player at Phalanx's fog. 0
     asserts. So the Tauri launcher's Mod menu row is offered on the Mac too (data-os "linux macos") and Play
     passes DES_MODMENU there; DES_SCREEN stays Linux only. Not tried: F10 on a keyboard, the rows by hand, the
     Teleport page's saved spots, souls, a long session with spawned enemies.
   - tools/coop/run_coop_test.sh sets PS3RECOMP_JOIN_WAIT_MS=0 unless given, as mac/play.sh. docs/MACOS.md says
     DES_SCREEN does nothing on the Mac.
   - **Checked:** mac/rebuild.sh exit 0; mac/test.sh 44 of 44 (five des_screen tests stay disabled on the Mac);
     tsc, vitest 96 / 96, cargo test 155 / 155 (4 ignored), the Tauri app builds and its Play, Controls,
     Saves, Updates (with Install / rebuild) and Credits pages were looked at in the window; the Python tests of tools/, mac/tests and
     mac/launcher/tests; the normal game and the Randomiser (run 1, items + enemies) each load the Boletarian
     Palace from a copy of a save with 0 asserts; launcher snapshots in Normal, Boss rush and both Randomiser
     kinds.
   - **setup/tests on the Mac** (3 failed): runstate.pid_alive(pid, start) could not tell a reused pid there (no
     /proc), so a stale setup.lock whose pid was reused counted as held: the process's age now comes from
     `ps -o etime=` (_mac_proc_start; None when ps does not say, as before). The two others were the tests:
     the long-path one needs winreg (skipped off Windows), the network-folder check used a backslash path
     (off Windows it is tried with //server/share), and the crash hint's "antivirus" is asserted on Windows only
     (elsewhere the exit code is its low byte). `python -m unittest discover -s setup/tests`: 131 run, 11 skipped,
     OK on macOS. Not run on Windows or Linux after this change.
   - **Not checked:** an install or a rebuild started from the Tauri launcher, its Play button; the Europe, Asia and Japan discs and a fresh install
     from a disc image on this candidate; sound, a long session.

311. **True 4:3 (DES_SCREEN, fix 248) and the Northern Limits 1 arena (fix 258) in the Asia / Japan lifted code, found by code shape (branch gap-regions, 2026-12-17):**
   - `patches/lifted-code-{asia,japan,asia104,japan104}.patch` had neither edit (fix 248's text said so; fix 258 said "US lift only"). Both are in now, as the
     same hunks the US patch has (the hook block, the log line, DES_CAM_FOV / des_cam_aspect at the fov and the aspect divide, the three 0xC4 -> 0x180 arena
     sizes), made by a script that finds each place by its shape in the function (the camera's +0x50 fov load and the divide of the register loaded from +0x54;
     `0xC4 << 16` x 3 in the file-cap heap init) and asserts that the aspect register is not rewritten before its divide. Run on the unpatched US lift it
     reproduces the US patch's hunks line for line. EU: done later, fix 323.
   - **The functions** (US -> Asia / Japan / Asia 1.04 / Japan 1.04). The three camera builders (fmatch.py scores, the Asia ones are not exact: registers
     and TOC offsets differ; the 1.04 ones are exact, only the TOC slot of the data-pool pointer differs):
     culling frustum 0012F100 -> 00134098 / 00133C68 / 0012D1D8 / 0012D160; render matrix from a camera 0012FAB8 -> 00134AD8 / 001346A8 / 0012DB90 / 0012DB18;
     render matrix from arguments 00CD3CE0 -> 00CF9B20 / 00CF60F8 / 00CD51A8 / 00CD5130 (NOT 003EE620 / 003EDFA0: that one is the camera-object twin of
     the US func_003DFF40, which the US patch leaves alone). The arena function: 13 functions in each lift have the same body (the heap inits of the
     file-cap pools, in a different ORDER in Asia / Japan); the size constant picks it: 0003B3B8 -> **00036258** / 00036478 / 00038F78 / 00038F00. (fmatch.py
     says 00038658 for Asia: that is the 0x260000 pool, the wrong one.)
   - **Asia (BCAS-20071, own disc, Windows, built by setup/run.py install in a scratch kit):** boot to PRESS START BUTTON, new profile, opening, tutorial
     with HUD; `DES_SCREEN=4:3 DES_ASPECT_LOG=1`: "[screen] DES_SCREEN: a 4:3 picture", F100 (fov 0.75049, aspect 16/9 -> used 1.33333) and CD3CE0 (main view
     far 3000, 16/9 -> 1.33333) callers logged, the dumped guest buffer shows the character wider than at 16:9 (the presenter squeezes it back); the
     16:9 run has no aspect change. `DES_WARP_AT=130:7,0,999 DES_GOD=1` from the tutorial: with the arena hunk the log opens map/m07/m07_0000.tpf.dcx and the
     game shows "Northern Limit 1" with the character; with the old patch (same build, only that chunk rebuilt) the log never opens the file and the
     frames stay on NOW LOADING (Maiden in Black) for 200 s.
   - **Asia 1.04** (the disc plus the update's files laid over it by hand from an already extracted copy of the package, its EBOOT.elf = the 1.04 one, `game/.update`
     written; a real SETUP with the downloaded .pkg was not run): same checks, same numbers as the US (fov 0.75049, 16/9 -> 1.33333, F100 and CD3CE0 callers
     logged), tutorial, and `DES_WARP_AT` -> "Northern Limit 1" with the HUD. No A/B with the old 1.04 patch.
   - **Japan 1.00 (BCJS-30022): no Japan disc key on the machine, so no Japan data.** The Japan EBOOT (+ its PARAM.SFO, so the setup picks the Japan patch) was
     built over the ASIA disc's data files: it boots (Japanese menus), profile, tutorial; `DES_SCREEN=4:3` hooks fire as above; the same warp gives
     "Northern Limit 1" (the HUD says 北限1). That shows the Japan lift's hunks, not the Japan disc.
   - **Japan 1.04: not run.** The patch applies to the unpatched Japan 1.04 lift, the three touched chunk files compile (clang-cl -fsyntax-only), and its camera
     functions are the same text as the Asia 1.04 ones (exact fmatch both ways).
   - **EU: not touched here (done in fix 323).** `lifted-code-eu.patch` is made by tools/port_patch_eu.py from an EU lift and an address map; neither the EU disc nor its EBOOT is on the
     machine that did this, so the EU functions could not be looked at. The same script (tools/port_screen_arena.py) takes the four EU function addresses;
     find them as above (the arena: the one of 13 look-alike heap inits with 0xC4), or regenerate the EU patch with port_patch_eu.py now that lifted-code.patch has
     both hunks (`--check` already says the EU patch is out of date).
   - **What the grey picture is:** the first frames of Northern Limit 1 in all three runs are a flat fog / white ground and the character; the area's geometry is not
     visible. I did not run the same warp on the US build to compare, so whether that is how the area looks from that spawn or a rendering gap in the area is open
     (Asia 1.00 with the old patch never gets that far at all).
   - **How (tools/port_screen_arena.py):** `port_screen_arena.py <lift dir> <arena fn> <F100 fn> <FAB8 fn> <CD3CE0 fn> [label]`, then tools/mkpatch_lift.py of
     the unpatched lift and the edited copy (the header line of the old patch kept). Round trip checked: mkpatch of an unpatched lift against the old patch applied
     reproduces the old file byte for byte; each new patch re-applies to a fresh lift to the same tree; the Asia, Asia 1.04 and Japan patches were then applied by
     the real setup (setup/run.py install) and built.
150. **Branch dispq-batch, opt-in: the SPU dispatcher takes the rest of a fetched queue line without re-reserving
     (DES_DISPQ_BATCH=1); 1-1 walk 24.7 -> 29.2 real pictures a second with frame skip off (2026-11-12, GTX 1070
     Max-Q laptop, i7-8750H):**
    - Correction to fix 145: with frame skip off the frame is HighGraphics' own work (\~26-30 ms) plus its 0x9023
      poll (11-16 ms), and the poll is dispatcher time (the dispatcher is busy without a break until the reply; two
      new skip-off timelines). The "\~34 ms of HighGraphics CPU" there included the poll spin. The cond_wait at
      0xB5D65C is a PPU chain (ChrInsManThread \~7, main \~7, Havok PPU \~3 ms), not the SPU anim tasks.
    - Per command the native loop (fix 112) still did a GETLLAR of the control line 0x01B51080 (LS 0x13480), the
      compare, fix 111's no-op PUTLLC and a 128-byte GET of the entry line. HighGraphics writes an entry, syncs, then
      moves the producer, and a slot below the producer stays as written until the cursor passes it, so every entry
      in the fetched line below the producer that GETLLAR saw is already in hand.
    - Change (lifted-code.patch, spu_0001_at_0176C200 des_dispq_native, branch only): after a full pass the loop
      keeps that line; while the cursor is inside it, at or past the first entry taken and below the producer seen,
      and LS 0x13480 / r82 / r85 are untouched, the next pass skips the GETLLAR, the PUTLLC and the GET (atomic stat
      4 / 0 as they would leave it, the kept line copied to LS as the GET would) and runs everything else as before
      -- the 3C90 bookkeeping, the per-command cursor PUT, the handlers. Any hand-off (another command than 7 / 8,
      the burst limit, 3C90's rare branches, an empty queue) ends it; its state is des_dispq_native's locals.
      DES_DISPQ_BATCH=1 on, 2 = skip only the GETLLAR / PUTLLC, 3 = verify (run everything, compare each entry the
      batch would have taken with the fetched one), unset / 0 = the old loop exactly. DES_DISPQ_BATCH_STATS=1.
    - Verify mode at 1-1 (two runs, 205 s, the second with the window opened after empty-queue wakes too): 104 M and
      95 M entries compared, 0 mismatches; 70.7% of passes take the batch.
    - A/B (same exe, frame skip off, PS3_FTRACE runs, 4 pairs in alternating order, walk window): on 29.4 / 29.7 /
      28.3 / 29.3 vs off 25.4 / 27.1 / 21.9 / 24.5 real pictures a second, game time 0.94-0.96 vs 0.73-0.90, 95th
      percentile gap 43-46 vs 47-56 ms; 0x9023 poll 7.3-8.5 vs 11.3-16.1 ms a frame (21-23% vs 28-33% of it).
      HighGraphics' own time a frame also falls a little (fewer reservations on the line it stores to, fix 90). An
      earlier 3 + 3 untraced batch was inside the noise (24.8 vs 24.1); the poll share is the steadier measure here.
    - Review (3 lenses + refuters): protocol none; fixed: verify mode missed the post-wake window, mode 0 bumped a
      counter. Refuted: halting a shut-down taskset later (Join waits for the task; the window existed before). A
      guard on g_spu_tasksets_down was tried and removed: that count stays non-zero in play, so it disabled the
      batch. Noted: in mode 1 the cursor PUTs run back to back, so keep SPU_DMA_REPEAT_LIMIT above 7 (default 256).
    - Tour (god mode, warps every 70 s: Boletaria 2,0,999 > Shrine 3,1,999 > Latria 4,0,998 (4-1 then 4-2) > Valley
      5,0,999 > Stonefang 6,0,999 > the Nexus 1,0,999; a 10 s camera pan and a 10 s walk at each stop; 570 s runs):
      verify mode with frame skip on 187 M entries compared, 0 mismatches, 70% batched; mode 1 with frame skip off
      and on, and mode 0 both ways: every map reached, no HALT / [dispq] lines, screenshots at each stop render
      normally. Per-stop fps is not comparable across runs (arrival views differ, e.g. 361 vs 910 draws at 1-1);
      the 1-1 pairs above are the measurement.
    - Measured on main c18e241 (fix 145); rebased onto 08867e3 (fixes 146-149, 201) without a new build -- lifted-code.patch
      did not change there, selftest_patches ok.
    - Not yet: other PCs (the 3070 / desktop at Latria 4-2, the uncapped benchmark); then it can be offered as a setting.

151. **Native Linux (Vulkan): real ZPASS occlusion counts, a clean quit on the window's X, the controller from Steam
     (2026-11-14, Steam Deck):**
    - User: "the lens flare is way too bright again". The Vulkan backend had no occlusion path, so every ZPASS report
      was the walker's 0xFFFF: fixes 38 / 132's bug on Vulkan. rsx_vulkan_backend.c vk_occ_*, after Metal's
      eng_occ_*: one VkQueryPool of 1024 occlusion queries per submission slot (precise when the device has
      occlusionQueryPrecise; RADV does), begun / ended around each draw made while 0x17CC is on, reset in vk_begin
      (outside any render pass; re-reset when a recorded reset never got submitted), read in vk_slot_completed after
      the slot's fence, a report stored with gcm_report_store_value once all its draws are read. Same switches as
      Metal: RSX_ENGINE_OCCLUSION=0 = old 0xFFFF, RSX_ENGINE_OCC_DBG=1 / 3.
    - The engine's method observer used to force word-by-word dispatch (losing fix 117's run path, a cost in the
      CPU-bound 1-1). rsx_draw_engine.c now splits a run only at the four methods an observer needs (0x01A8, 0x17C8,
      0x17CC, 0x1800, found arithmetically) and calls the observer only for them, in stream order; Metal gets the
      run path back too (not compiled here: no macOS toolchain).
    - Checked: Nexus (test save, DES_WARP_AT=125:1,0,999): every report 0 samples (probe behind the ceiling, as on
      D3D12 / Metal), no flare through it. 1-1 60 fps mode, same exe, 2 pairs: occlusion off 46.5 / 46.6, on 46.4 /
      46.9 fps. Review: 3 lenses + refuters; one minor (error path) fixed.
    - Closing the window: SDL's quit event stopped the pump and the presents (rsx_ok = 0) and the game ran on behind
      a dead window until KDE offered to kill it. boot_main.cpp now calls ps3_host_quit("window closed") (the
      console's Quit Game: REQUEST_EXITGAME, a save in flight finishes, exit 0) and keeps pumping and presenting.
    - The controller from Steam: through `distrobox enter` (podman exec) the game ran under conmon, outside Steam's
      process tree, so Steam took its (native Wayland) window for a desktop one and gave the Deck's controls its
      desktop layout. play.sh now enters the running container with nsenter -U -m (the game stays play.sh's child;
      DES_NSENTER=0 = distrobox enter), and under Steam (SteamGameId / SteamAppId set) opens an X11 window. A Steam
      PULSE_SERVER pointing into its runtime container is dropped when the socket is not there (with it SDL had no
      sound device at all).
    - Sound "desynced" (sound effects late): not reproduced. The mix runs at 187.5 blocks/s with the SDL queue at
      \~21 ms, no underruns; SDL's pulseaudio driver (PipeWire's pulse server), 256-frame device buffer, PipeWire
      quantum 256. Press -> sound (title Start / in-game Start / Circle, 60 fps mode, AUDIO_WAV + PAD_SCRIPT, now
      also on Linux on the monotonic clock: native-tools press_sound.py / env.py): native 180-240 ms, the Windows
      build under Proton on the same Deck and save 240-280 ms. cellAudio logs its SDL driver and device buffer.

152. **synth2 a third of its old cost: sound effects late, then missing, in busy scenes on the Steam Deck**
    - The user's tutorial session (play.sh now logs the voice thread's CPU every 5 s, AUDIO_RATE; game speed,
      DES_STEP_STATS; SPU event-queue backlog, EVT_BACKLOG): synth2 at 90-96% of a Zen 2 core for minutes while
      the mix itself ran at 187.5 blocks/s with no underruns. Once the rest of the game got faster, the voices it
      could not fit were dropped rather than late. A 32-entry event queue caps the backlog at ~170 ms.
    - perf on synth2 (walking + attacking): the resampler 1090 36% (fix 143's fast loop most of it), the
      voice-to-bus mixer loop 63C8 (inlined into 62E8) 21%, the gain ramp 2C20 (inlined into 2BE0) 18% plus
      spu__x8_fa_fix / fm_fix 18% (its lanes 1-3 hold exponent-255 neighbours, so every pass took the fix tier).
    - Three exact native fast paths in the lifted file (PORT PATCH blocks; each runs all passes but the last,
      which the lifted loop runs so every register leaves as before; anything uncertain falls back):
      SYNTH2_RESAMPLE (a native resampler loop under fix 143's), SYNTH2_RAMP (lane 0 pass by pass with the
      exact helpers, then the settled gain a quadword at a time; lanes 1-3 solved per lane, settled or drifting
      one word per pass, vector fallback), SYNTH2_MIX (the pan mix with round-toward-zero FMAs, x86-64 AVX2+FMA
      only). =0 disables each; _CHECK=1 replays a sample of calls with the lifted code on a copy and compares LS
      and all 128 registers. Check run in Boletaria, walking and fighting: 0 mismatches over 33 M resampler,
      528 M ramp and 87 M mixer passes.
    - Same scene, Deck, 60 fps mode: synth2 85-96% -> 26-32% of a core, fps ~42 -> ~44.

153. **Native Linux: shaders kept between runs, SPURS task threads reused (stalls loading areas / breaking things)**
    - User (Deck): the game struggles loading new areas and assets, and when a barrel or box breaks into debris.
      boot_main.cpp's HITCH_MS=N logs every present more than N ms after the last, with the monotonic time
      (play.sh: 100); native-tools hitch_prof.py lines the hitches up with `perf record -k CLOCK_MONOTONIC -p`.
    - Boletaria (testsave, load + walk + fight, 60 fps mode), perf: in stalls of 100 ms and more the render thread
      was \~83% busy in glslang + SPIRV-Tools (the HLSL -> SPIR-V translation of a first-seen guest program),
      RADV itself \~1% (Mesa's disk cache has the pipelines). rsx_shader_spirv.cpp has a disk cache, but only with
      PS3RECOMP_SPIRV_CACHE set, and nothing on Linux set it: every run translated every shader again.
      play.sh now sets it (XDG cache dir, demons-souls-recomp/spirv; 253 files, 12 MB for this scene).
      Same scene, cache empty -> warm: in game 58 -> 27 hitches of 50 ms+, 7.5 -> 2.7 s stalled, worst 705 ->
      205 ms; the area load's worst 2965 -> 198 ms; game time 0.960 -> 0.983. A shader seen for the first time
      still stalls once.
    - Fix 126's task-thread pool was Windows-only: on Linux every short SPURS task (Havok, Edge zlib, the HighGraphics
      and ChrInsMan tasks; perf saw \~90,000 distinct short threads in 270 s) got a new pthread with a 256 MB stack
      (more than glibc's stack cache holds: a map and unmap per task). Ported (spu_workload.c, POSIX): a per-worker
      condvar, one lock for list + job + timeout so a take racing a timeout cannot lose a job, CLOCK_MONOTONIC
      waits, the same thread-local reset (POSIX audit: nothing POSIX-only needs it), and instead of Windows' exit
      on a deep stack, madvise(DONTNEED) of the stack more than 16 MB below the top after each task. Threads are
      named "spu job". SPU_TASK_POOL=0 = a thread per task. Stress test (4 dispatchers, timeouts provoked):
      200,000 jobs each run once, TSan clean. Same scene, SPU_TASK_POOL=0 / 1: 43.6 -> 45.2 fps; the hitches are
      unchanged (57 / 60) -- thread creation was a cost, not the stall.

154. **Guest shaders translated \~5x faster: no SPIR-V legalization (first sight of an area / effect)**
    - After fix 153 a shader seen for the first time still cost its translation on the render thread. Offline, on
      the 253 real shaders of the Boletaria scene (the SPIR-V cache files hold the HLSL): 7.1 s in all, median
      28 ms, max 78 ms; 83-85% of it SPIRV-Tools, running glslang's HLSL legalization pass list (the same 32 passes
      RegisterLegalizationPasses gives -- reproduced bit for bit).
    - Legalization exists for opaque objects (textures, samplers) in locals or function parameters; the
      decompilers keep every texture and sampler global. libs/video/rsx_shader_spirv.cpp translate() now sets
      SpvOptions.disableOptimizer (RSX_SPIRV_FAST=0 = legalized, word for word as before; the mode is in the
      cache header's format word, so the two never mix). 253 shaders: 1.35 s, median 4.7 ms. spirv-val (vulkan1.0)
      passes all 253; RADV's final ISA (VK_KHR_pipeline_executable_properties) is byte-identical for 252, the last
      the same math scheduled differently (+2 SALU); RADV pipeline creation \~1-2 ms more each.
    - In game, same build, SPIR-V cache empty, Mesa cache warm, load + walk + fight: legalized 63 hitches of 50 ms+,
      8.4 s stalled, worst 704 ms, 12 of 200 ms+, area load worst 3011 ms -> fast 44, 3.8 s, worst 197 ms, none of
      200 ms+, area load worst 625 ms; game time 0.955 -> 0.980. Screenshots after the load: the same picture.
      The first run after the update recompiles Mesa's pipelines once (new SPIR-V): that run was 9.8 s stalled.

155. **Vulkan: first-seen shaders translated off the render thread -- fix 128's pop-in, as a launcher toggle**
    - The user (doesn't mind pop-in, others do) asked for fix 128 on Linux as an option. launcher.py: "Compile new
      shaders in the background (brief pop-in instead of a stutter)", default on -> play.sh DES_ASYNC_SHADERS ->
      RSX_VK_ASYNC_SHADERS (0 = exactly the synchronous path). play.sh now forwards RSX_* into the container.
    - rsx_shader_spirv.cpp: the map lock is held only for lookups / inserts; glslang runs under its own lock
      (serialized), so a cache hit never waits behind a translation; rsx_hlsl_to_spirv_cached (memory or valid
      disk entry, never translates) and rsx_hlsl_to_spirv_prewarm (glslang's builtin tables at init).
    - rsx_vulkan_backend.c: vk_eng_pipeline_create builds at once when both shaders are cached (a warm session
      never pops in); otherwise the slot is queued to 2 workers (RSX_VK_SHADER_WORKERS) that translate and make
      the shader modules. Engine hook pipeline_ready (optional vtable member; NULL elsewhere): draw, skip, or
      failed (forgotten like a failed synchronous build). Per-frame wait budget RSX_VK_SHADER_WAIT_US (3000).
      Never skipped (a queued job is built on the render thread, a started one waited for): display buffers,
      full-screen passes (no depth test, <= 6 vertices), passes that write no colour (shadow maps, stencil),
      draws into a target no draw rendered last frame (stricter than D3D12's rule), and draws inside a ZPASS
      occlusion count (fix 151). "[vk-async]" every 5 s: queued / ready / skipped / waited / sync / forced.
    - Review (3 lenses + verify): 9 findings, all refuted; the stencil-only pass was made never-skip anyway.
      Harness tests (scratch): 6 threads x 48 shaders, no duplicate translations, outputs word for word; job
      lifecycle with random releases / shutdown, TSan + ASan clean.
    - Boletaria, SPIR-V cache empty, Mesa warm, load + walk + fight: off 44 hitches of 50 ms+, 3.9 s stalled; on 23,
      2.3 s (the warm-cache level), 0 failed builds, up to \~290 skipped draws per 5 s while new things appear.
      Screenshot after the load: the same picture.

156. **Vulkan: the pipelines a session built are rebuilt at launch after an update (RSX_VK_PIPELINE_WARM)**
    - After our update (the translator / backend build changes) or a SteamOS GPU-driver update, every cache misses
      and the next session recompiled everything in game. Modern games rebuild their known pipelines at launch.
    - rsx_vulkan_backend.c: each engine pipeline variant built is appended (one O_APPEND write, deduped, 32768 max)
      to <PS3RECOMP_SPIRV_CACHE>/pipelines.bin: 47-word records (both shaders' cache keys -- the cache file holds the
      HLSL, so a stale entry can be re-translated -- topology, slots, stride, targets, the render state; check word;
      torn / foreign records skipped and compacted). The variant builder is factored out (vk_eng_build_pipeline)
      so a thread with its own identical render passes / layouts / modules makes a create info RADV's cache maps to
      the same entry (device test: 7.1 ms cold -> 0.7 ms from another process).
    - A stamp per Mesa cache (pipelines.<hash>.stamp: record version, translator build + glslang + mode, backend
      build + depth format + features + MRT mode, driver version, GPU, pipelineCacheUUID, which Mesa cache) decides:
      changed -> one nice-19 thread rebuilds the list (yielding to fix 155's in-game jobs), then writes the stamp;
      same -> it times ~8 listed builds and re-walks only if Mesa's cache lost them. Quit joins the thread (atexit
      too: the game exits with exit()). RSX_VK_PIPELINE_WARM=0 = neither recorded nor rebuilt; =force = always.
    - Review (2 lenses + verify): backend-only updates did not change the stamp, the stamp ignored which Mesa cache,
      exit() during a walk -- fixed. Harness tests: record round trip / bit flips / torn tails / 4 writers, stale-
      file re-translation, exit ordering; ASan / UBSan / TSan clean.
    - Boletaria, simulated driver update (an empty MESA_SHADER_CACHE_DIR), load + walk + fight: off 52 hitches of
      50 ms+, 8.6 s stalled, worst 646 ms, area load worst 1939 ms; on: 487 pipelines rebuilt during boot in
      10.0 s, 0 failed -> 22 hitches, 2.0 s, worst 197 ms, area load worst 198 ms (the warm-cache level).

157. **Native Linux: the boss rush timer (ps3_overlay_image / ps3_overlay_set on Vulkan)**
    - Both were no-op stubs on Linux (rsx_live_draw.c; only D3D12 and Metal drew them), so boss rush ran without its
      timer. rsx_vulkan_backend.c now defines both (rsx_live_draw.c keeps the stubs only for builds without
      PS3RECOMP_RSX_VULKAN): any thread copies its picture / text lines under a lock and bumps a generation; the
      render side uploads a changed picture through a 3-buffer staging ring (a buffer is reused only once the
      submission that read it is done) and draws it with premultiplied blending in a render pass on the swapchain
      image (load, final PRESENT_SRC) in both present paths (vk_eng_present_direct, play.sh's, and
      vk_present_window). The text overlay is D3D12's 5x7 font and layout, rasterized on the CPU when it changes.
      The swapchain gets COLOR_ATTACHMENT usage. No overlay set: one atomic load per present.
    - Placement in game-picture coordinates through the present's stretch (no letterbox on Linux), so on the Deck's
      1280x800 the timer sits where it would on a 16:9 screen, stretched like the game's own text.
    - Offscreen test of the real code on the Deck (RADV): rectangle, blending, no re-upload of an unchanged picture,
      postponed upload of a busy buffer, text vs a CPU reference of D3D12's (0 mismatches), resize / shutdown.
    - In game (play.sh, fullscreen 1280x800, DES_BOSS_RUSH=1 DES_BR_SOULS=2, the test save in a scratch boss rush
      folder): with timer_font.bin the game-font timer "0:00.0 / Souls x2" at the bottom centre; without it the
      text overlay at the top. make_boss_rush.py ran on Linux (2.4 s) and wrote bossrush/timer_font.bin.
158. **The European disc (BLES-00932) builds and plays (2026-11-19, RTX 3070 PC, Linux via Proton):**
    - Request: support the user's own EU disc as well as the USA one. Its EBOOT is the same build with regional
      edits: 99.6% of the 73,295 functions are identical with b/bl offsets masked, at shifted addresses (TOC
      +0x230, .bss +0x280, the SPURS job images byte for byte 0x2100 further into the file).
    - setup/region.py: everything that differs per release (title id, EBOOT hashes, SPURS jobs, lift arguments,
      Redump page, lifted patch). The release is read from PARAM.SFO (the image before extraction, the game
      folder after), failing that the EBOOT hash; a US setup sees exactly the old values, so nothing rebuilds.
      tools/iso_extract.py reads the plain-region table length from sector 0 (EU 17856 sectors, US 17632),
      capped at 32768 so a decrypted ISO is never read whole. The native Linux / macOS steps (mac/setup_steps.py)
      take the release from the image the same way.
    - patches/lifted-code-eu.patch is derived, not edited: tools/us2eu_map.py maps every US address to its EU one
      from both EBOOTs, tools/port_patch_eu.py carries each lifted-code.patch hunk over (anchored on the enclosing
      function, SPU folders renamed, addresses through the map) and writes only a clean run: 214 hunks (main of
      2026-11-19), 211 ported, 3 frame skip, 0 warnings. The frame-skip fix (72) is built into the porter, as EU func_000CC920 is rewritten with
      four limits (0x6D twice, 0x69 twice). The header names the US patch's sha256;
      `port_patch_eu.py --check` says when it is stale. stubs.cpp accepts the three EU TOC values.
    - Language: the EU EBOOT reads User.Language (sysutil 0x111), which the runtime takes from PS3_LANG
      (fr, es, de, it; else English) -- the game's own translations.
    - Checked in a sandbox (own saves): full setup from the dump, logo, title, new character, opening cinematic
      and tutorial at 30 fps; a save at ~59 fps with the 60 fps step fix active; PS3_LANG=fr official French;
      0 TOC errors / exceptions. Again after rebasing on main of 2026-11-19 (save, 59 fps, French). Agent reviews: 202 of 208 hunks identical to the US ones with addresses
      normalised, the rest the frame-skip rewrite. Not checked: boss rush, the remaster mod, Windows itself,
      the native Linux (Vulkan) and Android builds, macOS, one folder switched between releases; cellLicenseArea still answers A (EU is E); the
      DS_PPU_O2_UNITS chunk list is from US profiling.

159. **cellSpursJoinTaskset gives up after 3 s again on Windows / Linux (2026-11-19, RTX 3070 PC, Linux via Proton):**
    - Fix 305 (PR 53) made spu_taskset_join wait without a limit, so a joined taskset never hands its memory back
      while a job still writes to it. But shutdown only reaches a task at a lock-line atomic, WAIT_SIGNAL or a
      yield / poll; a task blocked anywhere else keeps the live count above 0, and the PPU thread would then sit
      in the join for good -- a hang instead of the old 3 s stall. Logs from this PC (main, 2026-11-11) show the
      old limit firing ten times in a row on one taskset during save writes, so the case is not theoretical.
    - spu_taskset_join: back to the 3 s limit by default, returning how many jobs are still alive;
      cellSpursJoinTaskset logs "N task(s) still running at the join limit (PS3RECOMP_JOIN_WAIT_MS)" when it
      fires. PS3RECOMP_JOIN_WAIT_MS sets the limit in ms, 0 waits without one. mac/play.sh sets 0, so the Mac keeps
      fix 305's tested behaviour. Fix 305's wakeups and "still waiting" warnings are unchanged.
    - Checked (sandbox, US disc, boot -> profile -> tutorial -> inventory / system / options menus): default
      limit, 164 joins, all completed, same screens as fix 305; PS3RECOMP_JOIN_WAIT_MS=1, the limit fires once
      with the new log line and the game carries on. Not checked: native Windows, the Mac (play.sh change only).

160. **Arabic translation of the USA release, built from the player's own files (2026-11-20, RTX 3070 PC, Linux via Proton):**
    - Request: an Arabic translation, asked for by a community member; two native speakers reviewed it (word choices,
      a meaning-first classical register to match FromSoftware's archaic English, numbers written as words, the
      copyright line). translations/arabic/install_arabic.py builds everything from game/ and installs it over the
      NA_ENGLISH files, with the originals kept in game/arabic_backup (--uninstall). The repo holds only our Arabic
      (ar_text.json: 3,480 menu + 6,470 item strings), tools, OFL fonts and the logo picture.
    - Text engine (static study of the EBOOT): one glyph per code point, drawn left to right, no shaping, no bidi, no
      kerning; auto-wrap breaks at any character. So every string is stored pre-shaped (presentation forms U+FE80-FEFC,
      lam-alef) and in visual order per line, and long FMGs are re-wrapped in logical order to the widest English
      line of the same FMG, measured with the game's own advances. '#' is an escape, '<?tag?>' tags stay as units.
    - Fonts: 129 Arabic forms drawn from Noto Sans Arabic into dsfont24 / talkfont24, in the empty bottom of the page
      and in cells of characters the US text never uses. Joining forms reach the cell edge and overlap by 1 px.
      Dots get at least 2 px of gap, because menus draw text at about 0.75x and Noto's 1-px gaps merged. 0-9 are
      redrawn as Arabic-Indic digits in their own cells, so numbers drawn by code (stats, souls, timers) change too.
    - Layout: MENU/menu.drb Text shapes are right-aligned (SHPR+0x16 bit 0), except FMG 76 labels, whose values are
      placed elsewhere. The options "HUD" label is a literal ("HUD表示"; the font has no 表示): its shape now reads
      FMG 70 id 6104, a string we add. Appending to the STR section made the game stall at boot, so the file never
      grows.
    - Title: the logo is MENU/menu.tpf "Title" (BC1 1024x1024). Sprite A shows texture 0,0-1024,720 at screen
      0-1024; sprite B shows texture 0,729-720,985 turned a quarter turn at screen 1024-1280. The game's own
      animation keeps working. The logo picture is by community member MrSuS60 (made with Gemini). MOVIE/ds_title.pam (the logo forming out of smoke: MPEG-2 1280x720 29.97, 300
      frames, GOP 18, LPCM) is redrawn from the Arabic logo:
      - the original's smoke is the English logo's own shape, so it cannot just be swapped;
      - the frames are encoded with ffmpeg and poured into the original's video PES packets in place;
      - the video packets left over become 0xBE padding, and the header and audio are unchanged;
      - the movie player reads the packs in order and does not use the PAMF entry-point map.
    - Checked (sandbox, US disc, Proton):
      - title, profiles, tutorial intro subtitles, inventory (short and long descriptions), stats, system menu and
        options, all in Arabic, right-aligned, with Arabic digits;
      - install output byte-identical to the tested files, and --uninstall restores the game exactly;
      - title movie: the recomp's own demuxer (sail_mpegps.c built natively) gives 300 pictures with no errors, the
        audio is byte-identical, and the sequence parameters match the original.
    - Not checked: Windows; the title movie in game (Proton has no Media Foundation MPEG-2 decoder, so no movie
      plays there); NPC talk boxes and blood messages on screen. Still English: pictures with text (NOW LOADING,
      YOU DIED, area titles), the HUD's L / R hand labels (drawn by code), and the help line's alignment (placed by
      code).
    - Later the same day: the HUD's L / R hand labels are 19x19 sprites in menu.tpf "Menu08" ((79,404) and
      (102,404)), now drawn as يس / يم (make_ar_hud.py; reviewer Dr Cage). The HUD's item and magic names
      (menu.drb Text shapes 1983 / 1984: boxes that start at their slot and run 280 px right) stay left-aligned;
      right-aligned, the name ended up far from its slot.
    - The centre-screen banners (YOU DIED, YOU REVIVED, THE DEMON WAS DESTROYED, YOU REGAINED LOST SOUL, TARGET WAS
      DESTROYED, BLACK PHANTOM WAS DESTROYED) are pictures: menu.tpf "Menu14"-"Menu18", 1024x128 BC1, one flat colour
      on black. menu.drb shows Menu15 as two sprites, uv (0,0)-(440,128) YOU DIED and (440,0)-(1024,128) YOU
      REVIVED; the others whole. make_ar_banners.py draws the reviewers' wording (Zack) in Noto Naskh Arabic in each
      banner's colour, centred on the English and on its baseline, one size for all (the alef as tall as the
      capitals), narrowed when too wide. "Tutorial" (area name, menu 200800) is now المرحلة التعليمية. Checked:
      installed through translations.py on a sandbox copy, the banners decoded from the installed menu.tpf, the
      area name on the HUD in a Proton run, `apply en` restoring the textures; every banner drawn by the game
      (Proton sandbox, a test-only hook calling the SetTextEffect function, lua binding 0x43E4E0 -> 0x722170, with
      types 1-7: 1 demon destroyed, 2 you died, 3 revived, 4 lost soul, 5 target destroyed, 6 phantom died (the YOU
      DIED picture), 7 black phantom destroyed; the hook was not kept).

161. **The mouse cursor hides during play when it is not moving (2026-11-20, RTX 3070 PC, Linux via Proton):**
    - Request (a player): hide the mouse during normal gameplay. The cursor was already hidden while the mouse is
      captured for the camera (fix 78), but playing on a pad, or before the first click, the arrow sat over the
      picture.
    - rsx_null_backend.c (the game's window): a 250 ms window timer hides the cursor over the game after
      DES_CURSOR_IDLE_MS (default 2000; 0 = never) without moving, while the mouse is not captured, no game menu is
      open (cellPad.c ps3_host_menu_open: the menu-mouse gate of fix 89) and the game window is in front. Any real
      mouse movement shows it again (WM_MOUSEMOVE with a new position), and so does a menu opening, since menus use
      the pointer (fix 93). WM_SETCURSOR keeps it hidden while idle, as it already did while captured.
    - Checked (sandbox, US disc, Proton): build, then boot -> profile -> tutorial -> inventory / system / options
      menus, same screens as before. Not checked: the cursor itself (the sandbox has no real mouse or screen to look
      at), native Windows, and the native Linux / macOS builds (their own SDL / Cocoa windows, unchanged).

162. **A Language setting in the launchers, for the European disc's languages and custom translations (2026-11-20, RTX 3070 PC, Linux):**
    - translations/translations.py is the one place that knows the languages: `list --game <folder>` gives JSON
      (the disc, the translation installed, and the choices: English; on the European disc French, German, Spanish
      and Italian, which only set PS3_LANG; every translations/<name>/ with a translation.json for this disc), and
      `apply <id> --game <folder>` installs or removes translation files so the folder matches (one translation at a
      time; the originals come back on removal). A new translation is a folder with translation.json and an
      installer taking --game / --uninstall.
    - Windows launcher (launcher.cpp) and native Linux launcher (linux/native/launcher.py): a Language dropdown
      (saved as language=<id>), filled from `list` in the background for the game folder Play uses (boss rush:
      game). On Play, and with --play, `apply` runs first when the choice needs files installed or removed, with its
      progress in the status line and Play disabled; the game starts only if it succeeds. The choice's env
      (PS3_LANG) is added before Extra settings, which still win. Without Python or the script the list is English
      only and play is never blocked.
    - Checked: translations.py on sandbox copies (list on the US and European folders; apply ar, then apply en
      restoring the game byte for byte; Arabic refused on the European disc); the Windows launcher compiled with
      clang-cl + xwin (/W4, no new warnings) and its JSON parser tested on the real output; the Linux launcher's
      helpers tested headless. Not checked: either window opened (no Windows or display here), a real install from
      a launcher, the macOS launcher (not changed; it can call the same script).

163. **Xbox controller button icons on Windows (2026-11-20, RTX 3070 PC, Linux, user request):**
    - tools/kbm_icons.py --xbox (and with no folder arguments, as build.py and the launcher call it, both sets)
      draws the same three atlases fix 91 does (DSFont24_1000, Menu00, Menu08) as the Xbox pad: Y X B A in their
      colours on round buttons for triangle / square / circle / cross, LB RB LT RT for L1 R1 L2 R2, LS / RS for
      L3 / R3, View / Menu for SELECT / START; the d-pad and stick pictures stay the game's. Into
      textures\xbox\<KEY>_xbox_<name>.png with their own version.txt (XBOX_VERSION); no keys.txt, they do not
      depend on the bindings. setup/build.py makes them after a build; the launcher's --if-stale run before Play
      makes them when missing.
    - rsx_tex_pack.c scans <dir>\xbox after kbm\ under its own salt; texpack_icon_set() says which set to draw:
      keyboard / mouse while it is what was used last (fix 91 unchanged), else Xbox when there are Xbox files, the
      pad is what was used last (also with LD_TEX_KBM=0: a keyboard player keeps the PS3 art) and
      the pad is an Xbox-style pad, else the game's own. rsx_live_draw.c keeps both replacement indices per
      cached texture (kbm_idx, xbox_idx) and switches the bound texture when the wanted set changes.
    - ps3_host_pad_is_xbox (cellPad.c, XInput builds): every XInput pad has the Xbox layout, but DS4Windows and
      Steam Input show a DualShock as one, so while a Sony game controller (HID vendor 054C, usage game pad /
      joystick) is on the raw input device list the PS3 icons stay. Checked every 2 s; logs "[pad] ... button
      icons" when it changes. Native Linux / macOS (SDL) builds: no Xbox icons yet (stubs).
    - LD_TEX_PAD=ps3 never shows them, LD_TEX_PAD=xbox always for the pad; LD_TEX_XBOX_DIR=<folder> instead of
      textures\xbox.
    - With the Arabic translation installed Menu08 has another KEY (the HUD's L / R are redrawn), so its Xbox
      (and keyboard) atlas does not apply there; the other two do.
    - Checked: ps3recomp-local.patch regenerated and applied to a clean ps3recomp checkout (files identical);
      Windows build (clang-cl + xwin); sandbox runs under Proton with LD_TEX_PAD=xbox and a scripted
      pad on the USA disc: all three atlases load, the help line shows A / B / X, the menu tabs LT / RT, the HUD
      slots LB / RB / X. One of four runs stalled at boot (frame 390; the next run of the same build was fine).
      Not checked: a real Xbox pad or DualShock on Windows (the Sony detection has never run on a real PC).

164. **Easy mode: attacks that hit the player take half the HP (F7 / DES_EASY=1; 2026-11-21, US and EU discs):**
    - Found in the lifted US code (BLUS-30443, the tested EBOOT): HP is chr+0x3C4, max +0x3C8 (fix 44).
      func_0026FAA8 = SetHp(chr, hp): clamps to 0..max; HP 0 with the dead-mode bit 0x10 of chr+0x310 set
      (SetDeadMode, god mode) stays 1. func_0026FB20 = AddHp(chr, delta): the same clamp; a negative delta does
      nothing while bit 0x4 of chr+0x310 is set or the character's vtable+0x1E0 check says so. Its callers are the
      script / event command interpreter (func_00302008), not combat.
    - func_00280DC8(chr r3, attacker r4, damage r5, .., r7 byte) applies a hit: HP damage is the int at
      damage+0x14C (0x00280E64 lwz r0,0x14C(r28); r31 = -damage, HP + r31 clamped 0..max, the 0x10 rule). The
      same function does the stamina damage (floor -50), adds the damage to the flinch counter chr+0x2F4 and
      compares it with max HP for the big-hit reaction, each reading +0x14C again. One caller (func_0028B1D8).
      Fire attacks come through here too.
    - PORT PATCH (lifted-code.patch): right after that load, des_easy_damage(chr, damage) (ppu_recomp_011.cpp)
      returns DES_EASY_DAMAGE percent (1..99, default 50; rounded half up, at least 1) when chr is the player and
      Easy mode is on, else the damage unchanged. Only the HP subtraction sees it: stamina, flinch / stagger and
      hit reactions still use the full damage, and a hit that kills at half damage still kills (the game decides).
      The two declarations sit in ppu_recomp_023.cpp above func_00280DC8, so ppu_recomp.h is unchanged and only
      ppu_recomp_011 / 023 recompile.
    - The player: func_0001B8D0's god-mode block also keeps g_des_player_chr (the same func_004142A8(obj, 10000)
      lookup) while Easy mode or god mode is on, else 0. F7 (VK 0x76) toggles Easy mode (ps3_host_hotkey,
      Windows only like F9: off Windows the hotkeys are stubs), DES_EASY=1 starts with it on, the title shows
      [EASY MODE - F7]. With god mode also on, god mode wins (HP refilled every step).
    - Left alone on purpose: fall damage (func_002816D0: int(factor * max HP), already low in this game), and
      max HP changes such as human -> soul form (func_002802E0, 659 -> 329 after a death), which are not damage.
      Lava and poison / plague were not looked at.
    - Launchers: "Easy mode at start (F7)" (Windows; easy_mode in launcher.ini, DES_EASY=1), "Easy mode"
      (macOS native launcher), "Easy mode: ..." (linux/native/launcher.py); linux/native/play.sh passes it on.
      Windows Controls window: F7 is a fixed key now (refused like F8 / F9); an action bound to F7 before loses
      that key when the launcher loads. PLAY.bat, README, MACOS.md, LINUX_NATIVE.md list the switches.
    - EU (BLES-00932, the tested EBOOT): lifted-code-eu.patch regenerated with tools/port_patch_eu.py (fresh EU
      lift, US->EU map): 216 hunks, 213 ported + the 3 of fix 72, 0 rejected, 0 warnings. The hit function, SetHp
      and AddHp are identical code in EU (EU func_00281C70 / 00270950 / 002709C8; same +0x3C4 / +0x14C).
    - Checked: both patches apply to a fresh lift and as an update over the previous ones (the US one also over
      a build of the earlier easy-mode branch); against the previous EU patch the EU tree differs only by the Easy
      mode edits; ppu_recomp_011 / 023 compile for both releases (clang++ -std=c++20, Linux) and link by C name.
      Played (user, Windows, US disc, with an earlier build of the same hook): enemy hits and fire attacks
      halved ("17 -> 9", "135 -> 68"; F7 off: the full 135). Not checked: the EU disc in game, Windows / macOS
      compiles of the launchers.
165. **OmniRoll: locked-on rolls follow the stick (DES_OMNIROLL=1; the "Omnidirectional Roll" mod, built in; 2026-11-21):**
    - The mod: "Demon's Souls: Omnidirectional Roll" 1.4.1 by hamzafallahi (Nexus Mods, Demon's Souls mod 192;
      https://github.com/hamzafallahi/DeS-OmniRoll; MIT, notice in docs/third_party/DeS-OmniRoll-LICENSE.txt).
      Locked on, rolls go where the stick points instead of one of 4 directions (back half: the back roll aimed
      along the stick); unlocked, diagonal rolls no longer go to the mirrored diagonal (a vanilla bug, mostly on
      keyboard). It is an RPCS3 code patch: branches from the roll code into a code cave (184 words in a function
      nothing calls, US 0x21F678 / EU 0x220500) plus a telemetry block. A recompiled game runs host code, so
      patching guest memory does nothing, and patching the EBOOT before the lift would need the lifter to take
      jumps into the middle of a dead function, change the EBOOT hashes SETUP checks and need a relift to turn it
      off. So its code is rebuilt in C, as a PORT PATCH, switchable at run time.
    - The game side (US; EU from the address map, every one equal to the mod's own EU address): the roll decision
      func_0030E750 (EU 0x30F528; r14 = PadManipulator, r15 = character controller, r30 = its constant pool, the
      pad device at sp+0x78) raises one of the PadManipulator's direction flags +0x93..+0x96 at 0x30EC00 (0x95),
      loc_0030F2C4 (0x96), loc_0030F2FC (0x93), loc_0030F394 (0x94), each li r0,1 / stb +0x158 / stb +flag / b
      loc_0030EA80. The PadManipulator update func_003103F8 (EU 0x3111D0) calls it at 0x310A60 with f1 = dt,
      r5 = ctrl. The raw stick: func_001C3000(out, pad, 0x11, 0x10) (EU 0x1C3E88), the same call the game's own
      x / y wrappers func_001B6960 / 001B6998 make; atan2f func_0094F928 (EU 0x9513A0). The port's earlier edits
      touch none of these functions.
    - PORT PATCH (lifted-code.patch, ppu_recomp_026.cpp only): des_omniroll(ctx, flag) at the four flag stores
      returns the flag to raise; des_omniroll_hold(dt, ctrl) after the call in func_003103F8. They are the mod's
      v1.4 code step by step: locked on (ctrl+0x139 == 0) and the stick outside the game's roll deadzone
      (*(*(r30 - 0x7E50))): a = atan2f(x, y), ref = atan2f(px - tx, pz - tz) (PlayerIns+0x110 / +0x118; the
      current yaw if the target is within 0.01), |a| > pi/2 -> back roll with a -/+ pi, yaw = ref + a wrapped
      to +-pi, written to [ctrl+0x10]+4 and held for 0.3 s of the game's frame time; unlocked with
      |PadManipulator+0x60 (x, z)|^2 > 0.25: yaw = atan2f(-x, -z), forward roll, the same hold; else the
      game's flag. The stick read and atan2f calls run on the saved context and an own 0x80-byte guest frame,
      as in the mod, and every register is restored. The telemetry block is left out (DES_OMNIROLL_LOG=1 prints
      each changed roll instead). Off unless DES_OMNIROLL=1.
    - Checked against the mod itself: a test runs the mod's own US listing (patches/DeS_OmniRoll_US_BLUS30443.yml,
      interpreted from its disassembly comments, float32 rounding per op) and the helper as compiled into
      ppu_recomp_026.cpp on the same mock memory, stick and atan2f: 3078 scenarios (random, plus axes, diagonals,
      +-90 / 180 deg, the deadzone and 0.25 borders, a target on the player, wraps past +-pi, 30 / 50 / 60 fps
      dt), the raised flag, the yaw bits and the hold over 22-24 frames: all equal; 2701 of them redirected;
      registers unchanged in all. Mutations of the helper (wrong back-roll sign, half-speed hold, swapped
      atan2f arguments, a 0.24 move threshold) are caught. The mod's US and EU listings are identical apart
      from the addresses.
    - lifted-code-eu.patch regenerated with tools/port_patch_eu.py: 220 hunks, 217 ported + the 3 of fix 72,
      0 rejected, 0 warnings; the hooks land in EU func_0030F528 / func_003111D0 and call func_001C3E88 /
      func_009513A0, the mod's EU addresses. Both patches apply fresh and as an update; against upstream the
      EU tree differs only in ppu_recomp_026.cpp; that unit compiles for both releases (clang++ -std=c++20
      -Wall). ppu_recomp.h is unchanged: only ppu_recomp_026 recompiles.
    - Launchers: "Locked-on rolls follow the stick (OmniRoll mod)" (Windows and macOS native; omniroll in launcher.ini,
      DES_OMNIROLL=1), linux/native/launcher.py the same; linux/native/play.sh passes it on. README (Mods,
      credits), PLAY.bat, MACOS.md, LINUX_NATIVE.md list it.
    - Not checked: a build and a run in the game (the sandbox has no game data), the 60 fps modes in game (the
      hold counts the game's own frame time, which the roll animation uses too), keyboard and mouse vs pad,
      Windows / macOS compiles of the launchers. The mod's author tested EU in RPCS3; its US file is marked new.
    - Launchers (2026-11-22, with PR 55): Easy mode and OmniRoll sit together in a "QoL Fixes (these change the
      original game)" group (Windows group box, Linux frame, macOS section), apart from the port's own settings,
      since both change how the original game plays. Same ini keys and switches.

166. **Mods folder: Nexus mod archives dropped in mods/ are played as they are (tools/make_mods.py; 2026-11-30, RTX 3070 PC, Linux via Proton):**
    - Asked for: the player drops the .zip / .7z / .rar from Nexus Mods into mods/ and the game handles it -- no
      unpacking or copying. 27 archives (19 mods) from the user's downloads were inventoried first: all file mods
      for the USA layout (drawparam, gameparamna, parts, map MSB + models, menu / font TPFs, msg, mtd, facegen,
      event scripts), 20 of them .rar; one ReShade preset and one Windows randomiser program; no EBOOT patches.
    - tools/make_mods.py (standard library + souls_formats): each archive is unpacked once into mods/.cache/<name-
      size-mtime>/ -- .zip with zipfile, .7z / .rar with bsdtar (Windows 10+ tar.exe, macOS tar) or 7z / unrar.
      The listing is checked before anything is written (no absolute or '..' names, no links or devices, 4 GB a
      file / 16 GB in all, 200k files), files are created exclusively, and the unpacked tree is walked again with
      lstat. An archive with a program in it (.exe .dll .bat .sh .py ...) is refused whole: nothing is ever run.
    - Matching: the first path folder that is a top folder of the game's USRDIR (any case) starts the game path
      ("Files/map/...", "PS3_GAME/USRDIR/menu/..."); a file with none is taken when its name or path end names
      exactly one game file (Monk's gameparamna at the root, Open Nexus's mapstudio/x.msb). backup/, Original/,
      recovery/ ... are the mod's own originals (kept as its base, never played); readmes and files of kinds the
      game has none of are left out (Warpmod's 25 .patch files: said so); a file equal to the game's is dropped;
      a new file must go in a folder the game has (else "made for another release?"). The same file under several
      folders = versions of the mod (Warpmod's 4): the first, or mods/choices.txt "<archive> = <folder>".
    - game_mods/ = hard links to game/ (link_tree as boss rush) + the archives in name order, a later one winning
      a file both change (reported). Every placed file is unlinked first and checked not to share game/'s inode;
      MODS_BUILT.json lists what was placed, so a rebuild removes it first (taking an archive out restores the
      game's file, a mod's new files go). Rebuilt only when the archives, choices, the tool or a translation
      change. A loose file changed without its .dcx twin gets the .dcx written (fixed DCX writer, fix 61), an event
      script .luabnd.dcx its .sdat name (a plain DCX there is fine).
    - Textures (TPF) are merged by texture name when archives share a file, an archive ships its original, or it
      changes a region texture: from the game's file, each archive puts in only the textures it changed against its
      own original (else the game's). The USA and Europe discs differ only in menu.tpf Logo_03 (+ Logo_04 in
      Europe) over every menu / font / other TPF, so those are kept as the player's disc has them unless the
      archive's own original shows a change. Royal HUD (made from the Europe menu.tpf) on the USA disc no longer
      brings the Europe publisher logo, and Royal HUD + Soul values + Gray outline stack. TPF writer: names after
      the table, data on 128-byte boundaries, the size field padded or not as the game's file, the file's own
      filler bytes kept -- all 533 game TPFs read and written back byte for byte.
    - PLAY.bat, linux/play.sh, mac/play.sh, linux/native/play.sh: with DES_GAME=game (not boss rush, co-op, the
      PC Remaster or model copies) and an archive in mods/, game_mods is played ("- with mods" in the title);
      exit 3 = no archives (plain game), another failure = said, plain game. DES_MODS=0 off. mods/README.txt;
      update.py KEEP and build.py's skip list have mods and game_mods.
    - Sandbox (US disc, Proton, own saves, one archive a run; "[fs] open" lines say which files the game read):
      every one of the 15 file mods loads with 0 failed opens and reaches the baseline's point. Seen on screen:
      Boletaria Reborn (tutorial light), Golden Nexus and Nexus Reimagined (the Nexus, via DES_WARP_AT=90:1,0,999),
      Modern Loading Screens, Removed Armor Restrictions (armour in the Nexus scene), HemEnv; Royal HUD + 3 HUD mods
      merged: the Royal HUD on the tutorial HUD, logos and title as the plain game. Not seen in short runs: Free
      Leveling / Monk's (level-up menu, shop), Open Nexus Pantheon, Soul values' icon, Warpmod's warps, HD
      Equipment / HD Font / Gray outline / DoF (no clear difference at test size). Bad archives (path traversal,
      absolute, backslash, symlink in .zip and .7z, hidden .bat, damaged, not an archive) are all refused.
    - Not done: PARAM / MSG merging by row (two param mods: the later wins the whole file), Warpmod's .patch
      files, Android (no Python there), bsdtar's .rar reading on Windows (not tested).
167. **Randomiser, items (DES_RANDOM=items, Game: Randomiser; tools/make_random.py; 2026-12-02, RTX 3070 PC, Linux via Proton):**
    - User request: a randomiser for items, items + enemies, and enemies; items first (enemies risk each map's
      memory budget: the guest heaps are still the PS3's).
    - Data (US disc; the paramdefs read from PARAMDEF/paramdef.paramdefbnd.dcx, not hard-coded): ItemLotParam rows
      are 192 bytes -- lotItem_Rarity u16, 8 slots of (category s32: 0 weapon, 0x10000000 armour, 0x20000000 ring,
      0x40000000 goods, -1 nothing; id s32; num u16; base point u16 = weight; QWC; luck), a host-only item, eventId
      (0 on every treasure lot). The maps place treasure as MSB EVENT_PARAM_ST type 4 (+0x14 -> 0, the part index,
      5 x (item lot, -1)): 561 lots, 512 events. Goods type (EquipParamGoods.goodsType): 1 = key items (the Prison
      of Hope keys, Copper Key, Iron Ring of Keys, Mausoleum / Bloody Iron keys, Augite of Souls), 3 = demon's souls.
    - Shuffle: each treasure lot keeps its id (the place, and the game's record of what was picked up there);
      what it holds -- the bytes from lotItem_Rarity to before hostOnlyItemCate -- comes from another lot,
      random.Random('des-random/items/' + seed).shuffle. Also in the shuffle (user: the souls do not lock anything):
      the bosses' rewards -- every proxy:GetRateItem(<lot>) in the SCRIPT/*.luabnd.dcx sources (outside -- comments)
      whose lot holds a demon's soul: 23 lots, Lead (10110, also Phalanx's NpcParam drop) to the Maiden in Black's and
      the Beast's (10900 / 10901), the Vanguard's Grey (10800), False King's (10101; the m99 copy aside). A boss then
      gives what landed in its lot. Kept in place: the test map m99, lots NpcParam also drops unless they hold a
      demon's soul (the Prison keys 1F-4F), empty lots, any lot with a key item (goods type 1). 542 shuffled.
      Checked on every build: the multiset of contents is unchanged, no kept lot touched, the bundle and DCX read
      back equal.
    - game_random = hard links to game/ (boss rush's link_tree) + gameparamna.parambnd and .dcx (gameparam.parambnd
      on the Asia disc), each unlinked before writing and checked not to share game/'s inode. RANDOM_SPOILER.txt:
      place -> before / after with English names (item.msgbnd). Seed: random/seed.txt (8 digits made the first
      time, then kept: a playthrough's world must not change under its saves); --seed / DES_RANDOM_SEED = text,
      "new" = a fresh one. Rebuilt only when mode, seed, the tool or a translation change.
    - PLAY.bat, linux/play.sh, mac/play.sh, linux/native/play.sh: DES_RANDOM=items -> game_random, saves in
      random/gamedata, title "- Randomiser"; not with boss rush; co-op off with it. Windows launcher (launcher.cpp,
      GAME_RANDOM, own_copy() for the co-op greying) and linux/native/launcher.py: Game "Randomiser (items)".
      update.py KEEP / build.py skip: game_random, random. README "Randomiser".
    - Checked: seed test1, the tutorial's lot 10302 (3 Crescent Moon Grass at 79.71, 7.62, -1.01 in m08_00) now
      holds an Unknown Hero's Soul; sandbox (a tutorial save, DES_TELEPORT_AT=50:79.71,8.0,-1.01, X): "Examine
      Remains" -> "Unknown Hero's Soul 1", then the glow is gone. Same seed -> byte-identical bundle; seed kept
      between runs, "new" changes it. launcher.cpp passes clang-cl -fsyntax-only against the xwin SDK (not linked
      or run here); launcher.py compiles. Not checked: a full playthrough, the Windows launcher's window, macOS,
      the Asia / Japan discs.
168. **Randomiser, enemies (DES_RANDOM=enemies|both, DES_RANDOM_HP; tools/make_random.py; 2026-12-02, RTX 3070 PC, Linux via Proton):**
    - User: enemies randomised too, each with the HP of the one it replaces (or a toggle). Items stay as in fix 167
      (both = the two together, one seed).
    - MSB (DeS): 5 lists (MODEL, EVENT, POINT, PARTS, MAPSTUDIO_TREE), each a header (unk, name offset, count = entries
      + 1, entry offsets, next list) then its name and entries; every entry's own offsets are relative to it (names,
      base / type data, the tree's node data). msb_read / msb_write rebuild all 42 MSBs byte for byte. Model entry:
      +0 name, +4 type (2 = character), +8 index among its type, +0xC .sib path, +0x10 instance count = the parts
      that use it (checked: all 4580 models). Enemy part (type 2): +0xC model index, +0x58 base data (+0 entity id),
      +0x5C type data: +0xC NpcParam id, +0x18 CharaInitParam (human models). The AI is NpcParam.aiThinkId.
    - Swappable: enemy parts not c0000 (human models: NPCs, phantoms, Miralda ...) or c3110 (crystal lizards) whose
      NpcParam has isDemon 0 (1 = Phalanx's blobs, the dragons, bosses), npcType 0, teamType 0 (enemy) and HP > 0:
      978 in 17 blocks of m02-m06 / m08 (the Nexus m01, the cut m07 and m99 not touched). The types: (model,
      NpcParam) seen there with an English name (the nameless ones are set pieces: the Shrine's rays ...).
    - Per block (random.Random('des-random/enemies/<seed>/<block>')): max(3, its own type count) models drawn from
      the pool, at most NEW_TYPES = 4 of them new to the block (a new model's entry copied from a map that has it, +8
      renumbered, appended); each swappable enemy gets one of them and a random NpcParam row of that model; the
      instance counts are recounted. HP matched (default): a copy of that NpcParam row with the old enemy's hp,
      ids from 8000000 up (param_add_rows: table, data and names moved, u32 names start at 0 / u16 data start at 4
      updated) -- 427 rows for seed test1; DES_RANDOM_HP=own / --hp own uses the row as it is. The spoilers list every
      enemy (old type, HP -> new type).
    - Checked (sandbox, US disc, seed test1): the tutorial's first Dregling place shows a Giant Bearbug, drawn and
      animated (that place's enemy never attacks in the normal game either); the block loads chr c3131 / c3060 /
      c2120 and no longer c2000. One run per block, warped in from a tutorial save (DES_WARP_AT 2,0,999 ... 6,2,996):
      all 16 load, the player stays in the block to the end, no crash. The game loads a character's chrbnd / anibnd
      when the player comes near (the same warp into 5-2 in the normal game also opens only the boss's c5080), so
      what a whole area costs in memory is still unmeasured: not checked: a playthrough of an area with its new
      enemies all met, the AI fighting, the HP in a fight, both + items, Windows' launcher window (it passes clang-cl
      -fsyntax-only), macOS (its native launcher is for the Mac session).
    - Launchers: Windows Game "Randomiser (enemies)" / "(items + enemies)" and Enemy HP (Matched / Their own) on the
      Boss rush souls row (random_hp in launcher.ini); linux/native/launcher.py Random enemies / both + Random enemies
      HP; PLAY.bat and the three play.sh take DES_RANDOM=items|enemies|both and pass DES_RANDOM_HP through.
    - macOS (2026-12-02, MacBook M2 Pro): mac/launcher_native/launcher.m has a "Randomiser" row under Game (Items /
      Enemies / Items + enemies = game 4 / 5 / 6, as on Windows), Enemy HP beside Boss rush souls for the two enemy
      choices (random_hp), Co-op greyed out with all three. Checked by `--snapshot` only. tools/make_random.py
      --mode both built game_random from the Mac's game/ (542 places, 978 enemies in 17 blocks) and it booted from
      a copied save into 1-1 in a sandbox (95 s, the co-op test runner pointed at game_random). Not checked on the
      Mac: a run started from the launcher's PLAY, a new character, any fight or pick-up.
209. **Native Linux / macOS: Storm King beach missing rocks -- fix 64 again, in the draw engine (2026-11-16, user report
    after a full boss rush on the Steam Deck: "missing level geometry in the storm king fight")**
    - rsx_draw_engine.c (Vulkan and Metal) queued a draw's DRAW_ARRAYS / DRAW_INDEX_ARRAY packets in
      dc.arr / dc.idx[ENG_MAX_BATCHES = 256] and dropped the rest silently: every draw over 65,536 vertices or
      indices lost its tail, as the D3D12 renderer did before fix 64. ENG_MAX_BATCHES 16384 (4M per draw,
      the same as DC_MAX_BATCHES); everything downstream loops over the counts and grows its buffers.
    - dc_reset logs the first draw over 256 packets and any over the new limit, once each.
    - Checked (Steam Deck, linux-native build, play.sh defaults, test save, DES_WARP_AT=140:3,3,995 = the Storm King
      archstone, god mode): the old build has the rock ridge along the left shore missing; the new one draws it,
      and logs "a draw with 523 packets". 59.9 fps, no frame over 27 ms in the 50 s window. On main: spliced
      against main's own runtime patch and compiled; not run on macOS.

210. **Update 1.04 of the Asian and Japanese discs (2026-12-02, user request: "the Japan and Asia 1.04 patch is
     considered necessary to those players"):**
    - Sony's update server lists one update per disc: BCAS20071 and BCJS30022 1.04 (PATCH20090622000,
      48,414,800 bytes each; fetched with rusty-psn built from source, its CLI feature). Retail PKG: AES-128-CTR
      with PKG_AES_KEY, counter = header 0x70 + block. Both packages hold the same 107 files; only PARAM.SFO and
      EBOOT.BIN differ.
    - The EBOOT is a free-licence NPDRM SELF (licence 3): decrypt_self.py decrypts it with the NPDRM SELF keys and
      NP_klic_free. fetch_keys.py now also takes key_vault.h at the pinned RPCS3 commit (sha256 pinned) and writes
      the NPDRM keys, NP_klic_free / NP_klic_key and [PKG_AES_KEY] / [SDAT_KEY] / [EDAT_KEY_0] blocks (bare name=
      lines only count before the first [block] in decrypt_self's parser); an older key file is fetched again.
    - 1.04's code is the USA build's, not a patched disc build: 8-instruction shingles 99.5% shared with USA, 76%
      with the discs; the USA SPURS job images; the USA frame-skip function; 64 of the 66 comparable data files
      byte-equal to the USA disc. So the 1.04 patches come from lifted-code.patch (patches/asia104/README.md):
      Asia 1.04 226/227 automatic + one line by hand, Japan 1.04 from that 227/227. Gotchas met again: the map is
      wrong for bss (+0x80 by the map, +0x88 by the code that reads MSG MAN / menuMan); functions near the start
      of the code are refused by the map (fmatch + pinned matches); fmatch's "exact-N" picks among identical
      bodies and can pick the wrong one (pin by the neighbour-consistent address).
    - tools/ps3_update.py installs the update over game/ (case-matched paths; disc folders only, so the Japanese
      disc gets no English / Korean / Chinese folders; replaced files kept in game/.disc_files; .sdat scripts
      also written decrypted over the disc's plain .luabnd.dcx copies, which boss rush builds from; game/.update
      records it). region.py: ASIA104 / JAPAN104, told apart from the disc by game/.update. setup step 1 finds
      the .pkg (next to the image, updates/, Downloads, rusty-psn's sub-folders) or offers to download it from
      Sony's server (URL, size and sha256 pinned); --no-update / DS_NO_UPDATE=1 keep 1.00.
    - Checked here: the install on a hard-linked copy of the Asia tree (the originals unchanged), detection,
      boss rush builds on the 1.04 tree, the key-icon textures are the same. Not wired into the native Linux /
      macOS setup (mac/setup_steps.py), which builds the disc's 1.00.
    - 3070 PC (Bazzite, Proton sandbox, existing Asia / Japan checkouts upgraded in place): Sony download, install
      (Japan: 95 files, 6 left out), keys fetched again, EBOOT.elf OK, relift, patch, build. Asia 1.04: tutorial at
      30 and 56-58 fps, offline without the 009 boxes, Korean / Traditional Chinese, Xbox and keyboard icons, boss
      rush. Japan 1.04: 30 / 59.7 fps, always Japanese (flat MSG/), boss rush. toc 0x019B5058, no bad-r2 lines in 13
      runs. --no-update builds and plays 1.00. Not checked: PRESS ENTER (the headless sandbox shows PRESS START on
      every build), co-op between two 1.04 copies.
    - Bug found there: game_bossrush / game_coop (hard links to game/) kept the 1.00 files after the update, and
      their stamps said "up to date". The stamps now hold game/.update (make_boss_rush.update_stamp), so they are
      built again and link_tree links the new files; .disc_files stays out of the copies. A model-mod copy
      (flver_tool's game_mod) warns instead (it holds the player's own files).

211. **Update 1.04 on native macOS / Linux, game_remaster follows it, pre-release audit (2026-12-03, user:
    "check everything before we move forward with a release, also make sure the mac and linux setups will also
    offer updates if wanted")**
    - mac/setup_steps.py `game` (mac/rebuild.sh and linux/native/build.sh both run it) now ends with
      setup.step_update(auto=True): no question (those installs ask none), the update is installed unless
      DES_UPDATE=0, which is remembered in game/.no_update until DES_UPDATE=1. DES_UPDATE_PKG names a .pkg kept
      elsewhere. The installer windows have a box for it, ticked by default: linux/native/installer.py (Tk) and
      the Tauri launcher's Install card (install.rs Inputs.no_update -> DES_UPDATE). The AppImage and
      linux/setup.sh run setup.py itself, which already asked.
    - game_remaster (PC Remaster mod, hard links to game/) kept the disc's files too: tools/install_remaster.py
      --refresh links every file the mod did not write (REMASTER_INSTALLED.txt) to game/ again and drops files
      gone from game/ (EBOOT.elf); setup.step_update runs it after installing the update. install_remaster's
      body is in main() now (importing it ran the script).
    - setup/update.py KEEP and build.py fix_future_times skip game_coop and updates/ too (fix_future_times walked
      every file of game_coop on each build).
    - What 1.04 changes on Asia, by content: EBOOT, 13 script bundles + talk scripts (so the boss rush / co-op
      bundles must be rebuilt, which the stamps do), MSG menu/item (English, TChinese), gameparam, c0000.esd,
      c5020 / c6040 anibnd. MENU's tpf atlases are byte-identical, so the key-icon textures stay right.
    - Checked here (no game runs on this PC): the game step on hard-linked Asia trees: default -> installs,
      decrypt_self makes the tested ASIA104 EBOOT.elf, check-elf OK; DES_UPDATE=0 -> skipped, remembered;
      DES_UPDATE=1 -> installed; a fake remaster mod (replacing EBOOT.BIN, one drawparam, adding a file) ->
      setup links 101 files again, the 3 mod files kept, all 12,533 others hard links to game/, second refresh 0.
      install.rs tests in a stand-alone crate (4 pass), tsc --noEmit and vite build of the launcher, the original
      tree unchanged. Not run: the Mac / Linux build and game on 1.04, co-op on 1.04, PRESS ENTER in a window.

212. **Update 1.04: the port's hand-written TOC reads at the 1.04 offsets (2026-12-03, found by the 3070 pre-release
    check).** Co-op on 1.04 failed ("Failed to create the session", netmgr 0xFFFFFFFF, both names "? ?"), and
    DES_WARP_AT / DES_WHERE did nothing. The 1.04 TOC-relative globals sit 4 bytes further than USA's (counts of
    the game's own reads match: -0x788C -> -0x7890, -0x7884 -> -0x7888, -0x6FCC -> -0x6FD0, -0x79AC -> -0x79B0,
    -0x7B44 -> -0x7B48, -0x7C2C -> -0x7C30). The porter moves the lifted code, but the 11 hand-written hook reads
    in lifted-code-asia104.patch and lifted-code-japan104.patch kept USA's offsets; now +4 (the comments keep
    USA's numbers). Second-level offsets from those bases (-0x7F0C, -0x7E70, -0x8000) are unchanged. 3070, Asia
    1.04 rebuilt: netmgr valid, guest joins and follows the host into Boletaria, both see "Testeur"; warp and
    DES_WHERE work on Asia and Japan. Co-op on Japan not run. Later the same day (3070): Japan 1.04 co-op PASS,
    native Linux Japan 1.04 and Asia DES_UPDATE=0 PASS, PRESS ENTER on Asia + Japan 1.04 PASS (user, real window).

213. **Choose the install folder (Windows + the Mac app); the Mac app clones this repository again; existing Asian /
    Japanese setups are offered 1.04 (2026-12-03, user).**
    - Windows: setup.py choose_folder, first thing on a fresh copy (no game/, port/, gamedata/ yet): Enter keeps the
      folder; another one gets a copy of the kit (not .venv / logs; a folder with other things in it gets a
      DemonsSouls folder inside), MOVED_TO.txt here names it, and SETUP.bat goes on there in a new console
      (`cmd /c call <bat> args`: quotes survive). DemonsSoulsLauncher.exe follows MOVED_TO.txt (follow_move: at
      start, and on Play when nothing is built here). DS_INSTALL_HERE=1 / DS_ASSUME_YES=1: no question.
    - Mac app: Install into (install.rs dest_root: the chosen folder when it is a checkout, else
      <chosen>/demons-souls-recomp), shown from check_prereqs (installDir, destFixed when a port folder is in use).
      SOURCES_URL was erikomis's fork since 0d98c73 (2026-11-12): 4 commits behind main (no 1.04), its only extras a
      .recomp.json and README lines. Back to timboat/demons-souls-recomp.
    - Updates: BUILD.bat runs `setup.py --offer-update` first: an Asian / Japanese 1.00 setup without
      game/.no_update is asked once (exit 3: yes -> `setup.py --with-update`, which downloads without asking again,
      decrypts, relifts (the 1.04 lift args differ, so patch_sync relifts) and builds). A "no" anywhere is now
      remembered on Windows too (game/.no_update); --no-update writes it; --with-update removes it. No tty or
      closed input: no question. Every caller of BUILD.bat has a window (the launcher's update script,
      rebuild_window.bat, a double-click).
    - Checked here: choose_folder cases on kit copies (Popen stubbed: move, Enter, already set up, inside, bad drive,
      & in path, an existing kit, MOVED_TO rerun), a real `cmd /c call` into a path with spaces, the launcher (built
      with VS 2022) forwarding --play to a stub in a moved-to folder (BOM'd MOVED_TO.txt), offer_update yes / no /
      remembered / closed input on a hard-linked Asia 1.00 copy, BUILD.bat's three exits with a stub Python,
      mac setup_steps DES_UPDATE 0 / unset / 1 with the marker, install.rs tests (5, stand-alone crate), tsc +
      vite build. Not here: lib.rs compile (Rust 1.86 too old for the Tauri crate), the Mac app window.

215. **Mac app (mac/launcher): English by default (2026-12-04, user: "make it default to english").** A new install
    opened in Brazilian Portuguese. lib.rs Settings::default ui_lang "pt-BR" -> "en"; i18n.ts starts in English and
    an unknown value falls to English; index.html lang and the language list's order. Portuguese stays in the
    sidebar ("App language"), and a launcher.json that already says pt-BR keeps it. erikomis's code, changed on
    the MacBook at the user's request.
    - **For the next release's notes (user, 2026-12-04):** credit erikomis for making the new Mac launcher
      (mac/launcher, the Tauri app). No release was made for this.
    - Checked on the MacBook: cargo test, tsc --noEmit, the app build. Not seen: the real app window.
216. **Mods folder: fix 214's follow-ups and the full test of the flash-drive mods (2026-12-04, RTX 3070 PC,
    Linux; user: "airtight before release" and "we need it merged with main").** Fix 214 (4090 PC): the "up to date"
    check now matches (tuples vs JSON lists), the stamp holds game/.update so 1.04 rebuilds game_mods, US-only
    gameparamna / talkparamna on Asia / Japan are left out with the reason; tools/tests/test_make_mods.py.
    - Tested through linux/play.sh (its make_mods step) under Proton, headless, own saves, US disc; every archive
      alone, all 27 at once (1005 files from 25 mods), a 13-mod set for 290 s in the Nexus: no crash, no failed
      opens, the mods' files read. On screen: Boletaria Reborn (all 4), Disable DoF (sharp background through the
      tutorial arch), HD Font (crisper at 1440p, DES_RES_SCALE=2), Monk's (Former Royal's Wife's armour tab lit),
      Removed Armor Restrictions (its Plate set picked up; worn sets change model), Royal HUD, Modern Loading
      Screens, Nexus Reimagined. Gray outline removal: the seam between loading-screen pieces turns dark, it does
      not go. Not seen: Free Leveling's level-up screen, Warpmod's archstone menu (no prompt in the plain game
      either after DES_WARP_AT), Pantheon's layout, a face close-up. The README lists them.
    - Take-out puts the game's file back (a hard link again). DES_MODS=0 -> game, co-op -> game_coop, boss rush ->
      game_bossrush with mods present. Asia 1.04: Boletaria Reborn works. Native Linux (linux/native/play.sh):
      game_mods played. Asia and Japan 1.04 --list agree.
    - Unpacking: Ubuntu 24.04's bsdtar 3.7.2 cannot read the 4 Boletaria Reborn .rar files ("Unsupported block
      header size"; the other 16 .rar are fine). make_mods tries bsdtar, then unrar, then 7-Zip (also from
      Program Files\7-Zip on Windows); a safety refusal stays final. "No tool can read it" is not cached any more
      (it was: installing 7-Zip changed nothing). Windows' tar.exe is libarchive too: not checked there.
    - Asia / Japan: a US param mod that also changes maps or parts (Removed Armor Restrictions, Nexus Reimagined)
      is not used at all: without its gameparamna its maps placed armour whose item rows did not exist. VERSION 3.
    - Saves: in the headless runs the game never wrote a save (not even Quit Game in a plain run), so "remove a
      mod, load the save" could not be shown. make_mods copies the saves to gamedata/mod_backups/<date time>/
      (savedata + WHY.txt, newest 10) whenever the set of mods changes, all taken out included.
    - Warpmod's mXX.patch files only recreate its script/mXX.luabnd.dcx.sdat files (checked byte for byte): said.
    - tests: 56/56 on Linux (7z builds the .7z off Windows), half-mod and backup tests added.

217. **The Mac launcher's picture options on Windows (D3D12) and Linux (Vulkan) (2026-12-04, RTX 3070 PC; the user
    asked for the Mac session's brief to be ported: one settings file, the same picture on all three).** The Mac app
    (mac/launcher, by erikomis) has a Graphics page whose switches only rsx_metal_backend.m read. Now the other two
    backends read the same names, ranges and defaults: PS3_AA=fxaa|smaa, PS3_SHARPEN, PS3_VIBRANCE, PS3_CONTRAST,
    PS3_LUT / PS3_LUT_PRESET / PS3_LUT_STRENGTH, PS3_VIGNETTE, PS3_GRAIN, PS3_DISPLAY_GAMMA, PS3_ANISO.
    - libs/video/rsx_post_fx.h (new, shared): option parsing (clamped; a non-number = the default and one line; an
      unknown AA / preset name = off and one line), the four LUT presets (Metal's eng_lut_grade, as is), the LUT file
      through stb_image (libs/codec), and the shaders as HLSL ported line for line from kEngHelperMSL: CAS sharpen,
      vibrance, contrast, LUT, vignette, grain, gamma in one pass, and FXAA 3.11 preset 29. D3D12 compiles it with
      D3DCompile, Vulkan with glslang (rsx_hlsl_to_spirv, `#define RSX_POST_VK`: push constants, `main` wrappers;
      glslang only takes [[vk::push_constant]] on a cbuffer -- on a plain global struct it silently made a uniform
      block, and the first Vulkan run was all white). SMAA: third_party/smaa/smaa_hlsl.h, generated from the same
      SMAA.hlsl + smaa_passes.hlsl the Mac uses (gen_smaa_hlsl.py: samplers on fixed registers).
    - Where: D3D12 rsx_live_draw_present (ld_post_apply), Vulkan vk_eng_present (vk_post_apply), both paths. The
      presented surface goes through FXAA / SMAA into texture A and / or the filter pass into B, at the surface's own
      size, and the usual copy / box / bilinear into the window reads A or B instead (so the internal resolution
      scale still downsamples as before). The overlays (boss rush timer) are drawn after: never filtered. Nothing on
      = no pass at all. PS3_ANISO: D3D12 already had LD_ANISO (fix 149), PS3_ANISO is its other name (LD_ANISO wins);
      Vulkan gets samplerAnisotropy on mipmapped linear samplers (Metal's rule), the feature enabled only when asked.
    - The video out's gamma: this present never applied the title's cellVideoOutSetGamma (Metal does).
      PS3_DISPLAY_GAMMA is applied; the title's own value only with LD_TITLE_GAMMA=1, so the default picture is
      unchanged. Turning it on by default is the user's call.
    - Launchers: Windows Advanced page "Picture filters" (8 dropdowns: AA, sharpen, vibrance, contrast, colour grade,
      vignette, grain, texture filtering; launcher.ini keeps the values the game reads), linux/native/launcher.py the
      same. A LUT file and a gamma override go in Extra settings. Not ported: PS3_WINDOW_MODE / PS3_DISPLAY /
      PS3_VSYNC (DES_FULLSCREEN, LD_PRESENT_INTERVAL / DES_VRR and PS3RECOMP_VK_PRESENT_MODE already do it, and the
      Windows frame pacing should not get a second vsync switch) and PS3_UPSCALE (MetalFX is Apple's; FSR 1 would be
      the equivalent, not started).
    - Tests (headless; D3D12 under Proton, Vulkan native; Latria 4-2): test dumps of the frame before and after
      (LD_PRESENT_DUMP=<prefix> LD_PRESENT_DUMP_AT=<frames>, VK_POST_DUMP=<prefix> VK_POST_DUMP_EVERY=<n>) checked
      against a C version of the same math. All off and all-bad-values: byte-identical to the game's frame (both
      backends). The filter chain (sharpen 0.6, vibrance 0.5, contrast 1.2, film LUT 0.8, vignette 0.7, gamma 1.2):
      every value within 1/255 of the reference, D3D12 and Vulkan. FXAA: 99.9% within 1 (a few edge pixels where a
      bilinear rounding flips a branch). A ReShade LUT file at DES_RES_SCALE=2 (box downsample): within 1. Grain:
      the expected +-15 spread. SMAA (D3D12 1x and 1.5x, Vulkan): runs, changes only edges (1-3% of values).
      Windowed native (the direct present) with everything on: 200 s clean. Cost: Vulkan 74.6 -> 73.7 fps, D3D12
      70.6 -> 71.2 fps (all on vs all off, noise). Not tested: a real Windows PC (Proton compiles the HLSL with
      vkd3d-shader, Windows with d3dcompiler_47), the Steam Deck, the launchers' windows on screen (both build).

218. **macOS: the game did not start with an empty mods/ folder; the install picked a Conda Python (2026-12-05,
    the MacBook's pre-release check of main 6f0adc5).**
    - mac/play.sh runs under `set -e` until the game starts, so tools/make_mods.py's exit 3 ("no archives in
      mods/") ended the script before the game: every Mac checkout since fix 166 put mods/ (with its README.txt)
      there, so mac/play.sh and both launchers' Play started nothing. The exit code is now taken with `||`.
    - mac/env.sh took the newest python3.1x on PATH; with Miniconda that is Conda's, and the venv step then fails
      (pip builds cryptography from source and that fails) or the game step does (ImportError
      `_EVP_DigestSqueeze`, seen here on 2026-11-08). A Python with conda-meta in its base prefix is now passed
      over when another 3.10+ is there; PY=<python> still chooses.
    - mac/launcher_native/build.sh printed "no such file or directory: VERSION" in a git checkout (the redirect
      failed before 2>/dev/null applied). The file is tested first.
    - Checked on the MacBook (M2 Pro), in a scratch folder, not the user's install: install.zsh cloned
      timboat main into <folder>/demons-souls-recomp, then deps, venv (python.org 3.12 by PY=), decrypt check,
      toolkit, lift and build in 6 minutes; mac/play.sh with the fix reached the game's first screen (frame
      dump); a copied save ran 100 s in Boletarian Palace 1-1 (frame dump, no assert in the log); a test mod
      (the game's own menu.msgbnd.dcx recompressed) as .zip and as .7z built game_mods and the run's title said
      "with mods"; with the archives taken out make_mods exits 3 and the plain game is used. mac/launcher: 71
      cargo tests, tsc, the app build, check_bundle clean.
    - Not checked: the game step from a disc image (the images here are Redump's and no disc key was given; an
      extracted game/ was cloned in), the env.sh change in a full install run (only which Python it picks),
      a real Nexus mod and a .rar, the app windows on screen, the fps.

219. **Android on the AYN Thor Max (Snapdragon 8 Gen 2, Adreno 740, Android 13): 7.5 -> 30 fps in game
    (2026-12-09, 4090 PC builds, game runs on the Thor).** The APK reached PRESS START on its first launch (30.0 fps,
    the Thor's built-in pad is SDL's "Odin Controller" on port 0) and loaded a PC save into the Nexus, but in game it
    ran at 7.5 fps, game time 0.25 s per real s, with the CPU 590/800% idle and thermal status 0.
    - Vulkan (adb shell cmd gpu vkjson): Qualcomm driver 676.53 (12/27/23), Vulkan 1.3.128; textureCompressionBC 1,
      BC1-7 sampleable; depthBounds, independentBlend, occlusionQueryPrecise, shaderClipDistance, 16x aniso all on;
      depth D32S8. Every gate of the backend passes on the feature bits: nothing to change there.
    - simpleperf (--app, task-clock --trace-offcpu; the APK is debuggable, no root): the vblank ticker spent 85% in
      vkWaitForFences under present_guest_frame: GPU-bound. Not ZPASS (RSX_ENGINE_OCCLUSION=0: same 7.7 fps, and it
      breaks the lens flare fix 38), not fill (DES_RES_SCALE=2: same 7.6 fps). VK_SYNC_STATS does not cover the
      present's wait (it printed nothing).
    - Cause: every vertex program cleared r[32] / o[16] (and v[16]) and every fragment program r[48] / h[48] with an
      [unroll] for loop. Android's glslang is built without SPIRV-Tools (ENABLE_OPT=OFF, android/build_deps.sh), so
      nothing unrolls the loop; Qualcomm's compiler then sees the arrays indexed by a loop counter and keeps them in
      scratch memory, and every register access of the program goes through it (per vertex: no change with pixels).
    - Fix (patches/ps3recomp-local.patch, rsx_vp_decompiler.c vp_emit_clear, rsx_fp_decompiler.c fp_emit_clear): on
      __ANDROID__ the clears are written out as one statement per element (r[0]=(float4)0; ...). The same program;
      elsewhere the HLSL text, and so every shader cache key, is byte-identical. Thor, the Nexus: 30.0 fps locked,
      game time 1.000, the picture unchanged, GPU 16-19% busy at 401 MHz, the process 250% CPU, thermal status 0.
    - DES_FPS=60 (des.ini): 59.5 standing, 29-53 when the Nexus filled up (up to 474 draws), the process 437% CPU and
      the GPU 36%: CPU-bound there, so 30 stays the Android default. No thread is pinned (nothing calls
      SetThreadAffinityMask; another recomp hit 89 C / 13 W on the prime core).
    - Windows build host (Git Bash), first time: NDK 30.0.14904198 builds it (the docs had 28). android/push_game.sh
      did not work from Windows (Git Bash rewrote the phone's /sdcard paths; "folder/." became "./" parts on the
      phone) and on Android 13 adb push cannot make folders under another app's Android/data ("remote secure_mkdirs
      failed: Operation not permitted", even ones the shell had just made) nor write into the app's own folders
      ("remote fchown failed"): the game now goes to /sdcard/.desrecomp_stage and the phone's shell moves it in
      (8.5 GB in 4.5 min at 30 MB/s); a save is pushed the same way and cp'd in (docs/ANDROID.md).
    - The launcher icon: android/make_icon.py builds an adaptive icon from the disc's own PIC1.PNG (the dragon) and
      ICON0.PNG's logo (keyed by brightness) into android/app/build/game-res at APK build time; build.gradle gives it
      to the debug / release builds (their resources win over SDL's icon in src/main). Game art: never in git.

220. **Android on the Thor: the hitches walking into 1-1 are the Pixel's two fixes (2026-12-09; the user played and saw
    them).** The user's session was still the DES_FPS=60 test run of fix 219 (des.ini is read at launch): 29-57 fps
    and frames of 0.3-2.2 s in Boletaria. Both causes are the ones the Pixel branch found (eddfee2): no VkPipelineCache
    (Qualcomm's Android driver keeps no disk cache either: every pipeline variant compiled again every session at its
    first draw, 1-80 ms each, 60-64 in one burst in 1-1) and the split present, whose copy-out waited for the GPU
    every frame (85% of the vblank thread in vkWaitForFences). The Thor got its own copy of the two fixes first (a kept
    cache, written by a thread every 10 s; _present without the split); when the branches met the Pixel's were kept
    and the copy dropped. Measured with the copy on the Thor, 1-1 walk, cache warm: in-game frames of 40 ms or more
    87 -> 73, of 60 ms or more 15 -> 9; cached pipelines build in 0.3-1.3 ms instead of up to 80 ms, vk-warm's 677 known
    pipelines in 0.5 s. Left: frames of 40-50 ms about once or twice a second in busy 1-1 views, the game's own step
    running over 33 ms (CPU-bound: ~25 ms a step in the 60 fps run): CPU work on the lifted code, not the renderer. A
    first visit to an area still compiles its new pipelines; every visit after that is cached.
221. **Android: synth2's native resampler and mixer on arm64, and the Thor's Nintendo button layout (2026-12-09, AYN
    Thor Max; the user asked for more speed and the PlayStation button positions).**
    - Profile (simpleperf, 30 s of walking in 1-1, ~3.2 cores busy in all): the audio synthesiser's thread (SPU
      image 0010, "spu _synth2") was 16% of all samples, 0.5 of a core: spu0010_resample_run 6.3% and the mix loop
      func_000063C8 5.6%. Both have native fast paths (NOTES fixes 143 and the "synth2 native mixer"), but gated on
      x86-64 + FMA / AVX2, so arm64 ran the lifted loops with the exact-SPU-float emulation. The rest of the profile
      is flat (no function above 2%; PPU lifted code 33%, SPU job threads 26%, clock_gettime 3.3% from the
      dispatcher's spin, TLS resolver 2%).
    - Port (patches/lifted-code.patch, spu_0010 file; the other regions' patches were made from the old one and do
      not have it: they have it since fix 479): FPCR with RMode = RZ
      (bits 23:22) and FZ (bit 24) stands for MXCSR's RZ | FTZ | DAZ; scalar fmul / fmadd for vmulss / vfmadd231ss in
      the resampler (the same loop, arch-neutral mode / mul / fma helpers) and two NEON fmla for the AVX2 vfmadd213ps
      in the mixer (spu0010_mix_native's arm64 body; the exact-pass escape for |r| >= FLT_MAX / Inf / NaN and the
      clearing of exponent-0 results as there). Every asm is volatile with a "memory" clobber on the FPCR writes, no
      float types inside the window.
    - Checked on the Thor against the lifted functions with the existing check modes, in 1-1 with the music playing
      (SYNTH2_MIX_CHECK=1 / SYNTH2_RESAMPLE_CHECK=1 in des.ini): the mixer 1.10 M calls, 69 M native passes, 0
      mismatches (0 exact-pass escapes); the resampler 1.36 M calls, 34 M passes, all native, 0 mismatches. Controls:
      SYNTH2_MIX_CHECK=2 (native at round-to-nearest) reports ~39,000 mismatches in the same scene, and
      SYNTH2_RESAMPLE_CHECK=2 reports its dead-lane mismatches at once, so the checks do see an error. (In a silent
      scene the mixer control reports none: all-zero samples; the title screen is silent.)
    - Result: synth2 thread 2.1k -> 1.0k samples/s (resample 6.3% -> 2.4%, mix 5.6% -> 1.0% of the process); the whole
      process in a 60 s walk 3.27 -> 2.87 / 3.10 cores. The game thread's frames are not on this path, so the 40-50 ms
      frames (about one a second in busy 1-1 views, a 33 ms budget) hardly change: measured 58 / 48 frames >= 40
      ms in 60 s of walking for the new build against 51 / 53 / 60 before: noise.
    - What did not help (measured, not guessed): pinning the game's threads to the performance cores (72 / 89 frames
      >= 40 ms against 61 / 71 / 82 unpinned: the threads already sit there, 5% of samples are on the small cores);
      SPU_DISPQ_SPIN_US=20 (-3% CPU, same hitches); the sdcard's FUSE layer (reading 300 map files: the same time
      from /sdcard and from /data). A walk of 40-50 ms frames is the game's CPU work (PPU / SPU lifted code on arm64),
      a long list of 1-3% items. Not done: the VMX float fast paths of ppu_vmx.h are x86-only (arm64 runs the scalar
      forms), the Android -O2 unit list (patches' DS_PPU_O2_UNITS was chosen from x86 profiles), initial-exec TLS for
      libmain.so (risky under dlopen: its TLS is 51 KB), a cheaper dispatcher spin.
    - Test method (4090 PC, the game on the Thor): des.ini DES_GOD=1, HITCH_MS=40, DES_WARP_AT=55:2,0,999, a
      PAD_STICK_SEQ of eight-second walk / turn legs; counts of in-game frames >= 40 ms in the 100-160 s window and
      the process's utime + stime over it. The screen must stay on (adb shell svc power stayon usb, put back with
      svc power stayon false): with the display off the app pauses and the run stops (the first, wrong, numbers of
      this session came from runs the screen timeout had cut short).
    - Buttons: the Thor's pad is Nintendo-laid-out (A right, B bottom, X top, Y left) and Android names the buttons
      by those letters, so SDL's A (cross) landed on the right button, where a PlayStation pad has circle, and X
      (square) on the top one (triangle). cellPad.c pad_sdl_is_nintendo(): for a controller whose name contains "Odin"
      (the AYN handhelds' built-in pad; an Xbox pad on the same handheld and a Switch pad, which SDL already swaps,
      are left alone) the SDL buttons A<->B and X<->Y are swapped before the map: right = circle, bottom = cross, top =
      triangle, left = square. PS3_PAD_NINTENDO=1 / 0 forces it for every pad / none. Logged at connect ("Nintendo
      layout: A/B and X/Y swapped"). Checked: the log line on the Thor; the buttons themselves are the user's to try.

222. **Android: the hitches when destructibles break (barrels, barricades, crates, carts), and the panel at 120 Hz
    (2026-12-09, AYN Thor Max; the user played 3 minutes of breaking things with a recording running).**
    - Recording (simpleperf task-clock 1 kHz -g, 188 s) + HITCH_MS=40 + RSX_ENGINE_PIPE_TIME in the Boletaria 1-1 run:
      629 in-game frames >= 40 ms, 144 >= 60, 7 >= 100, none >= 200 (a scripted walk is 50-90 >= 40, ~1 >= 70).
    - Not file loading: 3% of the >= 60 ms frames had a disc file opened since the previous frame, 2% of >= 40.
    - Not mainly pipelines: the kept pipeline cache (fix 220) covered nearly all; three first-time variants compiled in
      36-46 ms each (an effect or debris shader first seen), which is why 9 of the 15 frames >= 80 ms had new engine
      pipelines. The cache file grew 6.2 -> 6.6 MB, so a repeat of the same breaking does not compile them again.
    - Physics: during the >= 60 ms frames (9.1 s of the 188 s) the Havok PPU thread ran 163 -> 308 ms of CPU a second,
      SPU images 6 / 7 / 5 (Havok solver / narrowphase / collision queries, in the "spu job" threads) 3.7x / 2.9x /
      1.9x, the kernel (futex / scheduling) +40%; the whole process 3.24 -> 3.36 cores (the machine is not saturated: the
      dependency chain between the Havok thread and its SPU jobs is what stretches). The extra SPU time is spread over
      dozens of lifted functions (none above 6 ms a second): no single hot spot, and the SPU float helpers already have
      their NEON paths (spu_helpers.h). SPURS itself looks healthy: no queue backlog or stall lines in any log.
    - Tried without effect: the SPU sources at -O3 (spu-job CPU 0.31 / 0.56 cores against 0.44 / 0.50 at -O2: the scene
      to scene noise is bigger than any gain; not kept).
    - Display: the panel has 60 and 120 Hz modes and the system gave the game 60. A frame that runs late is on screen
      until the next vsync: at 60 Hz a 40 ms frame is shown for 50 ms, at 120 Hz for 41.7. DeSActivity now asks for the
      120 Hz mode of the same resolution for its window only (preferredDisplayModeId; DES_DISPLAY_HZ=<n> in des.ini for
      another rate, 0 = the system's choice; nothing changes on a panel without that mode). SurfaceFlinger's present
      times over 60 s of walking: 60 Hz: 1719 frames, 54 shown 45-55 ms (3.1%), none longer; 120 Hz: 1704 frames, 145 shown
      36-45 ms, 11 at 45-55, 14 longer (the same walk's real long frames: the late frame's extra time is half as
      long, but more frames count as late). Average frame 33.3 / 33.5 ms. The panel's power draw at 120 Hz is not measured.

223. **Android: what is left of the Havok hitches, measured and not worth doing (2026-12-09, AYN Thor Max; the user:
    "better but still not perfect" after the 120 Hz mode).** Nothing here is in the code; it is what was tried.
    - NEON versions of ppu_vmx.h's vmaddfp / vnmsubfp / vaddfp / vsubfp (the x86 SSE4.1 + FMA fast path of fix 54, which
      arm64 does not have): written, bit-exact against the scalar forms over 80 M random vectors (zeros, denormals,
      infinities, NaN payloads, FLT_MAX, underflowing and overflowing products; NJ on and off; run on the Thor), 3.9x
      the scalar throughput and 1.3x its latency per op (3.6 / 12.1 against 13.8 / 16.2 ns). In the game: the four
      wrappers are 3.4% of the samples in a 1-1 walk, and the PPU threads' CPU is the same with and without
      (PPU_VMX_FAST=0 on the same build: 1.12 / 1.07 cores against 1.13 / 1.06). arm64 has a hardware fmadd, so the
      scalar forms are not the library calls they were on x86. Reverted.
    - Which PPU code the Havok thread runs (the hot functions of the spike frames): units 105, 106, 107 and 092
      (0x0122xxxx-0x0128xxxx, 010Axxxx), all built at -O1 (DS_PPU_O2_UNITS is the x86 list: 013-016, 040, 056, 061,
      074, 075, 116, 126). On the user's recording the -O1 units with the most samples are 120 (2.9% of all samples),
      092, 105, 106, 090, 107; PPU lifted code is 38% of all samples, 31% of it already in -O2 units. -O2 for those
      units would be worth a percent or two overall: not built.
    - Pinning, the dispatcher spin, SPU -O3 and the file system: fix 221 / 222.
    - Left, in order of expected size: profile-guided optimisation of the lifted code (clang -fprofile-instr-generate
      build on the device, a recording of a walk and a fight, -fprofile-use: the usual 10-20% on branchy code, a big
      build job); a smaller physics load (fewer debris pieces: a change of the game); initial-exec TLS (2%, risky under
      dlopen); a cheaper dispatcher spin (a few %).

224. **Android: the Linux "hot cores" of main (50e2e9a) pinned threads to the Thor's prime core; off on Android
    (2026-12-09, found merging the Thor work with the Pixel branch's and main's).** sys_ppu_thread.c's hot-core block is
    `#if defined(__linux__)`, which Android is, and it switches on with >= 6 usable CPUs on >= 4 "physical cores":
    HighGraphics, the SPU dispatcher and the RSX thread each got one of the LAST three CPUs (here 7 = the prime core,
    6, 5) and every other thread was kept off them. On a phone those are not SMT siblings but its fastest cores, and
    the other ~60 threads were squeezed onto the rest: 60 s of 1-1 walking went from 1.1 to 1.45 cores in the PPU threads,
    2-4 frames of 50 ms or more to 45 (fps 17-26 for the first minute while vk-warm also rebuilt), and a thread was
    pinned to the prime core, the thing that runs hot. hotl_init() now returns 0 on Android with one log line
    ("[hotcores] Android: left to the scheduler"); DES_HOTCORES=1 turns it on. Walking 1-1 with it off, cache warm:
    8 and 19 frames >= 40 ms in 60 s, 30.0 fps, 2.9-3.2 cores. The same merge dropped the Thor's own copies of the
    pipeline cache and the direct present (fix 220): the Pixel branch's are in main. main's other Linux changes
    (the lock-line spin word, PS3_USLEEP_SPIN_US default 0) were not a problem in the same walk.

225. **Windows did not link after lift_opt (3328b98): "duplicate symbol: ppu_pgcls" (2026-12-13, found testing branch
    lower-resolutions on the 7950X3D + RTX 4090).** spu_coherency.c reaches ppu_loader.cpp's page-class table through
    `extern uint8_t ppu_pgcls[] __attribute__((weak));`. On ELF and Mach-O that is a weak reference; with clang-cl and
    lld-link (COFF) it became a second definition next to ppu_loader.cpp's weak one, and the link of
    DemonsSoulsRecomp.exe stopped with "duplicate symbol: ppu_pgcls ... ps3recomp_runtime.lib(spu_coherency.c.obj)".
    Every Windows build of main since 3328b98 failed at the last step. Windows now takes the plain declaration (the
    runtime always defines the table in ppu_loader.cpp); other platforms keep the weak one. Only the spu_coherency.c
    hunk of patches/ps3recomp-local.patch changed (its later hunks' new-side line numbers +6); it applies to the
    pinned 4e8f3ca and gives the file that was built. Checked: main + this patch built with BUILD.bat and played into
    1-1 at the usual 50 fps (100 Hz monitor) in a test copy.

226. **A Credits page in every launcher (GitHub #67, asked for by zackcage6; 2026-12-13).** docs/CREDITS.md holds the
    people (maintainer, code contributors from merged PRs, testers -- zackcage6 first, the first tester --, the
    community, everyone who opened an issue), what the port is built on, the plans, and links to the guides. The
    launchers read it when the page opens, so a new name is a one-line edit with no rebuild: Windows (launcher.cpp)
    a Credits link in the footer that opens a window of its own (RICHEDIT50W from Msftedit.dll: Georgia section titles
    in the theme's gold, bold names, hanging-indent bullets, clickable web addresses; the launcher's owner-drawn
    buttons, dark title bar and scroll bar), native Linux (launcher.py) a Credits button beside More (a tk.Text
    window with tags), macOS (mac/launcher) a Credits item in the sidebar (credits.ts; read_credits in lib.rs reads it
    from the port folder in use; rpcs3.net and DeS-OmniRoll added to the links the app opens). All three read the
    same small Markdown: "# " left out, "## " a section, "- " a bullet, other lines continue the block (the file is
    wrapped at ~115 columns), **bold**, [text](link) shown as its text. Checked: the Windows window and the Linux one
    (tkinter on Windows) on screen, the Mac page type-checked and bundled (tsc, vite) and its Rust compiled
    (cargo check); the Mac page itself not yet seen on a Mac.

227. **Trophies: an in-game popup when one unlocks, a Trophies page in the Windows and Linux launchers, and the
    Platinum award (2026-12-14).** The game always unlocked its own PS3 trophies (sceNpTrophyUnlockTrophy; the
    runtime saves <gamedata>/trophies/NPWR00881.json), but only the Mac launcher showed them. Now:
    - **Popup** (project/ds_trophies.cpp): the runtime calls g_ps3_trophy_unlocked_hook after a NEW unlock is saved
      (a plain function pointer: a weak symbol is a duplicate definition under COFF, fix 225). The popup reads the
      trophy from the player's own disc (PS3_GAME/TROPDIR/<commId>_00/TROPHY.TRP: TROP.SFM or TROP_<lang>.SFM by
      PS3_LANG, TROPnnn.PNG decoded with the runtime's stb_image) and draws a dark plate with a gold rim at the top
      centre: the icon, the grade in its colour, the name in the game's own font. Fades in, ~5 s, fades out; several
      queue up. The font is textures/ui_font.bin (tools/kbm_icons.py ui_font(): every ASCII and Latin-1 letter the
      game's dsfont24 has, 105 on the US disc), made by BUILD.bat / build.sh / rebuild.sh with the button icons;
      bossrush/timer_font.bin is the fallback. cellGame keeps the PARAM.SFO path (ps3_game_sfo_path) to find the
      archive. DES_TROPHY_POPUP=0 turns the popup off.
    - **One overlay, two users**: the renderer has a single image overlay (ps3_overlay_image), which the boss rush
      timer uses. Both now go through ds_overlay_image(owner, ...) (project/ds_overlay.h): the popup takes the
      overlay while it is up and the timer gets its picture back after.
    - **Platinum**: a PS3 awards it itself once every other trophy is unlocked; the runtime does not know the
      grades, the archive does. After each unlock the popup code checks and calls ps3_trophy_unlock_host
      (sceNpTrophy.c, with ps3_trophy_is_unlocked) for the Platinum, which saves it and shows its popup.
    - **Launchers**: Windows: a Trophies link in the footer ("Check for Updates" is "Updates" now, for room) opens a
      window with every trophy: icon (greyed while locked), name, description, grade, unlock date, unlocked first,
      "n of 38 unlocked" and a gold bar; hidden trophies stay hidden until unlocked. Linux: a Trophies button beside
      Credits (tk.Text with the icons). The Mac launcher already had its Game page list.
    - Test: DES_TROPHY_TEST=<s>:<id>,... shows popups without unlocking; <s>:u<id> unlocks one for real through the
      runtime (test copies only). Checked on Windows (7950X3D + RTX 4090, a test copy): popups for #24 (Bronze, in
      the inventory menu) and #0 (Platinum, in the Nexus); a real unlock of #17 with every other non-Platinum trophy
      already in the file saved it, showed its popup and then awarded and showed the Platinum (38 in the file); the
      Windows Trophies window on the player's file (2 of 38). The Linux window was checked with tkinter on Windows;
      the popup on Linux and macOS is built on the same overlay but not yet seen there; with boss rush not tried.

228. **HDR10 output on Windows (GitHub #69; 2026-12-14).** The #69 reporter found the dark places (tunnels, dungeons)
    readable only with Windows HDR on: Windows shows SDR games through the piecewise sRGB curve, which lifts the
    darkest tones compared with a monitor's gamma 2.2. Now the game can output HDR10 itself (D3D12, rsx_live_draw.c):
    - DES_HDR=1 or DES_HDR=<nits> (the launcher's Advanced page, Picture filters, "HDR output": Off / On 200 /
      On (brighter) 300 / On (dimmer) 120 nits). Only when the window's display has Windows HDR on (IDXGIOutput6
      GetDesc1 of the window's monitor); otherwise one log line and the usual SDR output. DES_HDR=force does it on an
      SDR display too (tests); DES_HDR_NITS (80-600) and DES_HDR_CURVE=srgb (default) / 2.2 / 2.4 are the knobs.
    - The swap chain is R10G10B10A2 in DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 (CheckColorSpaceSupport +
      SetColorSpace1). The game still renders SDR: SDR R8G8B8A8 stand-ins take the swap chain buffers' place in
      g.backbuf[] (same format, size and PRESENT state), so every pass, overlay (trophy popup, boss rush timer),
      capture and dump is unchanged; ld_hdr_convert at both presents (the game's, and the movie one) draws the
      finished picture into the real buffer: SDR curve decoded, x paper white / 10000, BT.709 -> BT.2020, ST 2084
      (PQ). Resizes release and re-wrap both sets. The stand-ins' SRVs need the cached heap starts (fix 116):
      wrapping before them crashed in the driver (a descriptor written to a null handle).
    - Checked on the 7950X3D + RTX 4090 (an SDR monitor, 295 nits, Windows HDR off), forced: 1280x720 and a
      1600x900 resize run at 50 fps; at 80 nits paper white Windows maps the HDR10 picture back to the SDR screen
      with the same mean colour as the SDR output to 0.1 (40.6 / 38.8 / 30.0 both), so the decode, gamut and PQ maths
      are exact; at 200 / 300 nits the same picture, brighter. NOT yet seen on a real HDR screen (the #69 reporter has
      one). Not on native Linux (Vulkan) or macOS (Metal EDR would be its own path).

229. **Android: a first screen with the frame rate (30 / 40 / 60), boss rush and a few picture choices; NEON for the
    lifted AltiVec float ops; a compiler profile (2026-12-10/11, MacBook + AYN Thor; the user: "ideally it should be
    a smooth 60 fps on the thor", "it should effectively just be like a launcher before you actually launch the
    game", "add the 40 fps option to the launcher", "dont forget i want boss rush too").** Shared files, not
    Android-only: runtime/ppu/ppu_vmx.h and ppu_hle.cpp (every arm64 build, the Mac game included),
    runtime/syscalls/sys_fs.c and libs/video/rsx_vulkan_backend.c (Linux too), android/build_so.sh.
    - *60 fps, measured first.* Walking 1-1 at DES_FPS=60 the Thor made 34-44 fps at 3.5-4.2 cores. Not the GPU
      (present 3% of the RSX thread) and not one thread: off-CPU profile (simpleperf --trace-offcpu) = RSX thread
      waiting 67% (54% for FIFO work), main 71% (51% on the character manager), ChrInsManTh 72%, HighGraphic 59%;
      schedstat 40-85 us run-queue wait per wake; cores near top clock. The frame is a chain of game threads taking
      turns, so only less work per thread helps. No effect: descriptor sets reused per ring slot instead of
      vkResetDescriptorPool + allocate (VK_EB_SET_REUSE, default on, kept: 0 = old), ADPF hint session
      (DES_PERF_HINT=0 off), DES_PIN, SPU_DISPQ_WAIT=0 (worse: 33-35), dispatcher / usleep spins, 21 more units at
      -O2 (DES_PPU_O2_UNITS).
    - *NEON.* vmx_vmaddfp was 5-7% of the three busiest threads' samples: on arm64 the four ops with an x86 FMA
      fast path (vmaddfp, vnmsubfp, vaddfp, vsubfp) fell to four scalar fmaf calls. ppu_vmx.h has an aarch64 block
      now (vfmaq_f32, the same NaN / denormal / non-Java checks, slow path unchanged; PPU_VMX_FAST=0 = scalar).
      Test on the Mac: 20 M random vectors (NaNs, denormals, infinities mixed in) x 4 ops x NJ on / off x in-place
      against the scalar code: 0 mismatches. Thor at 60: 41.6 / 42.2 -> 45.6 / 44.4 fps mean.
    - *Profile.* DES_PGO_GEN=1 android/build_so.sh = instrumented build; android_main writes
      files/pgo/des.profraw every 20 s; llvm-profdata merge -> port/pgo/android.profdata (gitignored: made from
      the game's code), which build_so.sh uses when it is there (DES_PGO=0 / =<file>). Thor at 60: 49.4 / 48.9;
      at 30: 29.9 fps on 2.91 cores, 10 frames >= 40 ms in 60 s; **DES_FPS=40: 40.0 locked** (one 5 s window at
      36.2), 3.36 cores, game time 1.000; 48: 44-48. So 60 still does not hold in 1-1 and 40 does.
    - *First screen.* LauncherActivity (hand-drawn like TouchControls; D-pad / A / Start and touch) is the app's
      LAUNCHER activity; it writes files/launcher.ini and starts DeSActivity. android_main applies launcher.ini,
      then des.ini (which wins; the screen names the rows a des.ini overrides). Rows: Game, Frame rate, Anti-aliasing
      (PS3_AA), Sharpen, Texture filtering (PS3_ANISO), Screen (DES_DISPLAY_HZ). SDL's native side cannot start
      twice in a process, so DeSActivity sets a static flag and the screen hands straight over when it is set.
      Checked on the Thor: 40 + FXAA chosen with the D-pad -> log "DES_FPS=40", "present: AA FXAA", 40.0 fps at
      the title.
    - *Boss rush without a second copy of the game.* make_boss_rush.py changes 30 files (8.9 MB) of 8 GB.
      PS3_GAME_OVERLAY=<dir> + PS3_GAME_OVERLAY_FROM=<game dir> (sys_fs.c, at the end of
      ps3_vfs_ps3game_fallback, which all the path translators call): a host path under the game dir is served from
      the overlay dir when that file exists there; unset = one getenv and nothing else. android/push_bossrush.sh
      makes game_bossrush/ on the computer, copies the differing files to files/game_bossrush and timer_font.bin to
      files/bossrush. DES_BOSS_RUSH=1 (the screen's "Boss rush") sets the overlay, DES_BOSS_RUSH_DIR and
      PS3_GAMEDATA_ROOT=files/bossrush/gamedata with def(), so the normal saves are never used; without the files
      the normal game starts with a log line and the screen greys the choice out. Checked on the Thor: chosen on
      the screen -> title, saves made in files/bossrush/gamedata; and a save copy loaded in a sandbox folder with
      DES_BOSS_RUSH=1 DES_FPS=40, warped to 1-1: "[bossrush] in game: timer shown", the 0:00.0 timer and the 7000
      souls on screen, the log's overlay lines for item / menu msgbnd, gameparamna and script/m01.luabnd, 40.0 fps
      in the last eight 5 s windows (39.6 mean of twelve), 17 frames >= 40 ms in 60 s. The normal saves' md5 sums
      are the same before and after. A whole boss rush run was not played.
    - *One step for players (the user: "make a one click build script just like how we have for the regular
      setup script").* The APK cannot be handed out: libmain.so is the game's code. android/setup.sh = tools
      (asks, then downloads a Temurin JDK 17, Google's command-line tools and the SDK packages incl. cmake;3.22.1
      for cmake + ninja when none is on the PATH), build_deps, build_so (JOBS from memory), build_apk, and with a
      device install + push_game + push_bossrush; ANDROID.bat (finds Git for Windows' bash, not WSL's) and
      android/setup.command start it by double-click. env.sh's des_newest() ended every script silently under
      "set -eo pipefail" when the SDK had no ndk/ folder yet (ls failed in the pipe): fixed. Checked on the Mac
      with the tools present (all steps, "No device found" exit) and with an empty SDK folder, no Java and a bare
      PATH (NDK reused): JDK, command-line tools and packages downloaded, SDL2 + glslang built with the SDK's
      cmake 3.22.1 + ninja, 192 of 328 game steps compiled before it was stopped, the APK built with that JDK and
      SDK alone. Not run: the NDK download, ANDROID.bat on Windows.
    - Not done: a resolution choice ("480p" was asked about): the Vulkan backend has no internal scale. Not
      re-checked: the Pixel, the Mac game and native Linux with the shared changes; the draw on battery.

240. **Android: Boletaria at 60 went from ~42 to ~52 fps on the AYN Thor: tools/lift_opt.py on Android, four new
    lift_opt passes, and render-thread / SPU-dispatcher / dispatcher-TLS trims (2026-12-15, Thor Max; the user: "find
    out EXACTLY what is holding us back from a smooth 60 fps in boletaria", "you have my permission to do ANYTHING
    you need to do to get it to 60").** Number 240 so as not to collide with the Linux session's renumbered 229-233.
    Measured standing in 1-1 (des.ini DES_FPS=60, DES_GOD=1, a test copy of the app beside the user's, A/B runs
    alternated; each run loses 2-5 fps to heat over its 2 minutes, so only neighbouring runs are compared):
    | build | fps (mean of 22 x 5 s) | main+ChrInsMan+ChrProxy CPU a frame |
    |---|---|---|
    | main 0f51f41 (no profile) | 42.7 / 41.6 | 21.4 / 21.9 ms |
    | + lift_opt (6 passes) | 51.4 / 46.7 | 12.8 / 16.4 ms |
    | + PGO | 50.5 / 47.7 vs lift_opt 45.9 / 45.1 | |
    | + dispatcher fast path, hidden data, no stack cookies (v3) | 49.2 / 48.5 | 14.4 / 14.7 ms |
    | + passes vscr / vbyte / nan / tail (v4) | 53.0 / 50.7 vs v3 49.2 / 48.5 | 12.4 / 13.0 ms |
    | + render, SPU-dispatcher and coherency trims (v5) | 52.7 / 52.3 vs v4 50.5 / 50.2 | |
    - *What holds 60 back, measured.* Per-thread CPU counters (simpleperf stat): the game threads run at 1.3-1.9
      instructions a clock at ~2.2 GHz, so instruction count, not memory. An atrace sched trace (switches + wake-ups,
      no slowdown) walked back from the render thread gives the frame's critical path: SPU dispatcher ("spu job")
      23% running + 5% runnable, main 17%, ChrInsMan 13%, Havok 10%, HighGraphics 9%, ChrProxy 4%, the render
      thread only 1%; ~12% runnable-not-running, ~5% timer sleeps. The render thread's 13-15 ms a frame overlaps.
    - *lift_opt on Android* (android/build_so.sh -DDS_LIFT_OPT=ON, DES_LIFT_OPT=0 off; native Linux had it since
      3328b98): the hot unit's arm64 code -31%. It had never run on Windows: multiprocessing's spawned workers died
      at start-up there (OSError WinError 87 opening the parent) and the pool waited for ever, so CMake passes -j 1
      on a Windows host; and a tree lifted on Windows has CRLF lines its patterns did not match (read_lifted()
      makes them LF; the tests read the tree the same way).
    - *New passes* (Android's default; native Linux keeps drain,mem,so,cs,cr,noalias until they are checked there):
      vscr (VSCR is never written in this game -- no mtvscr, SAT only ORed through a pointer -- so the NJ tests of
      every VMX float op fold away; off for the tree when a chunk writes ctx->vscr), vbyte (the lifter's byte loops
      for vperm / lvlx / lvrx / lvsl / vadduwm / vadduhm become NEON tbl / adds on arm64, the same loops
      elsewhere), nan (the result is tested for NaN before the operands), tail (trampoline exits become
      [[clang::musttail]] calls and DRAIN_TRAMPOLINE goes when no writer of g_trampoline_fn is left outside lifted
      tails; GCC / MSVC keep the trampoline). Checked on the Thor with standalone programs: vbyte against the loops
      5 M random cases x 7 forms incl. lvrx at an aligned address before a PROT_NONE page, nan 20 M cases x 2 with
      NaNs / infinities / zeros / denormals: 0 mismatches. 135 unit tests pass.
    - *GOTCHA:* CMake caches DS_LIFT_OPT_PASSES, so a build folder configured before a pass existed silently kept
      the old list (v2 and v3 above were built that way). build_so.sh now passes the list every time
      (DES_LIFT_OPT_PASSES overrides). Also: the NDK's clang.exe cannot open a /c/... path, so DES_PGO goes
      through cygpath -m on Git Bash.
    - *Runtime (patches/ps3recomp-local.patch), each prototyped and then adversarially reviewed by a second agent:*
      ps3_indirect_call: per-thread dispatcher state in one TLS block, a small hot path and a noinline cold one
      (6 TLSDESC calls a call -> 1; libmain.so is dlopen'd, so every __thread access is a dynamic resolver call);
      PS3_HIDDEN (runtime/ppu/ppu_tls.h) on vm_base / ppu_pgcls / ppu_vmx_fma for ELF and Mach-O; the SPU MFC
      channel path's six thread-locals in one block (spu_hot()); render thread: a content-addressed descriptor-set
      cache with dynamic uniform offsets (VK_EB_SET_CACHE=0 = write every draw), constants copied straight from the
      engine and only the changed slots (PS3RECOMP_ENG_VPCB_DIRTY=0 = full copy), a method-kind table in
      rsx_dispatch_method_run -- render thread 15.5 -> 13.6 ms a frame; SPU dispatcher context memo and cheaper
      waits; the PPU-store coherence notifier's lean path. -fno-stack-protector for the lifted units on Android.
    - *Tried, no gain:* a Rust rewrite of ps3_indirect_call (relay CPU -1.5 ms in one run, fps same); 30 more units
      at -O2; pinning the relay threads to the prime core (10 fps: they spin on one another) or to cores 3-7;
      DES_PIN=...=F8 for every heavy thread (threads cheaper, fps the same); DES_HOTCORES=1 (fix 224) 51.7 / 51.0 vs
      51.4 / 51.9; PS3_USLEEP_SPIN_US=100 (HighGraphics +3 ms CPU, fps the same).
    - Not done / next: 60 does not hold yet (~52 standing at a 74 C device). Windows, Linux and the Mac were not built
      with the shared runtime changes (descriptor layouts, rsx_dispatch, SPU channels, coherency, ppu_loader): build
      and play-test them before this goes to main. PGO profile: make a new one after these changes (docs/ANDROID.md).

241. **Updates recompile only what changed: staged recompile + byte-compare merge, update ZIP skips identical files
    (2026-12-12; GitHub #52 "support older game builds" -- zackcage6 has a very old install and says every update
    "recompiles the whole game").** Measured over the 18 release tags (git history, Windows build): 3 updates made
    every chunk recompile -- v2026.11.04 (an edit of `ppu_recomp.h`, which every chunk includes; only 4 chunks use it),
    v2026.11.11 (the DRAIN_TRAMPOLINE macro and `ppu_vmx.h`, a real codegen change, plus new directory-wide compile
    flags) and v2026.11.22 (a full RE-LIFT, because `lift_inputs()` hashes `tools/lift_spurs_jobs.py` and a refactor
    changed it; its output is the same) -- the other 15 touched 0-5 chunks. One full set of 129 chunks is ~91
    CPU-minutes (mean 42 s per chunk). A re-lift was always paid in full because `step_lift` deleted port/recompiled
    and wrote it again: ninja compares timestamps, so every file was "new" even when byte-identical. The same for a
    release ZIP: `update.py put()` rewrote every file, so all project/*.cpp recompiled on every ZIP update.
    - **step_lift** now lifts into `port/.stage`, applies lifted-code.patch there, and `patch_sync.merge_tree()`
      makes port/{out,recompiled,spu,spu_miss} equal to it, writing only the files whose BYTES differ (a changed
      file goes through a temporary name and gets a new timestamp; an identical one is not touched; a rerun after an
      interruption finishes the job). Nothing in port/ changes until the new code is complete. Cost: ~450 MB of
      disk while it runs. A re-lift still takes the lift's time (a minute or two) but compiles only what differs.
      Checked on the real US disc, the kit as a copy with port/ from before the Android merge and a mark of `ok`
      (a legacy install): "could not update in place" -> staged lift -> 1 file changed (spu_0010's spu_recomp.c,
      the one this release's lifted-code.patch changes), 179 unchanged, all 129 PPU chunks keep their timestamps.
      That also shows the lifter's output is byte-stable between runs.
    - **update.py put()** leaves a file alone when it already holds the same bytes ("N files changed, M already the
      same"). A git pull never had the problem.
    - **lift_inputs():** `patch_sync.SAME_OUTPUT_TOOLS` lists tool-script hashes whose output is identical, so an
      install made before v2026.11.22 is not re-lifted for the refactor of lift_spurs_jobs.py (the old and new script
      lift the USA disc's two SPURS jobs to identical files: `diff -r` clean). Add a hash only after the same check.
    - **The build says what it will compile, and warns when it is big** (`setup/build_plan.py`, `build.py show_plan`):
      after the CMake step and before the real run, a dry run lists the steps; the generated PPU files among them
      are counted and the time guessed from numbers measured on one PC (a PPU chunk 40 s of one core, an SPU image
      24 s, anything else 0.6 s, divided by the cores the build uses). A build under 6 minutes: one line ("this build
      compiles 3 of 128 game code files: about 2 minutes"). 6 minutes or more (by time, not file count: 20 chunks are
      50 s on 16 cores): "BIG BUILD: ..." with the time, why it happens, and that stopping is safe (ninja keeps what
      finished). No program built yet = "first build ... runs once" instead. Never stops or changes the build (any
      error is silent); `DS_BUILD_PLAN=0` turns it off. The Visual Studio path of build.py is now two runs of the
      same environment (CMake, then ninja) so the plan is the one the build follows, like the cross-compiling path
      already was. **Trap found by the review:** a plain `ninja -n` is useless in this project: the CMake globs its
      sources (CONFIGURE_DEPENDS), which adds an always-dirty "re-check the globs" step, and a dry run then stops after
      "Re-running CMake" without listing one compile. `ninja_plan_text()` runs the dry run on a COPY of build.ninja
      under another name (`ninja -f plan.ninja`: only the file it reads is ever regenerated), which walks the real
      graph; the copy is removed. Tests: `mac/tests/test_build_plan.py` (incl. a real CMake project with a glob).
    - Tests: `mac/tests/test_incremental_update.py` (26 with test_patch_sync): merge_tree on fixture trees (equal files
      keep their timestamp, changed ones are replaced, new / removed / file<->folder, a crash halfway then a rerun,
      a 25-trial differential against a fresh copy, Windows "busy" retries), same_inputs, update.put and an install() of a fake release ZIP.
      An independent review found and these fixed: no retry on a busy file, a leftover `.stage` not noticed as an
      unfinished lift, a file/folder swap, and macOS letter-case names in the removal pass.
    - **Not changed, and why:** PLAY.bat's stale check (it ignores the Asia / Japan 1.04 patches) and Windows git
      detection stay as they are. The first update of a pre-2026-11-11 install still compiles every chunk once: the
      generated code itself differs from today's (the macro, ppu_vmx.h, the flags). Rule for the future: do not put
      new code in `ppu_recomp.h`, `ppu_vmx.h` or the per-chunk macros, nor change directory-wide compile flags,
      without saying the release recompiles everything. Not run on Windows (the timings above are Linux).

242. **Nothing installed, portable tools only, and a cleanup that keeps the compiler (2026-12-15, the user: "for
    dependencies, we shouldnt install them and instead use portable versions for the setup process and then
    delete them after in the cleanup" + "keep the compiler, delete everything else").** Audit first (every install
    or offer of one, every download, what incremental updates read: fix 241's state), then:
    - **Windows, no installs left:** SETUP.bat's winget offers for Python / Git, build.py's winget for the VS 2022
      Build Tools and LLVM, setup.py's winget VCRedist and its elevated `vc_redist.x64.exe` (UAC) are gone. A
      failed portable download now says so and stops; a "no" to the portable compiler says what to install
      yourself. `.venv` is always made from the portable Python in deps\python (fix 98: a system Python as its base
      breaks when it is uninstalled); an installed Git is still used, and BUILD.bat fetches the pinned MinGit again
      when that Git has gone since (every update re-applies patches with git apply). pip never caches
      (`PIP_NO_CACHE_DIR=1`, `--no-cache-dir`): nothing lands in %LOCALAPPDATA%\pip.
    - **The Visual C++ runtime without installing it:** xwin.exe (Rust/MSVC) needs only VCRUNTIME140.dll; the
      python.org build ships Microsoft's redistributable vcruntime140.dll + vcruntime140_1.dll, and
      `build.xwin_vcruntime()` copies them next to *our* deps\xwin-bin\xwin.exe (Windows loads a program's own
      folder first). RPCS3 (also MSVCP140 14.40+) is offered only on a PC that already has the runtime; fix 97's
      key route is the normal one, and decrypting by hand stays.
    - **setup/cleanup.py**, run at the end of setup.py, after every whole build (build.py main: BUILD.bat, so every
      launcher update), after linux/native/build.sh's and mac/rebuild.sh's build step, and at every normal end of
      android/setup.sh (`--android`). Deletes, each only once its step is done: deps\rpcs3 + 7zr.exe (EBOOT.elf
      there), deps\xwin-bin (deps\xwin\.ds_done; download_xwin fetches it again if deps\xwin is ever lost),
      xwin-cache, *.part / *.download / *.7z, update.zip, vc_redist, pip-cache, updates\*.pkg (1.04 installed per
      game\.update), port\.stage + port\game (the lift's copy of EBOOT.ELF: nothing reads it) once port\.lifted
      exists, `*.old` next to a kit file (update.py's put()), and the PS3 key file at fetch_keys' default place
      (fetched again when an update needs it; a DES_SELF_KEYS file is never touched). Keeps the compiler (deps\llvm,
      deps\xwin, deps\.portable_compiler, the NDK), deps\python + .venv (cmake/ninja/cryptography/Pillow; BUILD,
      PLAY and the launcher run it), git (deps\mingit, deps\portablegit: ~60 MB vs a 40 MB download per update),
      deps\ps3recomp with .git (sync_runtime needs rev-parse/ls-tree/checkout), game\ and all of port\ (recompiled
      code + build_opt objects: an update compiles only what changed). Links/junctions are removed, never
      followed; read-only files are made writable first; a file in use is left and counted. One summary line, e.g.
      "cleanup: freed 120.3 MB (9 setup-only items); kept LLVM, the Microsoft CRT + SDK (the compiler) and what
      updates need". Opt-out: `DS_KEEP_SETUP_TOOLS=1` or `"keep_setup_tools": true` in setup\local_config.json;
      `setup\cleanup.py --dry-run` lists what would go.
    - **Android:** ANDROID_HOME defaults to deps/android/sdk (JDK, prefix-arm64, src beside it) and
      GRADLE_USER_HOME to deps/android/gradle; an SDK an earlier setup made in Android Studio's place with the
      tested NDK, or one named with ANDROID_HOME, is used as it is and never cleaned. The JDK is a pinned Temurin
      17.0.21.1+2 (adoptium's sha256 per host; was "latest", unchecked), the command-line tools are checked against
      the sha1 in Google's repository2-3.xml. .venv is appended to PATH, so the SDK's cmake;3.22.1 is no longer
      fetched. ANDROID.bat: no winget; without Git for Windows, PortableGit 2.56.0.4 (pinned sha256) into
      deps\portablegit via `fetch.ps1 -Sfx` (the 7-Zip SFX unpacks into <dest>.part; .NET Process.Start, since
      Start-Process -FilePath is a wildcard pattern). Cleanup --android: sdkmanager (once the NDK, build-tools 34 +
      35 and android-35 are there), src/ (once the prefix is built), Gradle's zip (its .ok mark stays, so the
      wrapper never needs it), SDK .temp, android/app/build but the APK, jniLibs, .gradle. Kept: NDK, adb,
      build-tools, platform, JDK, Gradle + caches (the APK is rebuilt offline after an update), prefix-arm64,
      port/build_android.
    - **Native Linux:** linux/native/get_python.sh = python-build-standalone 3.13.18 (20261124, sha256 pinned,
      x86_64 + aarch64, has Tk) into deps/python, used by install.sh instead of pkexec-installing python3-tk and by
      build.sh's venv step when there is no Python 3.10+ with venv. CMake + Ninja from .venv. **Still from the
      distribution (asked, one pkexec):** clang, lld, SDL2, glslang, SPIRV-Tools, the Vulkan headers, FFmpeg and
      git -- the compiler and the libraries the native exe links and loads at run time. The portable route there
      (LLVM's release tarball + those libraries built from source into deps/prefix) is the next step; the AppImage
      kit is already fully portable. SteamOS keeps its distrobox (user-level, the compiler).
    - **macOS:** CMake + Ninja leave BREW_NEEDS (.venv has them; rebuild.sh appends .venv/bin). Xcode's command-line
      tools stay (the compiler and the only licensed macOS SDK). **Still Homebrew:** sdl2, glslang, spirv-cross,
      ffmpeg (linked / loaded at run time) and python@3.12; replacing them (SDL2.framework, glslang + spirv-cross
      built static into deps/prefix, python-build-standalone) needs a Mac to build and test.
    - Not changed: the Android build keeps -g (port/build_android ~5.8 GB, mostly debug info; -g0 would be ~1 GB
      but forces one full rebuild and loses ndk-stack symbols) -- left for the user to decide.
    - Tests: mac/tests/test_cleanup.py (17, a fake install tree: keep/delete lists, unfinished steps keep their
      tools, dry run, opt-outs, read-only files, a junction out of the folder not followed, a file in use, the
      Android rules, an SDK outside the folder untouched, the command line) and mac/tests/test_portable_setup.py
      (15: no installer in anything a Windows player runs, pip without a cache, .venv from the portable Python,
      tools() and vc_runtime_ok install nothing, xwin_vcruntime, the cleanup call sites, Linux / Mac lists).
      fetch.ps1 -Sfx checked with a fake self-extractor from a file:// URL in a folder "kit [BLUS-30443] Demon's"
      (good one unpacked, wrong checksum refused, nothing left behind); the zip path again. **Not run:** a real
      SETUP / BUILD / ANDROID.bat end to end (this PC must not run full builds; Windows Sandbox is the place: a
      clean Windows without the VC++ runtime checks xwin.exe with the app-local DLL, and the real PortableGit SFX),
      native Linux's get_python.sh and install.sh, the Mac changes (the Rust test brew_formulas was edited, not
      compiled).
    - Review follow-up: updates\*.pkg only when its name has the title ID game\.update names (a player's other
      .pkg stays); no `launcher.ini.old` (update.py never writes launcher.ini: a backup is the player's); top-level
      skipped folders matched in any letter case (Mods = mods on Windows); junctions are found by their reparse
      tag, so the *.old walk never enters one even on a .venv older than Python 3.12 (os.walk follows junctions
      there and os.path.isjunction does not exist). +2 tests (19).

243. **The Mac launcher (mac/launcher, erikomis's Tauri app) on Linux and Windows too (2026-12-04, RTX 3070 PC; user:
    "have you seen the mac launcher? ours needs to look like it" -> "port the Mac app").** src-tauri/src/platform.rs
    holds what differs per system (build folder, game file, play / install / rebuild script, data folder, how a
    script starts); lib.rs goes through it: Linux runs linux/native/play.sh and linux/native/build.sh
    (install_linux.sh clones the sources first, like install.zsh), Windows PLAY.bat (DES_LAUNCHER=1),
    SETUP.bat (DS_ASSUME_YES, DS_INSTALL_HERE, the image / key / update as its arguments) and BUILD.bat; Windows'
    "=== [n/6]" lines are turned into the "==> <step>" lines the progress bar follows. Window mode on Linux /
    Windows is DES_FULLSCREEN (the scripts'); Windows' tasklist and PowerShell for "is the game running" and the
    free space; reveal / open with xdg-open or explorer /select; FFmpeg found as libavcodec.so / avcodec*.dll.
    The launcher also looks in its own folder and those above it and follows Windows SETUP's MOVED_TO.txt.
    - All four discs are accepted (game files, saves): BLUS30443, BLES00932, BCAS20071, BCJS30022.
    - Game > Play mode: game copy (PC Remaster, your models, boss rush + souls), co-op Host / Join (join code
      from the LAN address, the game's own 256 words), god, easy, OmniRoll, mana regeneration: the variables the
      Windows and Linux launchers set.
    - Mac-only rows are data-os="macos"; i18n forOs swaps "Finder", "the Mac", mac/play.sh ... per system.
    - Checked on the 3070 (Linux): cargo test 76/76, tsc, the app in a virtual display (Home, Graphics, Game,
      Advanced), Play from the app (--play) started the native build (Asia 1.00 copy) at 60 fps through
      linux/native/play.sh with its mods step, a release .deb (4 MB). Windows: cargo check for
      x86_64-pc-windows-gnu clean; not run on Windows (no Windows here). Not done: Steam shortcuts and the play
      shortcut on Linux / Windows (hidden there), the internet join code (UPnP; the LAN one only), the Proton
      route on Linux (linux/play.sh), and shipping the app in place of DemonsSoulsLauncher.exe / launcher.py.

244. **Setup and updates for the launcher's GUI: setup/run.py + progress protocol v1 (2026-12-15; the user: setup
    and updates must be a proper GUI, no terminal window; gui_design.md revision 2, Phase 1 backend).** The
    contract is docs/LAUNCHER.md. What the backend does now:
    - **setup/progress.py:** `@@DS {json}` events on stdout with DS_PROGRESS=jsonl (always also
      logs/setup_events.jsonl): hello, plan, step, progress, download, buildplan, msg, error, cleanup, update,
      status, moved, done. Error codes with English hints; exceptions and tool output mapped to them (ENOSPC /
      LNK1180 -> disk_space, winerror 4551/1260 -> app_control, SSL -> tls, URLError -> network + host, a held
      rename -> file_in_use, a just-written exe gone -> quarantined). Text mode prints exactly what it did.
    - **setup/run.py** (check, install, build, update, status, cleanup): the supervisor takes logs/setup.lock,
      refuses while this kit's game runs, runs the launcher's install checks before any download (path
      characters `[ ] & % !`, UNC, writable, image, need_gb, the licence), makes .venv, then runs the op in a
      worker under .venv's Python, forwarding its output (split on \n and \r) and logging the text. Exactly one
      done; a dead worker gets crashed + done. `update --install` never builds (the new build.py runs in a new
      process: patches via `build.py --sync-only`, then the launcher starts `build`). `--dry-run` for every op.
      SETUP.bat / BUILD.bat call it in text mode, so they take the lock too.
    - **No prompts under DS_GUI=1:** every ask() is an option (`--target`, `--update yes|no`, the key in
      DS_DISC_KEY, the keys download listed on Ready, the portable compiler always) or an error code.
      Microsoft's licence: `--accept-microsoft-license` -> `xwin --accept-license`; without it `licence_needed`
      before the first byte of LLVM. xwin's VCRUNTIME140.dll stays app-local from the portable Python (check
      reports `vcruntime: system|python|missing`; still unverified against the real nuget package).
    - **setup/deps.json** pins Python, MinGit, PortableGit, LLVM, xwin and need_gb; fetch.ps1 `-Dep`, build.py,
      setup.py and the AppImage script read it (the launcher will too). setup/dl.py: .part + Range resume, 3
      tries, sha256, download events, Cancel.
    - **PLAY.bat:** `DES_BUILD_CHECKED=1` skips :stale (the launcher decided); a live setup.lock stops it.
    - **Launcher step (C16):** install and update --install fetch the newest release's
      DemonsSoulsLauncher-Windows.exe (digest) into git clones too; `DES_KEEP_LAUNCHER=1` opts out. The game
      build copies the classic launcher as DemonsSoulsLauncher-classic.exe and never over a Tauri exe (R1).
    - **cleanup:** the cleanup event (deleted + kept, sizes, reasons), `--deep`, unfinished downloads only without
      another live lock, CMake's CompilerId scratch, the keys file the setup recorded.
    - Tests: setup/tests (progress emitter + error mapping, dl against a local HTTP server, runstate, run.py in
      fake kits, no prompts under DS_GUI=1, deps.json + fetch.ps1 -Dep, the PLAY.bat parts in a cut-out harness,
      copy_to_root.cmake). **Not run:** a real install / build / update through run.py (no full builds on this
      PC; the Windows Sandbox test of design step 22 is next), and the launcher side (another workflow).

245. **Havok's SPU ticket lock sleeps instead of spinning (2026-12-15, Android, Snapdragon 8 Gen 2; draft):**
    - Measured (simpleperf, walking Boletaria 1-1 up the stairs to the portcullis): the worst frames (75-106 ms) are the
      "spu job" threads spinning. In those frames spu_coh_reserve_fast 55% of a core, spu_wrch_mfc_getllar 48%, image 9
      func 0xB68C 35%, image 7 func 0x11E0C 21%, spu_ls_read128 8% (normal frames \~2 / 2 / 0.5 / 0.3%); image 6
      0x17A0C 1.5%.
    - What it is (agent survey, read-only, checked by hand): images 6 / 7 / 8 / 9 (hkpIntegrate / hkpCollide /
      hkpCollisionQuery / hkaSpu) link the same Havok SPU runtime, whose job-queue lock (the queue whose semaphore at
      +0x74 is fix 144's) is a 16/16 ticket lock: one big-endian word, now_serving in the high halfword, next_ticket in
      the low one. Take a ticket with a GETLLAR / PUTLLC CAS, then wait: GETLLAR, rdch MFC_RdAtomicStat, compare
      now_serving with my ticket (r14), loop -- a pure GETLLAR poll, no event wait (image 6 0x17A0C, 7 0x11E0C,
      8 0x1412C, 9 0xB68C, identical code). Release = PUTLLC with now_serving + 1. On a PS3 the spin costs nothing;
      here each waiter is a host thread that takes a core from the lock holder (8 cores, held by heat), and a ticket
      lock is the worst lock under preemption: a descheduled next ticket blocks everyone behind it, so waits convoy.
      No other pure GETLLAR poll in the 12 images + 2 job images (the rest are PUTLLC retry loops, one-pass
      "until RdAtomicStat & 4" loops, or fix 144 / 145 sites).
    - Fix (runtime/spu/spu_channels.c spu_getllar_poll_wait, called on the not-equal back edge of the four loops via
      lifted-code.patch, before the goto): it never touches guest state -- it returns and the guest re-runs its GETLLAR
      and compare. Per host thread it tracks one wait episode (same context, line and ticket, back edges under 1 ms
      apart). The first SPU_POLL_SPIN_US (20) of an episode it returns at once (plain spin, no wake latency on a short
      hold); the waiter whose ticket is next (ticket - now_serving == 1, read from the GETLLAR copy) spins
      SPU_POLL_SPIN_NEXT_US (100) from the moment it became next, so most hand-offs need no wake. After that each back
      edge sleeps on lr_seq until its place in the queue changes in a way that matters: now_serving reaches its
      ticket, it becomes next from further back, or the distance grows (a lock word a ticket lock cannot produce:
      re-initialised, line reused); 1 ms re-poll and 16 ms cap (SPU_LR_WAIT_POLL_MS / _MAX_MS). A distance of 0 or
      >= 64 in the GETLLAR copy (not the lock assumed) never sleeps. Off under SPU_LOCKSTEP.
    - The wake: the first draft slept as a reservation holder (lr_waiting = 1, fix 145's predicate), so every write to
      the line woke every sleeper -- three per lock cycle (take-ticket CAS, the acquirer's PUTLLC right after the loop,
      the release), each a futex wake per sleeper made inside spu_coh_notify_walk under the global lock-line lock,
      and nearly all for waiters that then sleep again (review). Now the waiter keeps lr_waiting = 0 and adds a
      spu_coh_watch on the line for the sleep (fix 90's WAIT_SIGNAL hook, run under the lock-line lock after every
      coherent write); its callback reads the live now_serving and bumps lr_seq / wakes only by the rule above. A
      release wakes at most the new owner and the new next; take-ticket and post-acquire writes wake nobody. Lost-wake
      proof: the watch is added under the lock-line lock, which every writer holds while it stores and runs the
      watches; a write before the add is seen by the predicate (read after it), a write after it runs the callback,
      which bumps lr_seq after the store, and the waiter reads lr_seq before the predicate. Cost: two lock-line
      acquisitions per sleep (add / remove). Its first write still ends the sleeper's reservation through the holder
      walk, as for any holder (a condvar broadcast, no lr_seq wake).
    - Switches: SPU_POLL_WAIT=1 on / =0 old spin; unset = on on Android only (image 9 included there: its spin is the
      largest share of the bad frames on the phone, so spinning already costs HighGraphics' critical path), opt-in on
      Windows / Linux / Mac until a desktop A/B exists -- fixes 144 and 145 are the argument: sleeping cost fps where
      the spinners had spare cores (GitHub #59, Latria on a 5800X 63.7 -> 59.3 with fix 145 always on), and fix 144
      keeps image 9 opt-in because HighGraphics waits on it every frame. On a desktop test try SPU_POLL_WAIT=1 with
      and without SPU_POLL_WAIT_SKIP=9. SPU_POLL_WAIT_SKIP=9
      (or "6,9", ...) leaves those images spinning; SPU_POLL_SPIN_US / SPU_POLL_SPIN_NEXT_US. Stats with
      SPU_LR_WAIT_STATS=1: "[lr-wait] poll img6..9" lines every 5 s (waits = sleeps + episodes that ended inside the
      spin, the latter counted when that thread's next episode starts; how they ended, length histogram, wake
      latency). Startup line "[poll-wait] fix 245 on: ...".
    - Known costs: the one or two wakes per release still run under the lock-line lock (spu_coh_watch callbacks
      run there), and off-Windows WaitOnAddress is win32_compat.c's condvar parking lot, so a wake is a futex round
      trip, possibly onto a little core. Moving every spu_ch_wake / watch wake out of the lock (collect, wake after
      unlock) would help fixes 144 / 145 too, but transient stack contexts (spu_coh_unregister) make a wake after
      unlock a use-after-free risk: not done. Watch SPU_COH_STATS=1 and the "[lr-wait] poll" notify counts.
    - Patches: the four hunks are in lifted-code.patch and, folder renamed only (the SPU images are byte-identical),
      in lifted-code-eu / -asia / -asia104 / -japan / -japan104.patch, each checked with git apply -R / --check on
      copies of the four lifted files. The region patches' sha256 header lines were already behind lifted-code.patch
      and were not touched (port_patch_eu.py --check still says stale). ps3recomp-local.patch: only its
      spu_channels.c section regenerated (git diff --abbrev=7 under core.autocrlf=true); the whole patch applies to a
      clean ps3recomp HEAD and gives the same spu_channels.c. NDK clang -fsyntax-only clean on spu_channels.c and the
      four images; clang-cl (Windows) not checked.
    - Result (AYN Thor, Boletaria stairs walk, 3 runs off / 3 on): frames >= 60 ms per run 4.0 -> 2.3, >= 80 ms 3.3 -> 2.0,
      >= 40 ms 12.7 -> 10.0, mean fps unchanged (57.3 / 56.7). Small sample; the on runs started hotter. The 200+ ms
      hitch at the Boletaria arrival (texture uploads) is there with and without it. Windows unmeasured (off there).
    - Desktop Linux (not tested, nowhere to run it): the renderer half of fix 240 is off there
      (DES_DESKTOP_LINUX in rsx_draw_engine.h: plain uniform buffers, no descriptor set cache, constants
      copied at bind time, full constant copy per draw), as are hidden symbols, the SetEvent skip and the
      lock slow-path attribute. Shared SPU / PPU changes that Windows runs stay on. Android, Windows and
      macOS code is unchanged (preprocessor comparison).

246. **Setup and updates in the Tauri launcher's window on Windows (2026-12-15; gui_design.md Phase 1, the
    launcher half of fix 244).** mac/launcher is now the Windows launcher too: DemonsSoulsLauncher.exe = Tauri,
    DemonsSoulsLauncher-classic.exe = project/launcher (every option, and the fallback without WebView2).
    - **Rust:** proto.rs (protocol v1 reader: split on \n and \r, `@@DS` events, text pass-through); runner.rs
      (`deps\python\tools\python.exe -I -X utf8 -u setup\run.py <op> ... --progress jsonl`, no window, stdin
      null, in a job object with KILL_ON_JOB_CLOSE + BELOW_NORMAL priority, keep-awake via
      SetThreadExecutionState while it runs, cancel = logs/cancel.request then terminate after 15 s);
      bootstrap.rs (Python + MinGit from setup/deps.json with ureq + native-tls = the system root store,
      HTTPS_PROXY / WinINET proxy, .download Range resume, 3 tries, sha256, zip into .part; no PowerShell);
      paths.rs (the folder checks of 3.1: `[ ] & % !`, UNC, writable probe, need_gb, non-ASCII, >100 chars
      without LongPathsEnabled, OneDrive; the default folder); setup.rs (the commands; a typed disc key only in
      DS_DISC_KEY); setup_report.rs (Copy / Save report, redacted: `<install>` `<image>` `<home>` `<user>`, 8.3
      names, disc-key-shaped tokens); launcher_ini.rs (launcher.ini shared with the classic: every key to
      Play's environment as launcher.cpp game_env, the language via translations.py list, only changed keys
      written back); single instance; WebView2 registry check + message box before the window; the `.old`
      exe deleted at start; closing during a run asks (Stop and close / Keep running). free_gb no longer starts
      PowerShell (GetDiskFreeSpaceExW).
    - **Screens (src/setup):** model.ts is a pure reducer over the events (tests with fixtures made from the
      backend's dry runs); Welcome / folder, disc (run.py check, key field only when needed, update 1.04
      switch, space), Ready (downloads with hosts, licence tick, time estimate, jobs, low priority), Progress
      (plan rows, sub-bars, download rates, build plan line, weighted bar + ETA, percent in the title, log
      drawer), Error (headline per code in en + pt-BR, Try again, Change, Copy / Save report), Finished +
      cleanup summary/table, Resume from setup_state.json + setup_events.jsonl, the lock, Update (update
      --install -> build --plan-only -> plan card -> build, three processes; refused while the game runs), Play's
      stale card (Rebuild now / Play the old build / Cancel) and PLAY.bat with DES_LAUNCHER=1 +
      DES_BUILD_CHECKED=1. Advanced: Install / repair, Check for updates, Remove everything but the game
      (cleanup --deep), More settings (classic window). Updates are checked at start and every 6 h through
      `run.py update --check` (git clones too).
    - **CI (release.yml):** launcher-windows job (tsc, vitest, cargo test, check_bundle's and the fake backend's
      tests, the tag stamped into the version, `tauri build --no-bundle` with the static CRT from
      src-tauri/.cargo/config.toml, dumpbin: no VCRUNTIME/MSVCP, the WebView2 mark copy_to_root.cmake needs);
      the Windows ZIP carries both exes; DemonsSoulsLauncher-Windows.exe is attached. check_bundle.py: bare
      files, AppImages, `--max-mb`. The NSIS WebView2 bootstrapper is gone (a system install).
    - **Dev:** `DS_BACKEND_CMD='["python","<repo>/mac/launcher/tests/fake_backend.py","--delay","300"]'` makes a
      debug build replay src/setup/fixtures instead of running setup (DS_FAKE_INSTALL=network_error etc.).
    - The Tauri exe still imports the Universal CRT (api-ms-win-crt-*, part of Windows 10/11) even with
      crt-static; the classic keeps the stricter check.
    - **Not done yet:** the Windows Sandbox test (design step 22) and a real install on the 3070 PC; a
      screenshot pass of every screen in `tauri dev`; the Rust disc reader, Linux/macOS (Phase 3).

247. **One-click install: the launcher's Install page, the '@@' progress protocol, and an offer to delete the disc image
    afterwards (2026-12-13; the user wants a cleaner install in the style of the inFAMOUS 2 PS3 recomp projects: few
    installed dependencies, pick your game, press Install, one progress bar, play; and the installed-from disc image
    deletable once nothing needs it). Branch `one-click-install`, from `incremental-updates`. Everything Windows is
    written and type-checked, NOT run (see "Not verified").**
    - **What the player sees (Windows).** `DemonsSoulsLauncher.exe` in a folder with nothing installed opens the Install
      page; an installed folder opens the normal window. Pages: Welcome (sizes, time, the list of downloads) -> Your disc
      (Browse / Folder / drag and drop; `steps.py probe` says the region, title id, encrypted or not, a `.dkey` found next
      to it; a key field only when it is needed; the Asia / Japan update 1.04 box, on) -> Where and license (the kit
      folder, free space, the Microsoft license box; Install stays disabled until ticked) -> Progress (one weighted bar,
      "Recompiling the game code, 5 of 8", time left, a details log) -> Ready (Play, and the delete offer) or Error (the
      step, the end of the log, Retry, Open log folder, Copy report with the user name scrubbed). A PARTIAL install shows
      "Continue installing" and a link to the normal launcher (a build made another way must never be trapped).
    - **How it runs.** `setup\bootstrap.bat` (the head of SETUP.bat without a console: portable Python, MinGit, `.venv`,
      requirements; asks nothing; its own lines are '@@') then `.venv\Scripts\python.exe setup\steps.py install ...`,
      each hidden (`CREATE_NO_WINDOW`), in a Job object (`KILL_ON_JOB_CLOSE`: Cancel ends ninja, clang and xwin too),
      stdin = NUL, stdout + stderr one UTF-8 pipe split on CR and LF (ninja redraws with a bare CR). The disc path goes
      in the command line (quoted by `quote_arg`), never through cmd, so `&`, `%`, spaces are safe.
    - **The '@@' protocol** (`setup/progress.py`; only when `DS_PROGRESS=1`, so every console, Linux and Mac flow is byte
      for byte what it was; tests assert that). One line each, UTF-8, flushed: `@@progress <step> <pct|-1> <text>`,
      `@@step <step> start|done|skip <secs>`, `@@need <image|key|license|confirm|input|disk> <text>` (then exit 10),
      `@@error <step> <code> <text>` (then non-zero), `@@done <state> <text>`. Anything else is log. A line that is not a
      well-formed record is log (progress outside -1..100, an unknown step state, a missing field). Under DS_PROGRESS
      `setup.ask()` never reads stdin: `[Y/n]` takes yes, anything else is an `@@need` and exit 10, and running `install`
      again with the answer resumes (`--key`, `--accept-license`, `--continue-anyway`). Golden vectors:
      `mac/tests/progress_vectors.txt`, read by the Python test AND the C++ test.
    - **Steps and weights** (`steps.py STEPS`): boot 3, game 12, decrypt 2, toolkit 3, lift 15, sdk 12, build 52,
      verify 1. THEY ARE GUESSES (the Linux installer used lift 13, build 70): the log of a real install has the
      `@@step ... done <secs>` lines (`logs\install_last.txt`) to calibrate them. skip vs done is told from setup.py's own
      "already ..." lines (`SKIP_LINES` / `WORK_LINES`), so setup.py needed no return values.
    - **Hooks in the existing code** (all silent without the flag): `setup.step()` / `fail()` / `ask()`, the extraction's
      per-percent progress (`iso_extract.extract(on_progress=...)`), `build.run_quiet` (the ninja `[n/N]` lines as percent;
      the CR-redrawn line is dropped under the flag), the LLVM download's percent, a few `@@progress lift` marks, no browser
      for the disc key. `disc_key()` keeps returning the key; `disc_key_ex()` also returns the key FILE that matched (not
      "any .dkey in the folder": the manifest and the offer only ever name that one).
    - **The install manifest** `game/.install_manifest.json` (schema 1; `game/.extracted` is untouched, and so is its early
      return: the Mac launcher reads it). Phase A (end of the game step, also `mac/setup_steps.py`): `source` {kind iso |
      zip | folder, path, realpath, size, mtime_ns, dev, ino, deleted, for a zip `zip_member` / `zip_member_size` /
      `zip_other_members`, `stream_sha256` + `stream_bytes_hashed` (sha256 of the image bytes read during the extraction, at
      no extra IO; PARTIAL identity: the extraction stops after the last file it takes, `stream_complete` is false)},
      `sidecars` [{role dkey, path, size, mtime_ns}] (only the matched key), `disc` {file_count, total_bytes}, `region`,
      `title_id`, `id` (the token the offer must present). Phase B `final` (once, at the end: setup.finish_record, or the
      first `steps.py verify`): {files {relpath: size} of the disc tree, eboot_bin / eboot_elf sha256 and whether they are the
      tested ones, `update` (game/.update), `lifted`, `exe`}. `verified` {ok, manifest_id, problems} from `steps.py verify`.
    - **The extraction check (a bug fixed on the way).** Before, only "EBOOT.BIN exists" was checked, and `.extracted` was
      written after it, so an interrupted or truncated extraction was never repeated. Now `disc_cleanup.check_extracted`
      compares the extracted tree with the disc listing (a multiset of file sizes: names differ until udf_rename) BEFORE the
      marker is written; a failure leaves no marker, so the next run extracts again. `copy_folder_dump` also makes again a
      copy cut short (it skipped any existing file).
    - **"Nothing needs the image" is proved, not assumed.** `steps.py verify` runs game / decrypt / toolkit / lift as the
      no-ops they are with `DS_IMAGE_FORBIDDEN=1` (`get_image()` and `iso_extract.open_image()` raise), the update download
      off, cfg `image` removed; every step must print its "already ..." line, the trees (game/, port/recompiled, spu, game,
      deps/ps3recomp) must be unchanged and the finished game/ must match phase B. Any failure = no offer.
    - **`setup/disc_cleanup.py`** (stdlib + ctypes): `delete_eligible()` is a pure function. It refuses: no manifest, not
      verified (for THIS manifest id), already deleted, a folder dump or other kind, a wrong extension, the file gone,
      a symlink / junction / reparse point, size or mtime changed, another file (device+inode, realpath), inside the kit,
      a drive root, locked (Windows: open with no sharing fails), mounted (Linux: a loop device's backing file), a network
      or read-only place. `launcher_install.h` mirrors it; `mac/tests/eligibility_vectors.txt` (generated by the Python
      test, `--regen-vectors`) is read by both. CLI: `status` (JSON: eligible, reasons, the offer text) and `trash --token
      <id> [--with-key] [--allow-permanent]`. The target is always the recorded path, re-checked at the moment of acting.
      Texts are from iso-lifecycle: "Free up 8.0 GB: delete your disc image?", what is lost (installing again needs the
      image and, for Redump, its key), Keep default, no auto-dismiss. A Redump zip: the whole zip, with the number of
      other members. The `.dkey` is a separate unchecked box. The update `.pkg` and everything else: never touched.
    - **Trash.** Linux: `gio trash`, `trash-put`, `kioclient5`, then a built-in freedesktop.org implementation (info file
      + rename, never a copy across file systems; a mount with no trash is refused with the path, never `os.remove`).
      Windows: `SHFileOperationW` `FO_DELETE`, `FOF_ALLOWUNDO | FOF_WANTNUKEWARNING` (no NOCONFIRMATION). Windows deletes a
      file bigger than the bin's limit for good, so `recycle_decision()` checks drive type and the volume's BitBucket
      MaxCapacity first (default guess `RECYCLE_DEFAULT_FRACTION` = 5 % of the volume); when the bin cannot take it the CLI
      exits 11 and the launcher asks a SECOND, explicit question ("Delete it permanently?", default No); only then
      `DeleteFileW`. After success: `source.deleted` {when, how}, cfg `image` cleared. **`game/.extracted` is not
      rewritten** (the hard rule), so the Mac launcher would still show the old path: cosmetic, to fix in lib.rs later.
    - **Defaults taken for the open questions** (each is one constant / setting, change them there): Recycle Bin by default
      with the quota pre-check and a second confirmation only for a permanent delete; the VC runtime install with its UAC
      prompt stays (announced on the Welcome page); the Microsoft license is an in-UI checkbox (wording and the fwlink on
      the page, acceptance date in `local_config.json` `xwin_license_accepted` and launcher.ini) mapped to
      `DS_XWIN_ACCEPT=1` -> `xwin --accept-license` (**UNVERIFIED against xwin 0.10.0**: no xwin binary here; if 0.10
      rejects the flag the install fails with xwin's own message, and `SETUP.bat` still asks interactively as before);
      Git and the venv are not removed; a folder dump is not offered; Sony's update is on by default only where it is
      already (Asia / Japan) and skippable offline; Windows defaults to the portable compiler (`DS_XWIN=1`, one answer
      instead of the Visual Studio question; `--use-vs` keeps the old behaviour).
    - **One disk figure.** `NEED_GB` was 14 (setup.py) and 30 (linux installer). Measured on a finished native Linux tree:
      game 8.0 GB, recompiled code 0.45, one build 0.9-1.4, `.venv` 0.2; plus LLVM 0.25 and the SDK 0.7 on Windows =
      about 11 GB done, about 14 at the peak (the SDK's packages while it unpacks, the lift's stage). 14 everywhere
      (`steps.NEED_GB`, `launcher_install.h`, installer.py), +8 for a SteamOS container, -8 when game/ is extracted.
      The Windows tree was NOT measured.
    - **Linux** (`linux/native/installer.py`, Tk): `DS_PROGRESS=1` and `DS_NATIVE=1` in the build environment, the bar follows
      the game step's '@@progress' lines, `@@error` text is shown, a Copy report button, `NEED_GB` 14 (+8 container), and
      after success `steps.py verify` then `disc_cleanup.py status` -> the offer (Keep default; trash only). Tk could not be
      shown on this headless machine: the code is syntax-checked and its logic is the tested disc_cleanup.py.
    - **Files.** New: `setup/progress.py`, `setup/steps.py`, `setup/disc_cleanup.py`, `setup/bootstrap.bat`,
      `project/launcher/launcher_install.h`, `mac/tests/{progress_vectors.txt,eligibility_vectors.txt,ds_fixtures.py,
      test_progress.py,test_disc_cleanup.py,test_steps.py,test_launcher_install.cpp}`. Changed: `setup/setup.py`,
      `setup/build.py`, `tools/iso_extract.py` (listing, zip_info, HashingReader, on_progress, DS_IMAGE_FORBIDDEN, closes
      the image), `mac/setup_steps.py`, `linux/native/installer.py`, `project/launcher/launcher.cpp` + CMakeLists (ole32,
      uuid), `mac/tests/CMakeLists.txt`, README.
    - **Verified (Linux, this machine):** `python3 -m unittest` on test_progress (9), test_disc_cleanup (36), test_steps
      (32) + the existing test_play (4), test_patch_sync (3), test_incremental_update (27), test_build_plan (22), all
      pass; `test_launcher_install.cpp` compiles with `c++ -std=c++17 -Wall -Wextra -Wpedantic` and with clang + ASan/UBSan and
      passes (it reads the same two golden vector files). The tests use a synthetic ISO 9660 image built in the test
      (3 files + PS3_UPDATE), a zip of it, a folder dump, and a fake kit in a temp dir; nothing touches a real image or
      game/. `steps.py probe` was also run (read-only) on the real USA Redump zip: region US, encrypted, 0.27 s. The Win32
      block of launcher.cpp was type-checked with `clang++ -fsyntax-only` against a hand-written stand-in for the Windows
      headers (catches typos and signatures I wrote, not what the real SDK says).
    - **NOT verified (everything Windows):** the launcher.cpp Install page was never compiled with the real SDK or run
      (layout at 1366x768, the owner-drawn bar, IFileOpenDialog, drag and drop, the Job object cancel, CR splitting from a
      real ninja); `bootstrap.bat` and the whole chain from a bare ZIP; `xwin --accept-license`; the VC runtime path;
      SHFileOperationW with the Recycle Bin and the quota rule (a guess); Smart App Control / antivirus / offline behaviour;
      the manifest's `stream_sha256` cost on a slow PC (it is ~15-25 s of CPU on 8 GB here, `DS_NO_STREAM_HASH=1` turns it
      off); the weights; whether an interrupted extraction restarts cleanly on a real image (the new check makes it
      restart, tested on a synthetic one); the Tk offer. `PKG` sources are recognised and refused ("not supported yet"):
      a PKG installer does not exist. Installs from before this change have no manifest: no offer.
    - **Merged with the Tauri window (fixes 243-246; 2026-12-16; the user: "merge the 980 work and keep the new
      launcher").** The classic launcher's Install page described above is NOT in this tree, nor are `setup/steps.py`,
      `setup/bootstrap.bat`, `project/launcher/launcher_install.h`, the '@@' protocol and their tests: the setup window
      and `run.py`'s protocol v1 (docs/LAUNCHER.md) do that job. Kept from this entry: the install manifest, the
      extraction check, `disc_cleanup.py` (which now holds the proof itself: `disc_cleanup.py verify`), and the delete
      offer, now on the setup window's finished screen (`run.py image`, en + pt-BR) and in the Linux installer.
      The offer in the window has not been run against a real install.

248. **True 4:3: the game itself renders the world for the wanted shape (`DES_SCREEN`, branch true-4x3, 2026-12-13; Linux
     Vulkan, US lift):** the 4:3 window of fix 249 only squeezes or crops the 16:9 picture. This is the real thing: the game's
     camera code builds the world's projection for 4:3 (or 16:10, 21:9, any shape, or the window's own), the picture stays
     the guest's 1280x720 buffer (its scene targets are hard-coded 1280x720: `func_00B3AFE0`, `func_0094CF58`, `func_00023EE8`,
     `func_003EE328`, so a real 960x720 canvas is not viable) and the presenter shows the WHOLE buffer in a window of the
     wanted shape: **anamorphic**. The 3D world comes out undistorted (the character is no longer tall and thin, the fountain
     is round); the 2D layer (HUD, menus, subtitles, movies) is laid out for 16:9 in 1280x720 units and is squeezed with the
     buffer (75% as wide in 4:3, 133% in a 2.37:1 window). Off unless `DES_SCREEN` is set: nothing changes then.
   - **Finding (camera):** camera objects hold fov / aspect / near / far at +0x50 / +0x54 / +0x58 / +0x5C; the constructors
     `func_0012F030` / `func_0012F098` store the defaults 0.7505 (a vertical angle, 43 degrees: the builders halve it, pool
     0x018CEFD8 = 0.5) and 16/9 (pool 0x018CEFBC, a second copy at 0x0190433C). The vertical field of view is fixed, the aspect
     only divides the projection's X scale. Three builders turn a camera into matrices: `func_00CD3CE0` (the render matrix;
     fov and aspect are arguments, f1 / f2), `func_0012FAB8` (render matrix from a camera object) and `func_0012F100` (the
     CPU culling frustum, from a camera object). **`DES_ASPECT_LOG=1`** shows who calls them (once a second per caller):
     in the Palace courtyard the MAIN VIEW is `func_00CD3CE0` called from 0x00CD4D38 (fov 0.75049, aspect 1.7777778 exactly,
     near 0.1, far 3000, 240 calls a second = 4 a frame at 60 fps) and the culling frustum is `func_0012F100` from 0x002A54D0
     (60 a second, same camera); `func_0012FAB8` is never called there (hooked anyway, it takes the camera of other scenes).
     Other cameras: `CD3CE0` from 0x00CD50D4 / 0x00CD5734 (fov 1.5708, aspect 16/9, far 1000: seen only in the first
     seconds, at the loading screen) and one from 0x00CD4D38 with aspect 1.0 (near 0.01, far 20: a square camera, left alone).
   - **Hooks (`patches/lifted-code.patch`, US only: `ppu_recomp_016.cpp` block before `func_0012F100`, one-line hunks in
     both builders; `ppu_recomp_074.cpp` before `func_00CD3CE0`):** `des_cam_aspect(a)` = `g_des_screen_aspect` when that is > 0
     and `a` is 16/9 (|a - 1.7777778| < 1e-3: only the default 16:9 cameras, a square one stays), else `a`; it is applied at the
     three `fdivs` (`ppu_fdiv(1.0, aspect)`), so with the global 0 every hunk returns its input: byte-identical behaviour, the
     cost is one float load and compare per camera build. `DES_SCREEN_FOV=horplus` also changes the fov at the same sites
     (`DES_CAM_FOV`): fov' = 2 atan(tan(fov/2) (16/9) / A) keeps the 16:9 HORIZONTAL field; `func_0012FAB8` and
     `func_0012F100` take the fov BEFORE they load the aspect, so the hunk reads the camera's +0x54 itself at the fov load.
     `g_des_screen_hooked` is set by a static initialiser in the patched file, so a lift without the hunks (EU, Asia, Japan:
     their patches are NOT regenerated yet, see below) never changes the picture (a 16:9 world squeezed would be worse than
     bars): `DES_SCREEN` then logs one line and does nothing. A pool poke (the two 16/9 floats) was planned as a fallback and
     is not needed.
   - **Host (`libs/video/des_screen.{h,c}`, `rsx_present_fit.h`):** `DES_SCREEN` = `4:3`, `16:10`, `21:9`, `5:4`, `1024x768`, a
     decimal ratio (`1.3333`), `window` (the shape of the window, followed live: the presenter reports the swap chain size every
     present, the next camera build uses it) or `off`; `rpf_parse_screen` (16:9 itself = off, a bad value = off with one line).
     The picture's shape replaces the guest buffer's 16:9 in the layout (`vk_pf_layout` in both Vulkan present paths and the
     overlay), in the pointer (`hisdl_pointer`: `pic_aw` / `pic_ah`, -1 = the window's) and, for D3D12, in `ld_pres_layout`
     (the menu pointer `ps3_host_client_to_guest` and the overlays follow the recorded layout, so they follow it too). The
     default policy with a fixed `DES_SCREEN` is LETTERBOX (a 4:3 picture in a 16:9 window is pillarboxed, never stretched
     wrong; in a window that already has the shape it fills it); `DES_ASPECT` still wins, `window` fills the window.
     `DES_SCREEN_FOV=vert|horplus`: **Vert-** (default) keeps the vertical field of view and loses the sides of the 16:9 view;
     Hor+ keeps the horizontal one and shows more above and below. Env plumbing only: `linux/native/play.sh` documents and
     exports `DES_SCREEN`, `DES_SCREEN_FOV`, `DES_ASPECT_LOG`; no launcher UI.
   - **Proven (GTX 980, Wayland, scripted save load, window dump of present 5000, Palace courtyard):** unset: log shows
     `used=0`; 1024x768 default stretch is the squeezed picture. `DES_SCREEN=4:3 DES_SIZE=1024x768`: the log shows the main
     camera's 16/9 replaced by 1.33333 (builders CD3CE0 and F100 both), the character and the round fountain are in proportion,
     the vertical view is the old one (Vert-), the HUD is squeezed as before. `DES_SCREEN_FOV=horplus`: the horizontal view
     (cart, rocks at the sides) is the 16:9 one, with more floor and sky. `DES_SCREEN=4:3` in the default 1280x720 window:
     pillarboxed 960x720, undistorted. `DES_SCREEN=window DES_SIZE=1280x540`: the world is drawn for 2.37:1
     (`used=2.37037`), the HUD is stretched wide. `DES_SCREEN=16:9`: off (`used=0`). Unit tests: `mac/tests/test_present_fit.c`
     (parser, 4:3 layouts and pointer) and `test_des_screen.c` (four environments: off, unhooked, fixed + Hor+, window).
   - **Not proven / follow-ups:** (1) the HUD, menus and subtitles are squeezed (4:3) or stretched (wider): they are laid out
     in 1280x720 units by the 2D passes, so a real fix is a UI projection patch (render the 2D layer for the shape: needs the
     2D matrices / the draw-plan viewport of the HUD entities found, not started); (2) movies are squeezed (a host letterbox
     while a movie plays is a small follow-up); (3) a LIVE resize in `window` mode was not seen (the SDL window resize under
     Wayland never reached the swap chain in a test; the state change is unit-tested and the first frame at the window's
     size is proven); (4) lock-on markers, enemy health bars and other 3D-to-2D projections, shadows, SSAO and fog in
     fights were not looked at (they should use the same matrices, but only the courtyard was checked); (5) Hor+ uses
     the camera's +0x54 only at the three builders: other readers of the fov (if any) are untouched; (6) Windows (D3D12:
     `ld_pres_layout` is changed but was never compiled), macOS (`des_screen.c` turns `DES_SCREEN` off on Apple: the Metal
     presenter has no picture aspect) and Android are untested; (7) the EU, Asia and Japan patches (`lifted-code-eu.patch` ...)
     are generated from the US one (`tools/port_patch_eu.py`, `--check` now says OUT OF DATE) and have not been regenerated,
     so those releases ignore `DES_SCREEN`; **(Asia, Japan and their 1.04 patches have the hunks since fix 311, Europe since fix 323.)** (8) performance was not measured beyond a frame-rate glance.

249. **Lower internal resolutions (360p, 480p), 4:3 and other window shapes: one setting on every platform (branch
     lower-resolutions, 2026-12-13; D3D12, Vulkan, the launchers):** asked for a 360p / 480p option and a 4:3 window for weak
     GPUs and handhelds. The contract is the same everywhere: `DES_RES_SCALE` (the internal resolution), `DES_SIZE=WxH` (the
     window's initial client size), `DES_ASPECT=letterbox|stretch|crop` (what the 16:9 picture does in a window of another
     shape), `DES_UPSCALE=smooth|nearest` (the enlarging filter); `LD_RES_SCALE` / `LD_ASPECT` / `LD_UPSCALE` are aliases that
     win (the container forwarder of `linux/native/play.sh` drops `LD_*` names, so it maps them to `DES_*` first).
   - **Unit and parser (`libs/video/rsx_res_scale.h`, tests `mac/tests/test_res_scale.c`):** the scale is kept in TWELFTHS of
     1280x720 (12 = 1x; the D3D12 backend had quarters, which cannot say 2/3): 360p = 6, 480p = 8, 1.25x = 15, 1.5x = 18,
     2x = 24 ... 4x = 48. `rrs_parse` takes `0.5`, `0.6667`, `480p`, `2/3`, `1.5` ... (clamped to 1/2..4, one line when it
     clamps or does not understand); `rrs_sd` rounds half up at 1x and above (1.25x = 1600x900 as before) and UP below 1x: 480p
     is 854x480, not 853 (an odd width breaks yuv420p encoders and leaves a 1-pixel bar in an 854-wide window); 360p = 640x360.
     One parser for D3D12, Vulkan and the shared draw engine (`rsx_draw_engine_res_scale_wanted`).
   - **D3D12 (`rsx_live_draw.c`, `rsx_null_backend.c`):** quarters -> twelfths everywhere (surface
     scale, shader-cache keys keep the old value for 1.25x-4x so those variants are not recompiled), and the rules sub-1x
     needed that 1x never had: the ZPASS occlusion count multiplies back (`rrs_occ`; the old `a > 16 ? ... : n` under-counted 4x
     at 0.5x), WPOS gets a no-snap float2 path (the host pixel centre in guest pixels: the integer-grid floor + 0.5 would bias
     half a guest pixel), guest scissors never collapse below one host pixel (`rrs_span`), shadow maps and any target bigger than
     the canvas are never shrunk below 1x, the legacy depth is `max(1x, S)`, the 1:1 blit box is scaled (`ld_blit_gpu` was
     multiplying by the whole-number scale), the window title says "480p = 854x480". Not compiled or run here (no Windows).
   - **Vulkan scaling layer (`rsx_vulkan_backend.c`, `rsx_draw_engine.c`, `rsx_fp_decompiler.c`, `vulkan/rsx_vk_depth_color.frag`):**
     every colour and depth target the draw engine makes is created at its host size (`vk_eng_obj`: host `w,h`, guest `gw,gh`,
     scale `sq`); viewport and scissor edges go through `rrs_sd` / `vk_rs_rect` (>= 1 px), clears and the present follow;
     readbacks, sync and deferred, depth readback, depth snapshot, the colour feedback snapshot and transfer writes convert to
     and from guest pixels (`vk_rs_down`: box mean for whole scales on 8-bit RGBA / f32, else the centre texel; `vk_rs_up`
     for seeds and uploads); `depth_as_color` samples with guest-pixel `texelFetch` (shader regenerated); occlusion counts are
     scaled back per draw; programs that read WPOS get it in guest pixels (the same three forms as D3D12). What stays 1x:
     shadow maps and any target larger than the guest canvas, the sub-128-pixel chain (so a small target next to a shrunk
     parent keeps its size). 1x is the old code path (every new branch is guarded on `sq == 12`; the pipeline keys do not change).
   - **The present (this change; `rsx_present_fit.h`, tests `mac/tests/test_present_fit.c`):** one pure layout, `rpf_compute`
     (letterbox = centred, bars; stretch = the whole window; crop = the window filled by a centred part of the picture: in 4:3
     the left and right 12.5% are cut), its inverse `rpf_point_to_picture` for the mouse, `rpf_overlay_image_rect` for the boss
     rush timer, `rpf_parse_policy / _filter / _size`. **Defaults per platform, unchanged:** Windows letterbox (its swap chain
     follows the client area since fix 74); desktop Linux stretches (fix 157's reasoning: the Deck's 16:10 panel), and
     `PS3RECOMP_VK_LETTERBOX=1` still letterboxes; Android letterboxes (`PS3RECOMP_VK_LETTERBOX=0` stretches); an explicit
     `DES_ASPECT` wins over all of them. Windows: `ld_present_opts_init` / `ld_pres_layout` / `ld_pres_note` (also the pointer:
     `ps3_host_client_to_guest`) and `ld_overlay_image_draw`, `DES_SIZE` in `rsx_null_backend.c` (320x180 minimum). **Vulkan:**
     `vk_pf_*` in `rsx_vulkan_backend.c` read the variables once (one line for a bad value, one for a non-default choice), and
     `vk_pf_layout` places the picture in BOTH present paths (`vk_eng_present_direct`, `vk_present_window` for the
     read-back / dump / split present) and the overlay: stretch = the whole image, letterbox = the image cleared and the rect
     blitted into (the old truncating arithmetic, so no new 1-pixel bars), crop = a sub-rectangle of the source blitted into
     the whole image (the 2:1 halving chain for 3x / 4x picks its size from the part shown). `DES_UPSCALE=nearest` is
     `VK_FILTER_NEAREST` for the last blit when it enlarges (a reduction stays bilinear); the split present (the Deck's default)
     also uses it for the surface-to-canvas blit when that enlarges (640x360 / 854x480 into the 1280x720 canvas), so both hops are hard. `DES_SIZE` is read where the SDL
     window is made (`vk_window_open`; borderless fullscreen still wins, Android ignores it); the canvas stays 1280x720.
     The mouse of the SDL window (`hisdl_pointer`, `libs/input/host_input_sdl.h`) maps through the same layout for all three
     policies (it assumed a centred 16:9 fit before, wrong on the default-stretched Linux window; bars are still "no pointer").
     The boss rush timer (`rpf_overlay_image_rect`: its own aspect, its height follows the picture, pushed back inside the
     picture) and the text overlay (laid out in the picture's rectangle) follow the picture instead of the window. One visible
     difference at the Linux default: in a window that is not 16:9 the timer is no longer squeezed with the stretch (as on D3D12).
   - **Verifying a window:** `PS3RECOMP_VK_WINDOW_DUMP_AT=<present n>` (+ `PS3RECOMP_VK_WINDOW_DUMP=<file.ppm>`) copies the
     swapchain image of exactly that present, bars, crop and overlays included, in the same command buffer and writes it when
     that submission is done (TRANSFER_SRC is added to the swapchain only when the variable is set; both present paths). The
     existing `PS3RECOMP_VK_DUMP` (offscreen path, the internal picture) is unchanged.
   - **Launchers and scripts:** `linux/native/play.sh` validates `DES_SIZE` (320x180..8192x8192, it stops on a malformed one),
     forwards `DES_ASPECT` / `DES_UPSCALE`, maps the `LD_` aliases; the Tk launcher (`linux/native/launcher.py`) has
     Resolution (360p, 480p, 720p (1x), 1.25x ... 4x, written as the numbers 0.5, 0.6667 ...), Window size (640x480, 800x600,
     960x720, 1024x768, 1280x960, 1440x1080, 1280x800, 1600x900, 1920x1080, 2560x1440), Picture shape and Upscale filter, all
     "off" = unset by default, so an old config file and an unset setting change nothing (`play_env` removes the variable first,
     as it does for the picture filters; a value no choice has is ignored); the Windows launcher has the same
     settings (`project/launcher/launcher_res.h`, `mac/tests/test_launcher_res.cpp`). `mac/play.sh` already had `DES_SIZE`.
   - **macOS: unchanged by design.** The shared parser now hands Metal 0.5 and 2/3, which its code was never run with (853-wide
     rounding, 1-pixel scissors collapse, no no-snap WPOS), so `rsx_metal_backend.m` clamps what it reads to at least 1x
     (`fmaxf`, two places): a Mac behaves exactly as before until someone can test it.
   - **Tests:** `test_res_scale` (parser, rounding, span, keys), `test_present_fit` (layouts, parsers, pointer and overlay maths),
     `test_launcher_res` (Windows launcher), `test_linux_launcher.py` (the Linux launcher's new settings and conf files, and
     `play.sh`'s forwarding / `DES_SIZE` check against a fake build). On a GTX 980 / Wayland with window dumps of the courtyard
     scene (scripted save load, present 4500): 1024x768 stretch / letterbox / crop, 1280x960 letterbox + nearest at 480p, `LD_ASPECT`
     winning over `DES_ASPECT`, the offscreen present, and a bad `DES_ASPECT` / `DES_UPSCALE` (the line in the log, the default
     used) look as described; Vulkan scaling at 360p, 480p, 1.25x ... 4x gave the 1x picture within the 1x run-to-run noise
     (mean luma of the dumps 34.1-34.6), 59-60 fps at 360p / 480p / 1x.
   - **Not verified:** Windows (D3D12 and the Win32 launcher) was never built or run, only reasoned and unit-tested; macOS is
     unchanged on purpose and untested at 360p / 480p; Android is untested (same Vulkan code, `DES_SIZE` ignored there);
     the Steam Deck is untested; scenes with lens flares / sky / occlusion probes at a lowered scale were not reached (their
     scaling is unit-tested, not seen), and the engine's colour read-back / seed / feedback-snapshot paths were not hit by the
     scripted scene; the boss rush timer and text overlay at the new placements and the menu mouse at the new mapping were
     checked in pure functions and a mock window, not in the game; FXAA / SMAA / grain still act on the low-resolution picture
     before the enlargement (so grain is 2-3 window pixels at 360p), and the vignette is computed on the uncropped picture.
    - **In the Tauri window too (merge, 2026-12-16).** Resolution has 360p / 480p (not on the Mac), Window size is
      offered on Windows and Linux with the classic's list, and Picture shape / Upscale filter are new rows.
      `launcher.ini` keeps the classic's keys (`res_id`, `res_q`, `res_scale`, `pic_size`, `pic_shape`,
      `pic_upscale`), so either launcher reads the other's choice. The classic has no row for DES_SCREEN (fix 248); the
      Tauri window has one on Linux, "True aspect ratio", and a "Mod menu" switch (DES_MODMENU, fix 251), both on its
      Play page for the US disc only (`launch_env` / `us_only_env`; `launcher.json`, not `launcher.ini`: the classic
      does not know them). With a true shape set, Picture shape is greyed out and DES_ASPECT is not passed; the menu
      switch is greyed out with boss rush and co-op. Neither is offered on Windows (the menu has no input there, the
      true shape was never built or run there) or macOS. The native Linux build makes the menu's item list
      (`linux/native/build.sh`, its build step; fix 257).
      Also from the merge: `des_screen.c` used `clock_gettime`, which did not compile for Windows; it has a
      Windows clock now. The merged tree has not been built or run as a game.

250. **True 4:3, stage 1: the 2D layer is un-squeezed and movies are letterboxed (`DES_SCREEN`, branch true-4x3, 2026-12-13; Linux
     Vulkan, US lift; host side only, no new lifted-code hunk):** fix 248 left the HUD / menus squeezed to 75% width and the
     movies squeezed. Both are fixed now, only when `DES_SCREEN` is active (unset = byte-identical: `des_screen_picture` returns
     0 first, the fit factor is 0).
   - **Movies and the title screen (`des_screen.c`, `cellSail.c`, `rsx_vulkan_backend.c`):** the six pre-rendered movies are
     drawn by the GAME as a full-buffer 1280x720 textured quad (cellSail only copies the decoded frame into one of the title's
     four buffers), so the presenter cannot tell. `cellSailGraphicsAdapterGetFrame` now calls `des_screen_movie(1)` whenever it
     returns a frame (the new one or the repeat: exactly the ticks on which the game draws the quad); `des_screen_movie(0)` at
     `PlayerStop`, at EOS (`sail_check_eos`) and in `sail_free_playback` (Close/Finalize). On = immediate; off = held for 60 ms
     (`DES_SCREEN_MOVIE_HOLD_MS`) so the last in-flight quad is not shown in 4:3; a 2 s watchdog covers a dead game thread.
     `des_screen_picture` then returns **3** and 16:9: `vk_pf_layout` uses `RPF_LETTERBOX` 16:9 in the window (a 4:3 window:
     bars above and below, a 16:9 window: fills it), the pointer map (`pic_aw/pic_ah`, policy) follows, overlays follow
     (`vk_ovl_record` uses `vk_pf_layout`). The world's aspect (`g_des_screen_aspect`) is untouched. In-engine cutscenes (REMO)
     never touch cellSail, so they stay 4:3 like the world. **The title screen** (PRESS START, NEW GAME / LOAD GAME) is a
     full 1280x720 composition that is drawn over the ds_title movie and stays up as the static logo afterwards, so it is shown
     in the same 16:9 frame (otherwise the picture jumps at the end of the 10 s movie): its per-tick lifted function
     `func_007D9958` already calls `br_mark(3)`, and `br_mark` (`project/ds_boss_rush.cpp`) now forwards kind 3 to
     `des_screen_title_pulse()` (holds the frame 150 ms) before its boss-rush check. No lifted-code change, so
     `patches/lifted-code.patch` is unchanged in this stage (the three camera hunks of fix 248 stay). D3D12: `ld_pres_layout`
     treats `scr == 3` as 16:9 letterbox (UNTESTED, cannot be built here). While the frame is 16:9 the HUD fit is off (a
     subtitle drawn over a movie must not be shrunk in an unsqueezed frame).
   - **HUD / menu fit (`rsx_draw_engine.c` `eng_ui_fit`, `des_screen.c` `des_ui_fit_quad`; `DES_SCREEN_HUD=fix|squeeze`, default
     fix; `RSX_ENGINE_UI_FIT=0` also off):** every HUD, menu, text, icon and tab quad goes through exactly two vertex programs of
     the ds_menu bundle (Common, 7 instructions, positions in 1/8 px; Font, 6 instructions, px), with a fixed 1280x720 ortho and
     no per-dialog GPU matrix (the CPU bakes absolute positions), and they are drawn into the same target as the scene, so no
     linear map can undo the squeeze (the research with the project's own `rsx_vp_decompile` found this). So the draw engine
     rewrites the vertices just before the upload: for prim-8 draws whose current vertex program is byte-identical to one of
     the two ucodes, each axis-aligned quad of at most 70 px tall (any width: a long bar fill is fitted like its caps, review fix) is scaled in HEIGHT about its own centre by
     s = A / (16/9) (0.75 in 4:3); after the presenter's x squeeze that is a uniform 0.75, so a round icon is round and text is
     undistorted. Centres never move: world-anchored markers (lock-on cursor, enemy bars) stay on their target, the layout keeps
     its place and nothing is cut at the edges. Taller or wider quads (backdrops, panels 94+ px tall, list rows, the logo, bar
     strips) are left alone: they are squeezed but seamless. The fit factor is mixed into the vertex-cache key (cached geometry
     is the fitted one). Shapes WIDER than 16:9 (21:9, a wide window) shrink x by 1/s about the screen centre column instead (every quad
     except full-width ones, so glyph cells stay abutting): the 2D layer becomes a centred 16:9 block. There is no width gate any more (a width gate treated the Start menu's two info-bar halves, 765 and 515 wide, differently). Known limit: 9-slice panels with tall (>70 px) edge strips still mismatch their small corners slightly.
   - **Proven (GTX 980, des-play container, scripted save load, window dump, 1024x768 window, `DES_SCREEN=4:3`):** courtyard
     HUD (round shield, axe icon, bars, "Boletarian Palace", "Crescent Moon Grass" read undistorted, the eye emblem (tall quad)
     stays slightly squeezed); Start menu: Inventory tab and item list, System page (buttons, text, tab icons undistorted, no
     seams); title screen: letterboxed at 16:9, logo and text in proportion, same place as during the ds_title movie; the
     ds_opening movie with its subtitles letterboxed (96 px bars of 1024x768); with `DES_SCREEN` unset nothing changed. Unit tests
     `mac/tests/test_des_screen.c` (cases movie, movie_off, hud, hud_squeeze: the movie / title state machine with an explicit
     clock, the quad fit). Evidence: scratchpad t43-work `h1.png` (HUD), `h2.png` / `h10.png` (movie), `k1.png`, `k2.png`, `k5.png`
     (menus), `k3.png` (same menu with `DES_SCREEN_HUD=squeeze`), `k4.png` (title), `k6.png` (unset).
   - **Not done / not proven:** the boot logos (Atlus, Sony, ...) and the loading screens are big 2D art: they stay squeezed to
     75% (no per-frame marker was found for them: `DsMenuDlgNowLoading_vf03` is never called); tall quads (above 70 px: the eye
     emblem, tall icons) stay squeezed; a HP bar wider than 400 px (a high-level character) is not fitted and only its small
     frame parts are; lock-on cursor / enemy and boss bars were not seen in a fight; item-pickup boxes and shops were not
     opened; other menu pages (Equipment, Status, level up, Archstone) only by analogy; the same text as in the Start menu's
     bottom hint is clipped at the left edge with `squeeze` as well (not a fit effect); D3D12 and the Metal presenter are not
     done (D3D12 only has the untested letterbox edit; its draw path has no UI fit); EU / Asia / Japan lifts still ignore
     `DES_SCREEN`; the 60 ms off-hold at the end of a movie was not measured at the edge frame; the ds_advertise stall seen once
     at 22.9 s was not investigated.

251. **Mod menu, phase-0 spike (extended by fix 252: font, toolkit, more rows; branch mod-menu; native Linux + US disc only; docs/MOD_MENU_PROPOSAL.md has the plan).**
   An in-game menu drawn over the game with live toggles. **Opt-in: `DES_MODMENU=1`** (play.sh forwards `DES_*`). With the
   variable unset nothing changes: `dsmod_step` is one load and a return, `cellPadGetData` one load of a flag that stays 0.
   - **Use:** F10 on the keyboard, or SELECT + L3 held for 150 ms on the pad (also when it comes from PAD_SCRIPT / PAD_FILE:
   the chord is read from the finished port-0 packet, after every injector). D-pad up / down moves, Cross changes the row,
   Circle (or the chord again) closes it (superseded by fix 252). While it is open the game gets a pad at rest (buttons 0, sticks centred, pressure 0);
   buttons held when it opens or closes are dead until released, so nothing sticks. [Spike rows, now replaced: God mode, Easy mode damage, Mana regen; the current rows and pages are in fix 252.]
   Initial values come from `DES_GOD`, `DES_EASY` + `DES_EASY_DAMAGE` (the nearest of 75 / 50 / 25), `DES_MANA_REGEN` (+ `_RATE`).
   Defaults to change in one place each: the chord and its hold time in `deps/ps3recomp/libs/input/modmenu_input.h`
   (`MM_PAD_CHORD`, `MM_PAD_HOLD_MS`, `MM_KEY_HOLD_MS`; the key itself is mac virtual key 0x6D in `pad_modmenu_apply`), the rows and
   their steps in `project/ds_modmenu.cpp` (fix 252: the row ids `R_*` / `I_*` / `B_*` enums and `build_rows`; `kEasySteps`).
   - **Hard-disabled** (logged, nothing is touched) with `DES_BOSS_RUSH` (the menu would fight the timer for the renderer's single
   image-overlay slot) and with co-op (`coop_mode() != 0`), and on any disc whose TOC is not the US one.
   - **Where the code is:** `project/ds_modmenu.cpp/.h` (new; in `project/CMakeLists.txt`): the settings struct `g_dsmod`, the menu
   state machine, a CPU rasteriser (spike: built-in 5x7 font; now TrueType via ds_modmenu_ui.cpp, fix 252; the 5x7 font is only the fallback)  ( dark translucent panel, highlighted
   row; sized so 1 texel = 1 px at 720p) into a premultiplied RGBA picture that goes through `ps3_overlay_image` ONLY when
   something changed (and is hidden with a null picture on close). `libs/input/modmenu_input.h` (new, pure logic) and
   `mac/tests/test_modmenu_input.c` (registered in `mac/tests/CMakeLists.txt`) hold the chord, debounce, stale-button and edge
   rules. `libs/input/cellPad.c`: `pad_modmenu_apply` at the end of the connected block of `cellPadGetData` (non-Windows only), and
   the globals `g_ps3_modmenu_allow / _open / _ev[]`.
   - **The hook (no change to the lifted code or patches):** `br_step()` (first thing of the lifted per-step function
   `func_0001B8D0`, before any early return, every step on the game thread) now calls `dsmod_step_here()`, which takes the
   thread's `ppu_context` from `g_active_ctx` and calls `dsmod_step(ctx)`. ALL guest-memory access is there: the player lookup
   (`func_004142A8(obj, 10000)`, run 0x400 below the sp, context saved and restored), God mode = flag bit 0x10 at chr+0x310 plus
   HP / MP / stamina topped up (the lifted block's own logic; turning it off clears the bit), Mana regen the same arithmetic
   as the lifted block. Easy mode goes through the lifted code's own `g_des_easy_pct`. The lifted block only keeps the player
   lookup that `des_easy_damage` compares against while ITS `DES_EASY` static is on, so with the menu enabled the process sets
   `DES_EASY=1` before the first step (our percent, 100 = off, is what applies) and removes `DES_GOD` / `DES_MANA_REGEN` from the
   environment (their values seed the menu; left in, the lifted block would regenerate twice or never let go of god mode). **Proper version:** move the block into
   `dsmod_step` and have the six regional patches call it once; this spike deliberately avoids touching them.
   - **Review fixes:** God mode remembers the character it set bit 0x10 on (`g_god_chr`) and clears it only there, never a bit the
   game's own SetDeadMode set (and forgets it while loading); the lifted player lookup `func_004142A8` is a weak reference, so other
   regions' lifts still link and the menu stays off there (and on Windows, where the lifted F7 / F9 hotkeys and title marker
   would otherwise fight the menu; off Windows those hooks are stubs); while the pad chord is pending SELECT + L3 are hidden
   from the game (no L3 action on the way in).
   - **Pause:** none. Demon's Souls never pauses and the spike does not try to: the player can be hit while the menu is open.
   - **Tests / debugging:** `DES_MODMENU_LOG=1` (every pad edge, every row change, a state line each second with hp / flags /
   `des_easy_damage(chr, 100)`), `PS3_PAD_LOG=1` (the packets the game reads), `DES_MODMENU_TEST_HURT=<sec>[,<sec>]` (drops the
   player to 1 HP / 0 MP / 0 stamina at that second after the first step). No new driver was needed to press the chord headlessly:
   `PAD_SCRIPT=...,80:0x0003,...` (SELECT + L3) works because the chord is read after the injectors; a script entry holds ~40 polls
   (well over the 150 ms), F10 from the keyboard can only be tried by hand (the SDL scancode F10 -> 0x6D path is read, not run).
   `mac/tests`: `test_modmenu_input`.
   - **NOT done (spike list; souls rows, save backup and the font have since been done in fix 252):** Windows (the chord / masking is `#ifndef _WIN32`; D3D12 overlay and the Win32 key block), macOS and Android
   (compiles in the shared poll, never run), the other 5 regional discs (every guest address is US), pausing the world, more
   rows (souls, speed, warp, items, filters), the launcher checkbox, a save snapshot / backup before cheating (God mode edits the
   live save data like `DES_GOD` always did), co-op / boss rush support, mouse control, text entry, a taller panel than the
   overlay's 512-texel cap, a distinct look at 360p, and moving the guest-touching code into the lifted patch.
   - **Merged into main's line (2026-12-16; fixes 251-256 were 308-313 on the branch):** the pad hook that was
     `patches/modmenu-toolkit-input.patch` (`cellPad.c`, `libs/input/modmenu_input.h`) is now part of
     `patches/ps3recomp-local.patch`, so every setup path and patch_sync apply it. The menu draws through
     `ds_overlay_image` (`DS_OV_MODMENU`, above the trophy popup while open) instead of taking the renderer's image slot
     directly. On macOS the weak references to US-lift functions are named to ld64 with `-U` (it refuses undefined weak
     symbols, so another region's lift would not link). The launcher's build (`setup/run.py build`) makes the item list
     too. `patches/pending-dcx-arena.patch` (the file-cache pool for a 13.8 MB .dcx, Northern Limits 1) is NOT applied.
     Fixed while merging, or the menu would not have built: the branch's toolkit patch lacked the save counter
     `ps3_savedata_seq()` in `cellSaveData.c` (added), and `ds_modmenu.cpp` / `ds_modmenu_world.h` did not compile for
     Windows (`setenv`, `std::isfinite`), and `ds_modmenu_spawn.cpp` named six US-lift functions directly, which would
     not have linked a non-US lift on Windows (the spike is now compiled out there).
     Not tested after the merge: a build or a run on any platform.

252. **Mod menu, round 2: real font, a UI toolkit, Player / Info pages, a save backup before souls edits (branch mod-menu; same scope as fix 251: opt-in `DES_MODMENU=1`, native Linux, US disc, off in co-op and boss rush).**
   The user did not like the 5x7 bitmap font (it also drew g / y / p wrongly) and wanted a GTA-style mod menu.
   - **Font:** Oswald (SIL OFL 1.1, Copyright 2016 The Oswald Project Authors; a condensed sans, the same file the macOS launcher uses) shipped as
   `fonts/modmenu/Oswald-Variable.ttf` + `fonts/modmenu/OFL.txt`. It is a VARIABLE font: stb_truetype ignores the variation tables and
   reads the default outlines, which is the Regular weight (checked by rendering: the weight looks right, see the screenshots). The file
   is found like `textures/kbm` / `mods/`: `fonts/modmenu/` relative to the working directory (the game's root, where play.sh /
   PLAY.bat run), else `<parent of PS3_HDD0_ROOT>/fonts/modmenu/` (the boss rush rule), `DES_MODMENU_FONT=<file.ttf>` overrides.
   The release / update-folder packaging is `git archive` of tracked files (`.github/workflows/release.yml`,
   `private/update-folder/FILES/tools/make_update_folder.py`), so tracking the two files is all it takes: no allow-list to edit.
   The 5x7 font stays ONLY as the fallback when the file is missing (logged once: `[modmenu] font file not found`); its g j p q y now
   have real two-row descenders. Text uses `libs/font/stb_truetype.h` (public domain) through a private STBTT_STATIC copy (no clash with
   cellFont.c): glyphs are rasterised once per (code point, size, quarter-pixel offset) into 8-bit coverage bitmaps and cached,
   pen positions are fractional, kerning comes from `stbtt_GetCodepointKernAdvance`, input is UTF-8, and blending into the premultiplied
   canvas is done in linear light (sRGB -> linear LUT, un-premultiply, blend, premultiply), so light text on the dark panel keeps its weight.
   Sizes (texels; 1 texel = 1 px at 720p, 1.5 at 1080p): title 30, rows 21, help 17, hints 14.
   - **UI toolkit:** `project/ds_modmenu_ui.h/.cpp`, pure CPU, no guest access, no host calls. Layout and navigation are inline pure
   functions in the header (`step_cursor` skipping unselectable rows and wrapping, `scroll_first`, `scrollbar_thumb`, `page_cycle`,
   `make_layout`); `Theme` (every colour: dark translucent panel, red -> amber accent stripe, amber selected row, red ALTERED SAVE badge)
   and `Metrics` (500 x 396 texel panel, 8 visible rows of 32, well inside the overlay's 2048 x 512 cap) are single structs. A
   `View` (title, page indicator "1/2", rows, cursor, help, banner) renders to a premultiplied RGBA `Image`: header bar with the title,
   the ALTERED SAVE badge and the page pill, the accent stripe, rows (label left; value right as a pill toggle, a stepper with drawn
   arrow triangles, plain text; action rows; readouts; sub-page chevron; Back with a left arrow), a gold highlighted selected row with a
   red edge, a scrollbar and "more" triangles when the list is longer than the window, and a footer (the selected row's one-line help,
   or a green / red banner for a few seconds, then the control hints). Labels and help are cut with "..." to fit (`fit_text`).
   The panel is placed at the left of the screen (16:9 assumed for the width) and sent only when its signature changed.
   - **Input (`libs/input/modmenu_input.h`, pure; `mac/tests/test_modmenu_input.c`):** new edges Left / Right / Triangle / Square / L1 /
   R1 / Circle; held D-pad directions auto-repeat (first after 380 ms, then every 70 ms, never a burst after a stalled poll, survives the
   ms-clock wrap); `circle_closes` (set through `g_ps3_modmenu_circle_back` by the menu while a sub-page is open): Circle then goes
   back instead of closing. Chord (F10 / SELECT + L3 150 ms), stale-button and "game sees a pad at rest" rules are unchanged. cellPad.c keeps
   one counter per edge bit (`g_ps3_modmenu_ev[MM_EV_COUNT]`).
   - **Controls:** D-pad up / down move (hold = repeat), left / right change a value, Cross toggles / runs / enters, L1 / R1 switch page,
   Circle goes back out of a sub-page and closes the menu, F10 / SELECT + L3 closes it too. Triangle and Square are wired as edges, unused.
   - **Rows (every one has a help line; action rows grey out while there is no player: title, loading):** *Player* (1/2): God mode,
   Easy mode damage (OFF 75 50 25 %), Mana regen, Infinite stamina (stamina to max every step, no flag), Heal now (HP / MP / stamina to max once, not
   for a dead player), Souls +1,000 / +10,000 / +100,000. *Info* (2/2): live readouts at ~4 Hz (area, block, last spawn point, position x y z,
   HP, MP, stamina, souls, game step in ms, steps a second) and the sub-page *Save backups* (count, latest folder, where). Mechanisms
   (all read from the lifted code and the earlier notes, US addresses): player = `func_004142A8(obj, 10000)`; HP / MP / stamina at chr+0x3C4 /
   0x3CC / 0x3D4 (max +4); area / block = `func_0033BBB8` on the map object, position = chr vtable +0x70 (exactly `des_chr_where`, read-only);
   spawn point = stage manager +0xC (the last request: the lifted warp's field); souls = PlayerGameData(*(*(*(TOC[-0x788C]-0x8000))+8))+0x78 (as boss
   rush); step float at 0x018C8DB4; steps a second counted by the menu itself. Souls cap: the game's own clamp in `func_004176F8` reads an
   int limit from `*(*(TOC[-0x788C]-0x7F20))`, which is **999,999,999** on the US disc (logged in a run); the displayed / kept maximum is
   99,999,999 (boss rush caps at the same figure), so the add saturates at the smaller of the two.
   - **Save backup:** the first souls action of a session copies this title's save folders (`<gamedata>/dev_hdd0/home/00000001/savedata/BLUS30443*`,
   gamedata = `PS3_GAMEDATA_ROOT` else `./gamedata`) to `<gamedata>/modmenu_backups/<UTC yyyy-mm-dd_hh-mm-ss>/savedata/...` + `WHY.txt` (like
   `make_mods.py`'s `mod_backups`), built in a `.partial` folder and renamed when complete, never overwriting (`_2`, `_3` on a clash), 256 MB cap,
   nothing deleted, logged. If it fails the souls are NOT written and the panel says "Backup failed: souls not changed". Once a persistent
   edit happened the header shows ALTERED SAVE. Pure C++17 `std::filesystem` in `project/ds_modmenu_backup.h`; the copy runs on the game thread
   (about 3.5 MB here). Guarded against a torn copy: the menu refuses ("Save in progress, try again") while `ps3_savedata_busy()` is non-zero, and after the copy it discards the `.partial` if a save is in flight or `ps3_savedata_seq()` (new counter in cellSaveData.c) changed. A symlinked title folder is followed; symlinked files inside it are skipped and logged as a warning. The souls add is `max(was, min(was+add, cap))`: it never lowers souls already above the cap.
   - **Tests:** `mac/tests/test_modmenu_input.c` (edges, repeat, circle_closes), `mac/tests/test_modmenu_ui.cpp` (registered; navigation,
   scroll, scrollbar, layout fits 512, TrueType widths / kerning / UTF-8 / `fit_text`, the 5x7 fallback, a full render's pixels, the backup against a temp dir:
   missing folder, other title only, success + contents, never overwrites, `.partial` leftovers, size cap, empty folder, blocked path; also clean under ASan + UBSan).
   Test hooks: `DES_MODMENU_TEST_SOULS=<sec>:<n>` (a souls action through the row's own path).
   - **Nothing changes with `DES_MODMENU` unset:** `dsmod_step` is still one load and a return, cellPad.c's hook one load of a flag that stays 0; the font is
   read (and `[modmenu] font ...` logged once) at the first game step whenever `DES_MODMENU=1`, even if the menu is never opened; the panel is built only while it is open.
   - **NOT done / unverified:** Windows, macOS and Android (the code is shared but only run here on Linux; the font path rule is the same), the
   other regional discs, F10 by hand, the real pad chord on hardware, a 1080p window is the same picture scaled 1.5x (a little softer than 720p; the overlay cap is 512 texels tall), a non-16:9 window (the
   width is derived assuming 16:9), restoring a backup is manual (WHY.txt says how), items / event flags / warp / speed rows, and moving the god / easy / mana block into the lifted
   patch (still the spike's arrangement, see fix 251).

253. **Mod menu, round 3: the Teleport page (worlds, boss arenas, saved spots, unstuck rows; branch mod-menu; same scope as fixes 251 / 252: opt-in `DES_MODMENU=1`, native Linux, US disc, off in co-op and boss rush).**
   Third page of the menu (L1 / R1: Player, Info, **Teleport** 3/3) and three sub-pages. New files: `project/ds_modmenu_world.h` (the pure part,
   unit-tested) and `project/ds_modmenu_world.cpp` (the guest side); `ds_modmenu.cpp` only routes rows and input to them. Nothing changes with
   `DES_MODMENU` unset (the world code is only reached from `dsmod_step`).
   - **Rows.** *Teleport*: Worlds >, Boss arenas >, Saved spots >, Return to last spot, Teleport up 2 m, Back to archstone, Status readout (Ready /
   loading / settling ...). *Worlds*: Nexus (1,0 point -1), Boletarian Palace (2,0,999), Stonefang Tunnel (6,0,999), Tower of Latria (4,0,999),
   Shrine of Storms (3,1,999), Valley of Defilement (5,0,999). *Boss arenas*: the 16 bosses by world with the in-game stage number ("1-1  Phalanx",
   "2-1  Armor Spider", ... "5-3  Maiden Astraea"). *Saved spots*: 8 slots; Cross = Go (or save when empty), Square = Save here (overwrites), Triangle =
   Clear; the row shows the stage name ("Boletarian Palace 1-1"), the help line the coordinates. Names are English, hard coded (the six worlds' names, the 16 boss
   names from tools/boss_rush/bossrush.lua BR_B); no disc-derived catalogue.
   - **Ids (US).** area = map folder (1 Nexus, 2 Boletarian Palace, 3 Shrine of Storms, 4 Tower of Latria, 5 Valley of Defilement, 6 Stonefang Tunnel; 7 end game, 8
   tutorial), block = stage in it, point = spawn point (999 = the first archstone, 998..995 the later ones, -1 = default). In-game numbering: world 1 =
   area 2, world 2 = area 6, world 3 = area 4, world 4 = area 3 (no block 0: 4-1 is block 1), world 5 = area 5. The stage table (17 blocks and the point that loads
   each) is `stages()`; boss fog coordinates are the MSB boss fog regions with y raised 0.5 m (research report, `msb_tables.json`).
   - **guest_call.** `GuestFrame` / `guest_call(ctx, addr, args...)` in `ds_modmenu_world.cpp`: save the `ppu_context`, `r1 = (r1 - 0x400) & ~0xF`, r3..r8, call the lifted
   function (looked up by address in a small switch of weak symbols: 0x451430 WarpNextStage, 0x273BE0 LoadChrPos, 0x720F80 menu mask, 0x4142A8 chr lookup, 0x33BBB8 map
   lookup), drain `g_trampoline_fn`, restore everything in the destructor. Same pattern as `des_chr_where`; ONLY from `dsmod_step` on the game thread.
   - **Safe to act** (`Sample` / `gate_of`, pure): the player exists (`func_004142A8(.., 10000)`) AND equals the character manager's local player
   (`*(*(TOC[-0x788C] - 0x7FFC)) + 0x1BC`), HP > 0, the game's menu mask (`func_00720F80`) == 0, the stage manager idle (request byte `+4` == 0 and map id `+8` == -1), plus
   the SETTLE hold: 2 s after any change of the player object or of area / block (a load resets it). Sampled every step (the stage manager, pure reads) and at 4 Hz (10 Hz
   while an action runs; the guest calls). Verified in runs: during a warp `+4` is 1 for a step, `+8` holds the target map id (e.g. 04000000) until the load is done and then
   returns to 0xFFFFFFFF; the character manager's local player reads 0 during the load and equals the player afterwards; the menu mask is 0 in normal play and 0x80000000 on the
   death screen. Failures show a banner: `Not now: loading / settling / in a menu / you are dead / no player` (loading and settling are waited for up to 3 s first). Seen for real:
   "Not now: in a menu" after the character had died at a teleport.
   - **The queue** (`Machine` / `step`, pure): FIFO of at most 4 actions (WARP, GO = place inside a block, UP). GO in the current block places at once (+0.25 m); otherwise
   it warps to the target block's loading point, waits for the load, waits for the settle hold, then places at +1 m. **Verify:** the game ignores a position request while a
   character that has just arrived is not ready (arrival after a warp; seen in the Tower Knight arena: the first place at 2 s did nothing, the 5th, about 1 s later, took),
   so a placement is re-sent every 150 ms until the player is within 1.5 m (horizontally) of the target, at most 8 s, then "Teleport did not take"; a load in between ends it
   ("Interrupted by a load"). Gravity settles the height. `DES_MODMENU_HOLD_MS`, `DES_MODMENU_VERIFY_MS` (test) change the two times.
   - **Raw writes vs the game's warp function (tested both, the same 5-step run each: Latria warp, Fool's Idol fog, Tower Knight (cross block), Armor Spider (cross world), return, up).** Both
   work and behave the same at the level observed (stage-manager request consumed in one step, `+8` set until loaded, same load / settle sequence, same placement results). `func_00451430`
   (the game's own WarpNextStage binding) is the default because it also does what every scripted warp does and the raw writes skip: `PlayerGameData+0x8C = chr+0x68` and
   `func_008F4E48(PlayerGameData+0x128, ..)` (read from the lifted code; what they feed is not known, probably per-warp bookkeeping that ends up in the save). The raw writes
   (DES_WARP_AT's: `mgr+0x8 = area << 24 | block << 16`, `mgr+0xC = point`, `mgr+0x4 = 1`) stay available with `DES_MODMENU_WARP=raw`.
   - **Last spot / unstuck.** Before every warp and teleport the position (area, block, xyz; a fresh read) is remembered in memory; *Return to last spot* goes back there (itself
   remembering where you were, so it toggles). *Teleport up 2 m* = current position + 2 m through the same place call; *Back to archstone* = the current world's first archstone
   warp (Nexus: point -1; not for areas 7 / 8: "No archstone for this area").
   - **Saved spots file** `<gamedata>/modmenu/teleports.txt` (gamedata = `PS3_GAMEDATA_ROOT`, else `./gamedata`, the backup's rule): line 1 `DES_MODMENU_TELEPORTS 1`, then `slot <1..8>
   <area> <block> <x> <y> <z>`, `#` comments. Written through a temp file + rename after every save / clear. Never trusted: wrong header or version = nothing loaded; a bad line (unknown word,
   slot / area (1..99) / block (0..15) out of range, a missing or non-finite number, trailing junk, over-long, a repeated slot) is ignored; a coordinate outside x, z +-3000 or
   y +-1500 (every table value is within about +-1100 / -600..500) makes the line bad: a placement out of bounds drops the player into the void (seen: x = 20000 from a test file
   fell until dead, which is why it is rejected rather than clamped); read at most 16 KB, 200 lines. Facing is not stored (the position call only returns x, y, z).
   - **Tested in game** (own build `port/build_modmenu`, own save copy, the previous round's harness; logs `[modmenu] world: ...` / `trace`; US disc, Boletarian 1-1 start): up (+2 m), Worlds (Latria),
   same-block and cross-block boss placement, return, back to archstone, spots save / go (cross block) / clear, file persistence and the bad-line file (3 good + 4 bad lines -> "2 spot(s), some
   lines ignored" after the bounds change). **All 16 bosses** were warped to and the player stood at the placed spot with full HP for 8 s (Phalanx, Tower Knight, Penetrator, Armor Spider, Flamelurker,
   Dragon God, Fool's Idol, Maneater, Old Monk, Old Hero, Storm King, Leechmonger, Dirty Colossus, Maiden Astraea; Adjudicator stood but lost HP to the skeletons that wake within 30 m of his fog (the
   boss rush quiets the same ones)). **False King is the exception:** his fog point is above his elevator's top, where there is no floor until the ride up (the boss rush parks the elevator at the
   bottom), so the player fell and died; his row is therefore warp-only (`at_fog = false`): it puts you on his arena's archstone (-7, 211.8, 953.5), stable for 20 s.
   Arrival points of blocks 2,1 .. (996 / 997 / 995 are inside the arena): the Tower Knight starts attacking about 5 s after arrival (HP 308 to 0 in 4 s without moving), so the order "warp,
   settle 2 s, place at the fog" matters; with the verify loop the player was out of reach by 1-3 s after the settle.
   - **Tests.** `mac/tests/test_modmenu_world.cpp` (registered; also clean under ASan + UBSan): the tables (counts, ids in range, no duplicates, boss table and stage table agree, names / stage
   numbers), the spots file (round trip, header / version, every bad-line kind, clamps, bounds, repeated slot, long line / many lines), the gate and the settle hold (each blocker, the hold restarts on a
   new block or player, a load resets it, a backwards clock), the queue as a state machine against a fake game (same block, cross block with the hold, warp only, up, each Not now, a loading gate that
   clears or does not, an unknown block, a warp that never starts / never ends, FIFO bound, verify: ignored for a while / at once / never / interrupted, two warps in a row) and the page rows.
   - **NOT done / unverified:** the in-game screenshots of the three sub-pages (the GPU was out of memory because `kwin_wayland` holds 2.9 of the 4 GB: `vkAllocateMemory` fails and the overlay image
   cannot be created; one in-game shot of the Teleport page exists, the sub-pages are rendered with the same toolkit from the page's real row lists), the pad driving the sub-pages (Cross / Square /
   Triangle on the spots page and Circle back are the same edge counters as the Player / Info pages but the combination was not run), warps from the Nexus or the tutorial, a warp with a
   co-op partner (menu is off in co-op), blocks 7 / 8, other discs, noclip-style unstuck (only "up 2 m" and "back to archstone"), what the PlayerGameData bookkeeping of the game's warp does, and
   whether a warp changes the position the game writes into its next autosave (almost certainly: the menu does not mark that as ALTERED SAVE because nothing is edited, but a saved game made right
   after a warp resumes in the warped-to world).
   - **Tester pass (pad-driven, copy of the save, `DES_MODMENU_LOG=1`).** Verified with the scripted pad (chord, R1 R1, Down, Cross, Square, Circle) and the `[modmenu]` log: Worlds Nexus (1,0), Tower of
   Latria (4,0) and back to Boletarian Palace (2,0), each "queued - warp (func_00451430) - gate Not now loading - no player - settling - Ready - banner Warped to ..." with no floor drop and the stick moving
   the player afterwards; Boss arenas Tower Knight (2,1), Armor Spider (6,0), Fool's Idol (4,0), Maneater (4,1): arrival in the arena, "place" at the fog +1 m, the player landed on the floor (y 49.5 to
   49.55; 2.43 to 1.5); Saved spots: Square saved slot 1 and 2 (file written, `teleports: 1 spot(s)` read back by the next process), Go on the same block (15.48 / -141.28 to 17.55 / -159.31, y settled
   at 22.68 after the +1 m), Go from another block (Latria to 2,0: warp, settle, place), Teleport up 2 m (+2 m on the floor height); with the game's own menu open (mask 0x40) an action gives the banner
   "Not now: in a menu" and nothing moves. A second Cross while a warp runs does nothing (the rows are greyed while there is no player; the Status row says why). Death in an arena: the player died to
   Maneater after a 300-frame stick walk; the gate says "Not now: you are dead". **Not verified here:** in-game screenshots (the GPU is out of VRAM, `vkAllocateMemory` fails, and from about 22:30 the
   game no longer even boots past the sysutil wait on this PC, so the DES_MODMENU-unset run could not be repeated this round; it is unchanged by construction: `world_init` / `world_tick` are only reached
   after the enable checks in `dsmod_init`), the Valley of Defilement and Shrine of Storms warps in the pad-driven run (the test-command runs B1/B2 cover all 16 bosses).

254. **Mod menu, round 4A: the item catalogue tool (`tools/make_item_catalog.py`; the data side of the Items page; branch mod-menu).**
   The Items page lists every item by its English name. The list is NEVER in the repo: the tool builds `<gamedata>/modmenu/items.tsv` from the
   player's own game files at setup / update time (`<gamedata>` = `PS3_GAMEDATA_ROOT`, else `./gamedata`, the same root as the save backups). Standard
   library only (DCX / BND3 from `tools/souls_formats.py`, own bounds-checked FMG and PARAM readers); 0.06 s on the real US disc; never writes outside
   `<gamedata>/modmenu/` (temp file + rename, an old file survives a failed run); exit 0 written, 1 no game files, 2 unreadable files (one stderr line).
   - **Sources.** `PARAM/GAMEPARAM/gameparamna.parambnd.dcx` (else `gameparam.parambnd[.dcx]`): BND3 entry 0 EquipParamWeapon, 1 Protector, 2 Accessory, 3 Goods,
     13 Magic (row count u16 at +0x0A, row table {id, data offset, name offset} at +0x30). Names: `MSG/NA_ENGLISH/item.msgbnd.dcx` (else any `*ENGLISH*` folder,
     else `MSG/` itself): FMG entry 10 goods, 11 weapons, 12 armor, 13 rings, 14 spells. Region tag from `PARAM.SFO` TITLE_ID (US / EU / ASIA / JAPAN).
   - **Format.** Line 1 `DES_MODMENU_ITEMS 1 <region>`, then `category<TAB>id<TAB>maxStack<TAB>name`, UTF-8, LF, sorted by category (weapon, shield, armor,
     goods, spell, ring, material, key) then numeric id; names have control characters / tabs turned into spaces; no empty names, no duplicates. Dropped: rows
     without a name, debug / dummy / test names (weapon 1 and 2), Japanese-only rows in an English region (unused "wandering" weapons), duplicates; the counts are printed.
   - **Ids (verified).** `id` = the param row id, the number the scripts pass to `proxy:AddInventoryItem(id, type, qty)`; the type comes from the category: weapon and
     shield 0 (TYPE_WEAPON), armor 0x10000000, ring 0x20000000, goods / material / key 0x40000000 (SCRIPT/event_define.lua: 0, 268435456, 536870912, 1073741824).
     Checked against the game's own data: the scripts' `AddInventoryItem(160000, TYPE_WEAPON, 99)` is "Arrow", `130000` is "Short Bow", and 1336 of the 1355 populated
     slots of ItemLotParam (8 slots per lot, pitch 20 bytes, category word at +4, id at +8) resolve to a catalogue row of the matching type. Spells are not
     inventory items: the scripts grant them with `proxy:SetMagicGameDataStateForEvent(magicId)` (`AddMagic` in m0X_eventboss.lua), ids 1000..1021 sorceries,
     2000..2011 miracles = the Magic.param ids. maxStack is the menu's cap (the parameter tables have no stack limit): 1 for non-stacking, 99 for stacking goods and
     materials, arrows and bolts their weapon row's maxBulletNum (99 when 0).
   - **Hooks.** `setup/setup.py` `step_item_catalog()` (marked block above `step_game`) runs after the game files are in place, in both paths of step 1 (BUILD.bat's
     `--offer-update` call also runs it via `refresh_item_catalog()` when items.tsv is missing or older than the tool; names repeated within a category get " +N" / "(id)"); a failure is a one-line warning, never a failed setup. `mac/setup_steps.py game` calls it too and has an `items` command; by hand:
     `python3 tools/make_item_catalog.py [--game DIR] [--gamedata DIR] [--stdout]`.
   - **Tests.** `python3 tools/tests/test_make_item_catalog.py` (18 tests, a made-up game folder built in the test: format, order, determinism, region, truncated /
     garbage files, 300 fuzzed PARAM / FMG mutations, unwritable gamedata, an old file kept on failure, nothing written outside `modmenu/`).
     **Not verified:** the EU / Asia / Japan discs (no files here: the English folder name for EU is a guess, with the `*ENGLISH*` and `MSG/` fallbacks), and the game's real per-item carry limit.

255. **Mod menu, round 4B: the Items page (the game side: search, quantity, give; branch mod-menu; same scope as fixes 251-253: opt-in `DES_MODMENU=1`, native Linux, US disc, off in co-op and boss rush).**
   A fourth page, "MOD MENU / ITEMS" (after Teleport; the page counter is 4), lists every item of `<gamedata>/modmenu/items.tsv` (fix 254, built locally from the
   player's own game files, never in the repo) by its English name and adds the chosen item, with a chosen quantity, to the inventory.
   - **Files.** `project/ds_modmenu_items.h` (pure, header-only: the items.tsv parser / validator, categories and type constants, search, letter jump, the letter picker,
     quantity logic, the give state machine, result texts), `project/ds_modmenu_items.cpp` (guest side and the page's rows), `project/ds_modmenu_world.{h,cpp}` (+ `world_gate`,
     `guest_add_item`, `guest_learn_spell`, `guest_item_popup`), `project/ds_modmenu.cpp` (page, two sub-lists, `ensure_backup` factored out of the souls code),
     `mac/tests/test_modmenu_items.cpp` (+ `mac/tests/CMakeLists.txt`), `project/CMakeLists.txt`.
   - **Page.** Items page: "Items list (N items)", All items, one row per category with its count (Weapons, Shields, Armor, Goods, Spells, Rings, Souls / materials, Key
     items), Search, Clear search, Reload items list. Cross on a category opens the item list (name-sorted, the category's name as the title, "ALL ITEMS" for all): Up / Down
     move, **L1 / R1 jump to the previous / next initial letter**, **Left / Right = quantity** (1 .. the item's maxStack, at most 99; held long enough = steps of 10),
     **Cross = give**, Square = search, Triangle = clear the search, Circle = back. Search is a pad-only **letter picker** (page "SEARCH ITEMS"): a Letter row
     (Left / Right cycle A-Z, 0-9, space, ' and -, Cross adds it), Add letter, Delete last, Clear, Done; "Matches N" counts live; the filter is a case-insensitive
     substring, every word must match. Banner: "Added 5x Soul Arrow"-style, or why not ("Not now: in a menu / loading / settling / you are dead / no player", "Not added:
     ... (limit reached)", "Backup failed: save not changed"). When items.tsv is missing the page says "missing" and how to build it (`tools/make_item_catalog.py`, or
     the updater), the Reload row reads it again. The file is never trusted: bad header = nothing loaded, bad rows skipped (cat, id, max, name, UTF-8 validated, no control
     characters, 60 bytes), at most 2 MB and 20,000 rows, duplicates by (type, id) dropped, BOM and CRLF tolerated, fuzzed in the unit test.
   - **Mechanism (US).** The game's own lua binding **AddInventoryItem = func_00447748** (r3 ignored, r4 = id, r5 = type, r6 = quantity; it calls
     `func_008FB4F0(PlayerGameData + 0x128, type, id, qty, 1, 1)` and returns 1 when it added) through the world module's `guest_call`, queued and run from `dsmod_step`
     on the game thread only when the Teleport page's safe-to-act gate is open (player exists and is the local player, HP > 0, game menu mask 0, no load, 2 s settled; a
     loading / settling gate is waited for up to 3 s). Type constants: weapon and shield 0, armor 0x10000000, ring 0x20000000, goods / materials / key items 0x40000000.
     **Spells are not inventory items**: the catalogue's spell ids are Magic.param ids, learned with **SetMagicGameDataStateForEvent = func_004449F8** (r4 = id; ->
     `func_00414FE0` -> `func_009163A0(PlayerGameData + 0x470, id, 1)`). A spell that is already known is not touched ("Already known: ..."), no backup either.
   - **Read-back (how an item is proved to be there).** The inventory object `PlayerGameData + 0x128`: `+0xD8` entry count, `+0xDC` entry array, entries 0x20 bytes:
     `+0` type, `+4` id, `+8` count, `+0x14` byte != 0 when used. The magic list `*(PlayerGameData + 0x470)`: `+8` count, entries 0x10 bytes from `+0xC`: {1, id, value, 0}.
     Both layouts were read from dumps before / after a give in a real run, not guessed. The give compares the count of that (type, id) before and after and the banner
     reports what changed. The game keeps **at most 99** of a stackable item and refuses the WHOLE add that would pass it (seen: 18 + 99 -> the call returns 0 and nothing
     changes), so the menu cuts the amount to the room left ("Added 86x Crescent Moon Grass (limit reached)", 13 -> 99); at 99 it says so.
   - **Popup.** `func_0043FC58` (GetItem, the 'obtained' popup the event scripts call next to AddInventoryItem) is wired (`DES_MODMENU_ITEM_POPUP=1`) but **off by default**: with it
     on the call is safe (no crash, the add still lands) but no popup was seen in two screenshots 0.1 s and 0.5 s after the call, so the plain add is the default and the
     banner is the feedback. The game's own HUD shows the new count (quick-use slot of Crescent Moon Grass 13 -> 16, shots4/hud_after_give_16.png).
   - **Persistence.** The add is in the live game state and reaches the save at the game's next autosave, so the FIRST give of a session makes the same save-folder backup
     as the souls rows (`ensure_backup`, the existing flow with its failure behaviour: no backup = nothing added, "Backup failed: save not changed" with a blocker file in
     `gamedata/modmenu_backups`); a successful give sets the ALTERED SAVE marker.
   - **Real runs** (own copies under `~/tmp_ut/mm4`, a copy of the save, items.tsv from fix 254; logs in `scratchpad/modmenu/shots4/log_*.txt`): test gives by
     `DES_MODMENU_TEST_ITEM="<sec>:<category>,<id>,<qty>;..."` (the same path as Cross): goods 13 -> 18, weapon 0 -> 1 (Dagger), armor 1 -> 2 (Leather Cap), ring 0 -> 1, arrows
     50 -> 70, spell Firestorm 0 -> 1 (count 11 -> 12) with the 2nd attempt "Already known", an over-the-cap add cut to the room; `DES_MODMENU_ITEM_DEBUG=1` dumps the
     inventory entries before / after. The pad path (PAD_FILE driver with log-synchronised presses, `feed2.py`): chord, R1 x3, Down to Search, the letter picker typed "ED",
     Done, Cross: "Added 1x Binded Boots" and the backup; Goods list, R1 jumps, Right x3 (x4), Cross: "Added 4x Dark Moon Grass". Refusals seen: game Start menu open ->
     "Not now: in a menu"; blocker file -> "Backup failed: save not changed" and the inventory unchanged. Steps per second stayed ~60 with the 1,608-row Weapons list open.
   - **Harness lesson.** `PAD_SCRIPT`'s default (START, START, then Cross at 30 / 33 / 36 / **40 / 44 / 48 s**) is in seconds: a slow boot lands those late Crosses inside the menu
     (spurious "Cross" edges every 4 s). Menu runs set `PAD_SCRIPT=22:0x0008,26:0x0008,30:0x4000,33:0x4000,36:0x4000` and wait for the log between presses.
   - **Tests.** `mac/tests/test_modmenu_items.cpp` (ctest `modmenu_items`, ASan + UBSan in a scratch configure): types, good / bad / fuzzed files, row and size caps, search,
     letter jump, picker, quantity and the hold tracker, the gate state machine, the result texts. **Not verified:** the EU / Asia / Japan discs (US addresses only, the menu
     stays off elsewhere), Windows (the menu has no input path there yet: this code compiles in but is not run), a visible 'obtained' popup, the game's per-item carry limit
     for arrows / bolts (the menu assumes 99), equipping / weight effects of given gear, a save made after a give being reloaded, and a typed keyboard search (pad only).

256. **Mod menu, round 6: the Spawn page (clone a placed enemy part into the live character list; branch mod-menu; same scope as fixes 251-255: opt-in `DES_MODMENU=1`, native Linux, US disc, off in co-op and boss rush).**
   A fifth page, "MOD MENU / SPAWN" (page counter 5, after Items), builds on the spike of fixes 251-255 (`ds_modmenu_spawn.cpp`, left in place, research only). Rows: Character (every model the current
   area placed, named from the game's own NPC-name text where it has one, else `cNNNN`; `Name (far)` when none of its parts is usable now), Variant (the part's think / NpcParam row: gear and health differ; most placed first),
   Side (Hostile = team 6 / Friendly = team 12), Count 1..5, Human type (NpcParam row, humans only), Spawn, Despawn all spawned, readouts (free slots, human pool, alive / 10), and two fixed notes.
   - **Files.** `project/ds_modmenu_spawnpage.h` (pure: names, blocked models, grouping, slot choice, cap, 16-slot human pool, heading + candidate offsets, ground check, request machine, batch banner, page rows),
     `project/ds_modmenu_spawnpage.cpp` (guest side), `project/ds_modmenu_world.{h,cpp}` (+ `world_sample`, `guest_player_where`), `project/ds_modmenu.cpp` (page 5, cursor reset on an area change),
     `mac/tests/test_modmenu_spawn.cpp` (+ CMakeLists, ASan + UBSan: part grouping, names, blocked models, donor choice, slot choice, cap, pool, heading, offsets, ground check, state machine, banners, rows), `project/CMakeLists.txt`.
   - **Mechanism (all as the spike, plus what the page needed).** cm = chr manager; type-2 MSB parts of every block in `cm+4`; the part's own character (slot = type-2 counter in load order) is the donor (model `chr+0x64`, team `chr+0x6C`, name
     object `chr+0x2C` copied). Create with `func_002997A8` (enemies) / `func_002999C8` (humans, row = E+0x18 patched, restored), entity id of the part patched to -1 for the call and restored, highest free slot >= n+5, team written
     (`chr+0x6C`, `[chr+0x20]+0x160/0x170`), then `func_00273BE0` at player + candidate offset (y + 0.25). Despawn = `func_00272E28(chr, 1)` only (`func_00295EC0` froze the game in the spike: never called).
   - **Found in the real game (not in the spike):** (1) a clone inherits the *streaming state* of the part it was made from: the first try cloned the most placed Dregling variant, whose parts were all far (own character at 0,0,0, `chr+0x314` flag 0x200000): the clone
     stayed at 0,0,0 for ever (9 s watched), place or not. So the part to clone is chosen when Spawn runs: enemies = the part whose own character is active and nearest the player (80 m away worked); humans, whose own characters are all
     streamed out, = a part whose ground (the collision part `E+0x1C` of its container) is one an active character stands on (1-1: coll 764 worked; 2-1 / 3-1 / 4-1 / 5-1 / 1-2 start spots: none, "(far)"). (2) A new character needs ~1 s to become active; the ground check therefore starts
     from the first non-zero position and waits 1.5 s more. (3) No height query is callable, so the ground check WATCHES the character: lower than 2.5 m below where it was put (or never active in 9 s) = next candidate offset (6 in all: ahead, +-40 deg, +-80 deg, 2.2 m ahead; a fallen character can simply be placed again, which
     worked: Stonefang's archstone platform needed 4 tries for 3 of 4 clones), then hidden with "No safe ground in front of you". Flyers rise, so only 25 m up counts as lost (a Hawk was hidden by the first 5 m rule).
   - **Gates and limits.** Spawn runs only when the Teleport page's safe-to-act gate is open (player alive and the local player, no game menu, no load, 2 s settled) AND the stage manager is idle AND the parts are read ("Not now: in a menu", "...loading"); cap 10 alive; humans only while the 16-entry
     enemy-data pool (`GameDataMan+0x14`, a NULL entry is free) has one ("Humans: pool full", 1 free in 1-1); "No free slot"; "Spawn limit". Bosses (team 7, boss models, c7xxx) are never offered. The page is off where no team-6 enemy part exists (the Nexus: "Nothing to clone here"). Every pointer is
     forgotten when the manager signature (cm, block list, cap, n, local player) changes; tracked characters are re-checked against the slot array. Friendly characters wander and do not follow or fight for you (shown on the page). Killing a spawned character gives real souls (shown on the page; no save backup, nothing persists).
     Placement is "ahead" of the way you last walked (>= 0.8 m): the character's facing is not read; standing still since a load it is +z of the map (wrong in some areas, e.g. 3-1).
   - **Test.** `DES_MODMENU_TEST_SPAWNPAGE="<sec>:spawn,<model>,<h|f>,<count>[,<row>];...;despawn;each,<h|f>"` (the same path as the Spawn row). Real runs on a save copy, scripted pad (chord, R1 x4, Right, Down, Cross): 2 hostile Dreglings with banner, friendly human (row 27, 1717 HP), Despawn all, warp to
     Stonefang then Spawn (Scale Miner) with the old pointers forgotten, Latria (hostile Prisoner), the Nexus (all rows off); hook runs per area (table in the log). Screenshots / logs: scratchpad `modmenu/shots6/`.
   - **Per area (US, start spot of each world; "near" = spawnable there and then).** 1-1 / 1-2 (one manager holds 1-1..1-4; 9 models: Assassin, Crystal Lizard, Dregling, Human, Knight, Phalanx Jr, Soldier, War Dog, Warden): near = Crystal Lizard, Dregling, Human (rows 37, 27, 50, 43 ... all the block's own). 2-1 Stonefang
     (11 models: Crystal Lizard, Giant Bearbug, Human, Rock Worm, Scale Miner, War Dog, Warden, c3120, c3131, c3132, c3133): near = Crystal Lizard, Scale Miner. 3-1 Latria (10: Chimera Horde, Crystal Lizard, Fool's Idol, Gargoyle, Human, Maneater, Octopus Man, Prisoner, c2075, c5071): near = Octopus Man, Prisoner. 4-1 Shrine of Storms
     (11: Baby Stingray, Crystal Lizard, Hawk, Human, Shadow Man / Woman, Skeleton, c3071, c4010, c4021, c4022): near = Baby Stingray, Hawk, c4021, c4022. 5-1 Valley (9: Crystal Lizard, Depraved One, Giant Mosquito, Giant Slug, Giant Tick, Human, Jellyfish, Plague Rat, c2101): near = Depraved One. The Nexus: none (page off). Walking towards other enemies makes them "near".
   - **Not verified:** the character's real facing (placement uses the last walk direction); a long play session with many spawn / despawn cycles (slots are not freed until the next block load); co-op and boss rush (the menu is off there); whether spawned friendlies ever fight; the two humans that Scale Miner / 3-1 offered earlier ("Did not appear") are now "(far)" by rule, not re-tried; EU / JP builds (US addresses only).


257. **The merge brought up to main's Randomiser (fixes 167, 168), and review fixes (2026-12-16):**
     - The Tauri launcher has the Randomiser: Game = items / enemies / both (`launcher.ini game=4..6`, the
       classic's numbers) and Enemy HP (`random_hp`); DES_RANDOM / DES_RANDOM_HP; no co-op with it.
       `setup/cleanup.py` leaves `game_random/` and `random/` alone.
     - Native Linux: "Letterbox" in the Tauri window passes DES_ASPECT=letterbox (the game's own default there
       stretches); `linux/native/build.sh` makes the mod menu's item list.
     - `setup/run.py image`'s dry run no longer deletes `game/.no_update` under the launcher (DS_GUI=1).
     - `SETUP.bat --key ... game.iso` with a .venv from Python older than 3.12.7 (`parse_intermixed_args`).
     - With the Randomiser the saves have no `modmenu/items.tsv`, so the mod menu's Items page reported a missing
       list there: fixed with fix 260.
     Not built or run as a game.

258. **Northern Limits 1 loads: a bigger file-cache arena (the 980 PC's fix; 2026-12-16).** The game's
     0xC40000-byte arena (func_0003B3B8, ppu_recomp_012.cpp) is too small for the 13.8 MB
     m07_0000.tpf.dcx, so NOW LOADING never ended. All three sites now use 0x1800000, in
     patches/lifted-code.patch (US lift only; EU / Asia / Japan unchanged). Found and tested on Linux by
     the 980. (Asia / Japan / 1.04: fix 311.) Northern Limits 2 and 3 did not load: 2 is fixed by fix 320, 3 is unfinished disc data.

320. **Northern Limits 2 loads; Northern Limits 3 is empty on the disc (2026-12-17; US lift).**
     - NL3 (map 7,2): the disc has no geometry for it. MAP/M07_02_00_00 holds only the two list files and a
       32-byte .mcg + 16-byte .mcp (no .flver, no .tpf, no .nvm, no .hkx); MAP/M07/m07.arealoadlist lists 7_00 and
       7_01 only, there is no m07_0002.tpf, and SCRIPT/m07_02_00_00.lua has its content commented out with a developer
       note (until the map-studio data exists). Warping there gives a grey void with the HUD, no crash. Nothing to fix.
     - NL2 (map 7,1): the data is all there (50 MB, m07_0001.tpf.dcx 10.9 MB fits the fix 258 arena). The title's
       stage start (func_00179018 / func_0017A158, the "map:/m%02d_%02d_00_00/...arealoadlist" path for areas <= 7)
       ignores the requested block: it hard-codes block 0, or 1 for area 3 (Latria), so a request for 7,1 loaded
       m07_00's list and then waited forever for a block that was never queued (NOW LOADING, area 255,255).
     - Now area 7 uses the block of the request (patches/lifted-code.patch, ppu_recomp_018.cpp, marked NL_BLOCK).
       Every other area, and 7,0, are unchanged. DES_WARP_AT=<s>:7,1,999 plays NL2 (rendered hall, player, no crash).
     - Tested (testenv smoke, build of this branch): NL1 loads, NL2 loads and renders, NL3 void without crash, Boletaria
       (2,0) 76 fps unlimited, 0 crash lines everywhere. Not tested: EU / Asia / Japan lifts (unchanged), a real
       save-based route into NL2 (none exists in the retail game; only the warp helper / mod menu reach it).

321. **The mod menu on Windows (DES_MODMENU=1; branch modmenu-windows, 2026-12-17; US disc, same rules as fixes 251-256: off with boss rush, co-op and other discs).**
   - Why it was off: three Linux / macOS-only pieces. (1) The menu calls lifted functions (player lookup func_004142A8, map lookup
     func_0033BBB8, the lua bindings of the Teleport / Items / Spawn pages) as WEAK symbols; a Windows COFF link has none.
     Now `project/ds_modmenu_guest.h` gives `mm_thunk<ADDR>`, a `ppu_context*` function that sets CTR to the guest address and
     calls `ps3_indirect_call` (the registered lifted function runs, the trampoline is drained); the menu's own frame set-up
     (r1 / r2 / r3.. / LR, restore) is unchanged. Linux and macOS keep the weak references (`#ifdef _WIN32` only adds a branch).
     `player_chr`, `read_where` and the info page, the Teleport / Items / Spawn call tables no longer return nothing on Windows.
     (The research spike ds_modmenu_spawn.cpp stays a stub on Windows; it is test-only.) (2) cellPad.c's pad_modmenu_apply was
     `#ifndef _WIN32`; now it runs on Windows too (patches/ps3recomp-local.patch): the chord and the masking are the same shared
     logic (libs/input/modmenu_input.h); the F10 level comes from the Windows keyboard code (`pad_key_down(VK_F10)`, only while
     the game window is in front or PAD_KEY_SCRIPT holds it, like ps3_host_hotkey), the lock is `__atomic_test_and_set`.
     The pad chord (SELECT + L3, also the keyboard's Backspace + C) is seen on the finished port-0 packet, so the XInput pad,
     the keyboard / mouse layout and PAD_SCRIPT all open it; while open the game sees a pad at rest. (3) `setenv` / `unsetenv`
     (the menu turns the lifted block's DES_EASY on and DES_GOD / DES_MANA_REGEN off before its first step) are `_putenv_s` on Windows.
   - F7 / F9 (Easy / God mode) keep working with the menu on: the lifted per-step block runs after dsmod_step and shares
     ps3_host_hotkey's edge state, so the menu asks first (`win_hotkeys`), toggles ITS settings (the rows show the change) and the
     lifted block never sees the press. The window title's "[GOD MODE - F9]" / "[EASY MODE - F7]" suffix is re-sent from the menu's
     state (the lifted block shows [EASY MODE] at its start because the menu forces DES_EASY=1); with DES_PERF=1 the recording
     suffix is then not shown while the menu is on (the recording itself is unchanged).
   - Launchers: Tauri launcher: the Mod menu row is offered on Windows (data-os "linux macos windows"), `mod_menu` in launcher.ini
     -> DES_MODMENU exactly like omniroll (launcher_ini.rs: game_env, ENV_NAMES, to_settings, sync_changes + a test); the classic
     launcher has a "Mod menu (F10)" box (launcher.cpp, launcher.ini `mod_menu`) in the QoL group. The game itself keeps it off
     for another disc, boss rush and co-op (it says so in the log).
   - **Tested** (Windows, US disc, own build of this branch in testenv\modmenuwin, save at the Boletarian Palace, 1280x720, 60 fps
     mode, PAD_SCRIPT / PAD_KEY_SCRIPT / PAD_STICK_SEQ / the menu's DES_MODMENU_TEST_* hooks, muted, 0 crash lines in every run):
     F10 (key script) opened it (`pad: OPEN key=1`), SELECT + L3 closed and reopened it, Circle closed it; Cross on God mode set god=1;
     R1 x4 cycled Player -> Info -> Teleport -> Items -> Spawn; the panel is drawn over the game (screenshots: Info page with
     live area / position / HP, Teleport page); with the stick held back the player stood still while the menu was open and ran
     again the moment it closed (about 0.3 vs 6 units a second). Through the hooks (same code as the rows): 2x Crest of Vinland
     given after the save-folder backup (16 files; inventory 0 -> 2), a friendly Soldier spawned and Despawn all removed it, spot 1
     saved, "boss,0" put the player at Phalanx's fog and "spot,1" back at the saved coordinates (-91.72 57.41 -52.57 -> -91.69 57.41
     -52.57). F9 / F7 with the menu on: "[des] god mode ON/OFF (F9, mod menu)" and the Easy mode lines, the menu's state line followed
     (god 0/1, easy 100/50/100), the lifted block printed nothing of its own. Regression with the menu off (DES_MODMENU=0, same
     exe): the lifted F9 / F7 still say "[des] god mode ON (F9)" / "easy mode ON (F7)", Boletaria loads and a warp to Northern
     Limit 1 (7,0) loads and renders. Launcher suites: npx tsc --noEmit clean, npx vitest run 98 passed, cargo test 165 passed (3 ignored), including the new mod_menu test and the ENV_NAMES-vs-launcher.cpp check.
   - **Not tested:** a real keyboard F10 by hand and a real XInput pad (a PAD_KEY_SCRIPT F10 and PAD_SCRIPT buttons stand in; an
     earlier run opened the menu with a real F10 press, key=1 with no script, the window was then closed by hand);
     the Windows-only paths on the EU / Asia / Japan discs (the menu is US-only there, init refuses on another TOC and the tested exe
     is the US lift); the Items page's list by hand, Spawn hostile enemies, souls rows; the classic launcher's new box and the Tauri
     launcher's Windows row were not run (the classic launcher is compiled by CI; the Tauri side by cargo / vitest only);
     Linux / macOS were not run (their code paths are unchanged apart from the shared `#ifdef _WIN32` blocks; read, not built).

323. **Europe (BLES-00932): true 4:3 (fixes 248 / 311), the Northern Limits 1 arena (fix 258) and the Northern Limits 2 stage start (fix 320) (branch gap-eu, 2026-12-17):**
   - `patches/lifted-code-eu.patch` had none of the three (it was made before them; fix 311 left EU for want of a disc). Now it has all of them, as the same hunks the
     US patch has. Made with `tools/port_screen_arena.py`, which now takes `--nl <fn 1> <fn 2>` for fix 320's two NL_BLOCK lines (each inserted after the three lines the
     US patch shows before it; the script asserts that those occur exactly once in the function).
   - **The EU functions** (US -> EU; the address map of tools/us2eu_map.py says every one is an identical piece of code, "code" kind, and the script's shape asserts passed
     on them): arena 0003B3B8 -> **0003BFA0** (ppu_recomp_012; the only function in the whole EU lift with `0xC4 << 16`, three times); culling frustum 0012F100 -> 001300C8
     and render matrix from a camera 0012FAB8 -> 00130A80 (ppu_recomp_016); render matrix from arguments 00CD3CE0 -> 00CD5758 (ppu_recomp_074); stage start 00179018 ->
     00179F00 and 0017A158 -> 0017B040 (ppu_recomp_018). The register choices are the US ones (fpr[31] / fpr[11], fpr[0] / fpr[8], fpr[1] / fpr[2]).
   - The patch was **not regenerated** with port_patch_eu.py (it applied to a fresh EU lift as it was; `--check` still says it was made from an older lifted-code.patch: other
     US hunks since then are still missing from the EU patch). The new patch = the old one plus these hunks (diff of the unpatched lift against the edited copy,
     tools/mkpatch_lift.py, the old header line kept); it applied to a fresh copy of the unpatched lift to the same files, and setup's own patch_sync updated an installed lift
     from the old patch to the new one (4 files: ppu_recomp_012 / 016 / 018 / 074).
   - **Tested** (Windows, scratch kit testenv\eukit from the EU disc: the real `setup/run.py install` with the disc zip and its .dkey, jobs 6, then the build; own game copy per
     run, empty save, muted; a first-time start walked by PAD_SCRIPT: START, START, Cross, Down, Cross [Brightness], 14 x Down + Cross [Options], Cross [name Tester],
     4 x Down + Cross [Create Profile], then Cross every 4 s; the tutorial is on screen at about 260 s):
     - The build with the OLD EU patch (baseline): boots to PRESS START BUTTON (English text, Namco Bandai Partners licence line) and plays on to the tutorial;
       `DES_SCREEN=4:3` logs "this build's lifted code has no camera hunks ... the picture stays 16:9".
     - The new build, `DES_SCREEN=4:3 DES_ASPECT_LOG=1 DES_SIZE=1280x960`: no such line; the log has F100 (fov 0.75049, aspect 1.7778 (16/9) -> used 1.33333, far 3000) and CD3CE0
       (16/9 -> 1.33333, main view far 3000; the options / profile screens' own view fov 1.5708) lines, the same numbers as the US; the window picture is a true 4:3 (Options,
       Create Profile, the tutorial with the full HUD and a normal-looking character). 0 crash lines in every run.
     - `DES_WARP_AT=290:7,0,999 DES_GOD=1` from the tutorial: new build opens map/m07/m07_0000.tpf.dcx and m07_0001, shows "Northern Limit 1" with the character in the fog /
       ground (the grey scene of fix 311); the baseline build opens m07_0000.tpf.dcx once and sits on NOW LOADING (Patches, the Hyena) for the 130 s after (A/B, same exe
       otherwise: it is the 0xC4 arena).
     - `DES_WARP_AT=290:7,1,999`: new build opens map/m07_01_00_00 (its arealoadlist, msb, mcg / mcp, l000Xb1.hkx) and draws a hall with the player (the HUD still says
       "Northern Limit 1", as on the US).
     - NL2 A/B: the baseline build, same warp, reads the block-0 list (m07_00_00_00.arealoadlist, .mcg, .mcp), never opens m07_01 and shows the HUD over a flat grey screen
       (no geometry) for the 110 s after the warp.
     - The launcher's true-shape row is now offered for BLES00932 (mac/launcher/src/main.ts noShape, src-tauri lib.rs shape_disc; the classic
     launcher's help text; the English and Portuguese hint strings said "US disc only").
   - **Not tested:** the EU lift on a real second language (the run is English text; the disc has En, Fr, De, Es, It), a long session, 16:10 / 21:9 shapes on EU, the Linux build,
     the EU launcher flow (install from the Tauri launcher), the old EU patch's other staleness (see above).
   - **What the EU patch still lacks (fix 221: there since fix 479; 2026-12-22, both patches compared line by line with the addresses blanked):** fix 221's arm64 code of synth2 (three hunks in SPU program 0010: speed on
     Android and Apple chips only; the Asia and Japan patches lack it too), fix 340's DES_SKIP_NOTICE and fix 366's test level (both US only until fix 486). Nothing else. Regenerating needs an unpatched EU lift
     (the EU disc, setup steps 1-4) and the address map: see tools/port_patch_eu.py.

260. **Randomiser runs: a world and saves per playthrough (tools/make_random.py; 2026-12-16):**
    - Before: one random/seed.txt and one random/gamedata, so every randomiser character shared one world.
    - Now random/runs/<n>/ = seed.txt, gamedata/ (PS3_GAMEDATA_ROOT), settings.txt (`mode=items|enemies|both`,
      `hp=match|own`, written after a good build); random/last.txt = the run built last. DES_RANDOM_RUN=<n> (digits,
      1..9999, anything else stops) picks one, default the last played, else 1. DES_RANDOM_SEED applies to that run.
    - PLAY.bat and the three play.sh read random/last.txt after make_random.py and set PS3_GAMEDATA_ROOT from it.
    - The old seed.txt + gamedata are renamed into run 1 (or the first free number) through random/runs/moving:
      nothing is copied or deleted, a move cut short is finished on the next run.
    - Launchers (Windows, Linux, macOS): a Run box with the runs and "New run" (highest + 1). Picking a run restores
      its mode and enemy HP, and so does starting the launcher (or --play) with the Randomiser chosen. Switching
      Game to the Randomiser brings back the selected run's enemy HP (the Game choice stands). The box keeps its
      choice after the game exits, so a new run that failed to build is not swapped for the last played one.
    - Tauri launcher (mac/launcher): the same Run row (src/runs.ts has the rules, src-tauri/src/runs.rs reads
      random/ and never writes it). The chosen number goes with `play` as an argument (DES_RANDOM_RUN), not into
      launcher.json or launcher.ini; an inherited DES_RANDOM_RUN is removed, one in the extra variables wins.
      A port folder seen for the first time starts on its last played run.
    - Mod menu: its item list is read from the saves' root, so with DES_MODMENU=1 make_random.py makes
      random/runs/<n>/gamedata/modmenu/items.tsv (tools/make_item_catalog.py, when missing or older than the tool).
    - With no usable last.txt the script and the launchers both take run 1, else the lowest run there is.
    - A random/gamedata that is a relative link is not moved as it is (it would break two folders deeper): the run
      gets a new link to the same folder and the old one is renamed gamedata.link. Tested with pretend links only.
    - game_random stays one built copy; its stamp (mode, seed, HP, tool, translation) rebuilds it on a change of run.
    - Checked (Windows): run and move logic on fake folders, including a cut at each rename; game_random built from
      the real game/ for two runs and back (rebuilt each change, "up to date" otherwise, game/ unchanged); the
      classic launcher compiles. Not checked: any launcher window, a playthrough, Linux, macOS (launcher.m not
      compiled).

261. **Pre-release audit of the new launcher and the downloads (2026-12-16):** on Windows, Play and the saves use
     the launcher's own folder; a status query needs Python only (an install from before `deps/python` was never
     offered a rebuild); an update stopped half-way stays pending; the Language box writes launcher.ini `language`
     and installs the translation before Play; the Saves page and the backup before Play follow the Game choice
     (boss rush, each Randomiser run, co-op; each with its own backups folder); rows the Windows build does not
     have are hidden, with Windows cards for mods, keys and Report a problem. Release CI: the launcher_ini test
     on a CRLF checkout; every ZIP keeps `linux/native/input.toml` (android/push_game.sh) and LF scripts. Not run:
     the workflow itself, the window on screen, a Mac.
### Where it stands (2026-10-27)
New game -> Create Profile -> tutorial loads, the opening cutscene plays and gameplay renders the corridor
with the player at the game's own auto-exposure (fix 21) and full sharpness and fog (fix 22). Open problems:
- Sound and music work (fix 29: SPU thread receive_event + PS3_PRIO_START). 60 fps locked with correct game speed (fix 28;
  DES_FPS=30 for the original);
  shield fixed (fix 25). ATRAC on (real dev_flash) no longer stalls boot. Movies skipped (PS3_NO_SAIL). Live input works (fix 24,
  PLAY_DEMONS_SOULS.bat); not yet tested with a physical controller or a long play session.

### Readable copy (2026-10-27)
`readable\` is a separate, buildable copy of the lifted PPU code for reading (README.md there). Its tools
only read port\recompiled; the playable build is untouched.
- analyze.py follows register constants: TOC -> per-module constant pool in .data -> literal (SNC reaches
  strings through pools, not straight from the TOC). An epilogue's `rN = _cs_N` restore must not count
  as a new value, or every pool base is lost (fixing that took string refs 8.9k -> 25k). Strings are
  ASCII / UTF-16BE / UTF-8 / Shift-JIS (Japanese only if real kana/kanji: debug-menu labels).
- collect_names.py: 44,302 of 94,017 functions named -- Lua binding tables (687), Havok RTTI vtables,
  all vtables in 0x1852338-0x18C82A8, vptr-storing ctor/dtors, imports, assert strings, names\manual.tsv,
  and the game's own classes via Dantelion runtime classes: a class's static initialiser loads a
  pointer-to-static X, then the class name (ASCII + UTF-16) and stores both into *X (+0x1C/+0x20); the
  class vtable's slot 0 (GetRuntimeClass) and the runtime-class get-or-create function (stores the
  DLRuntimeClassImpl vtable) also use X. 685 game classes named this way (ExposureReaderEntity =
  vtable 0x01852800, checked by hand; all 747 named game vtables sit within 0x20000 of their
  initialiser). Methods inherited by more than 3 vtables are Shared_vfNN.
- Later the same day: 57,041 named. Runtime-class rule refined -- the class static is the .bss global
  with 2-12 users in the 40 lines before the name; DLRuntimeClassImpl\<T> vtables always have 13 slots
  (others a user stores are the class's own, the largest one a constructor stores); manager classes
  have GetRuntimeClass in slot 2; a name must exist as UTF-16 too and be CamelCase; a vtable more than
  0x40000 from its initialiser is rejected. 840 game classes (PlayerIns, ChrIns, EnemyIns, ChrCtrl...),
  RuntimeClass_\<T>_Init/_Get, Name_SubXXXXXXXX for tied classes without their own runtime class,
  thunks (11k) and single-caller helpers.
- Compilation units recovered (tools\units.py): every SNC unit has its own constant pool, so a
  function's most-read pool base names its unit; 2,052 of 2,110 pools are one contiguous run.
  readable\recompiled is now 2,589 unit files (PlayerIns.cpp, EzStateMapState.cpp, ...) + ppu_prelude.h;
  a method inherited by several vtables goes to the sharing class whose unit defines it.
  Full build 4m45s; same sandbox result.
- Control flow recovered (tools\structure.py, run by apply_names): shared return blocks copied to
  each exit, SNC's out-of-line else blocks moved back, then if/else, do-while, while, for(;;) with
  break/continue; compare shown as a comment on each branch. Gotos 471,344 -> 164,163; 80,956 of
  94,017 functions have none. Each rewritten function is checked by walking both control-flow graphs
  side by side; planted bugs (lost negation, then/else swap, dropped statement, do vs while) are caught.
  Bug found on the way: 'if (CR_EQ(cr7)) return;' (conditional blr, \~900 lines) ends in "return;"
  but is NOT an exit -- treating it as one copied blocks wrongly and the game hung at boot with
  black frames; the checker now has its own exit test. Sandbox: 30 fps, frame 6000 same tutorial
  spot, same null-write messages as the playable build. Leftover gotos: mostly loops SNC enters in
  the middle (goto to the test at the bottom).
- Control flow, round 2: loops entered in the middle (also behind an early-return guard) ->
  for(;;)/while; gotos to a block's join point -> inverted if, moving (or, up to 4 plain lines,
  copying) the code before the join into an else when that removes a goto; search loops (goto to
  the "found" code) -> break with the exit block copied in; out-of-line blocks reached from a nested
  if; guard clauses; dead code after return dropped. Gotos 164,163 -> 128,294; goto-free functions
  80,956 -> 85,260; for(;;) 2,174 -> 7,233; else 15,779 -> 21,212. Check caught one real bug
  (func_0036DA58): a new inner loop wrapped an outer loop's `continue`; loops are no longer formed
  around an outer break/continue. 14 planted bugs for the new rules all rejected. Left: rotated
  while loops whose `continue` jumps to the duplicated top test (needs a provably-idempotent
  re-compare) and big crossing diamonds. Regenerate 48 s, build exit 0; sandbox (own copy of
  testenv): 30.0 fps, frame 6000 same tutorial spot (mean diff 5.2, fog), null writes only from
  guest-fn 0x00A9DD58 like the playable runs (count varies run to run: 1-4).
- apply_names.py writes readable\recompiled with r3/f1/LR, cmpwi(cr7,..), CR_EQ(cr7), CALL() macros
  (readable.h, each expands to the lifter's text). readable\build.bat -> readable\build builds clean;
  the scripted new-game run matches the playable build (same 627 file opens, 30.0 fps, identical menu
  frames, same tutorial spot: readable\playable_vs_readable.png).

### Where it stood (2026-10-26, night)
Clean-cache runs reached ref pos \~100 at best; the particle assert (fix 14) and the Havok queue flood (fix 15)
were the two blockers.

### Where it stood (2026-10-26, late)
**First visible screen** (first_screen.png): the real "Now Loading" screen (Demon's Souls logo + soul orbs)
renders from frame \~120 while the game loads fonts, msg/param banks, sound banks, menus, nowloading*.drb,
envlight/lensflare and parts/*.partsbnd. Loading then stops after parts/bd_f_0000.partsbnd.dcx (99 opens;
RPCS3 continues with bd_f_0000_l, lg_*, common_ghost, fc_m_9900...) and the screen goes black \~frame 660.
Next: find what the 99th-open stall waits on (likely the dir=0 SPURS queue the game polls with
QueuePopBody, or another SPU workload), using the RPCS3 log as the reference.
Unresolved NIDs still seen: cellAudioSetPortLevel, cellSpursLFQueueDetachLv2EventQueue,
cellSpursTaskAttributeSetExitCodeContainer, sceNpBasicGetMatchingInvitationEntryCount.

322. **Northern Limit 2 enemies: they exist but are never activated (collision index -1); an experimental mod activates them (2026-12-17; US lift, mod menu build).**
     - Found in m07_01_00_00.msb (MSB1, big-endian) and SCRIPT/m07_01_00_00.lua (Shift-JIS comments): 21 enemy parts (type 2): 16 x c2120 (the game's name: "Shadow Man",
       translucent, think/NpcParam 212000, 310 HP), c1030 (ent 812, the boss-death dummy), c2130 (Shadow Woman), c4040 / c7050 / c7090. The 29 "unused" parts (type 10 = DummyEnemy) are
       never turned into characters (the character manager holds n = 21 = the type-2 count); they are the unfinished 2nd and 3rd members of the groups of 3 (entity ids 721, 722, 726 ...).
       The lua is complete and expects 13 candelabra (objects 1007-1019, events 20-32): each hides its group (SetDrawEnable false in Second_Initialize) and shows it when the candelabra is destroyed
       (OnEvent_20..32), deaths 40-104 are watched; the "shadow" objects 3020+ do not exist in the MSB. NL1 (7,0) uses the same engine path.
     - Why nothing appears: every type-2 part of 7,0 and 7,1 has collision index -1 (typedata +0x1C); finished maps have real ones (m02_00: 764...; m03_02: 368-401). The game then never activates the
       characters: they stay at 0,0,0 with flag 0x200000 (fl310 ...00200040) even standing 2 m from them (tested at 3 spots). The mod menu's Spawn page also refuses them ("coll -1 -> not").
     - Fix that works (tested): give every enemy part a valid collision index (112, any NL2 collision part, 104-147 in the table; 104-107 and 122-124 made the characters fall into the void at y -1097, 108-121 stood on
       the floor). With it all 21 are active at their MSB positions standing on the floor (y 96.5 / 76.5 / 46.5 ...), flags 0x00190040, and with the lua hide removed they render (translucent figures, screenshot
       testenv/stress/runs/nl2h/shot.png). tools/make_nl2_enemies.py writes mods/50-NL2-enemies-EXPERIMENTAL.zip (MSB + lua); the files it makes are byte-identical to the tested ones.
     - (See fix 344: no AI scripts or navmesh are loaded there; with them they chase and attack.) NOT proven by this fix's test: that they attack or chase (in 18 s with the player 11-13 m away, in god mode, none moved or aggroed; the translucent Shadow Man may need its own trigger / the destroyed candelabra, or a navmesh
       link), that the mods/ loader picks up this archive (tested with a hard-linked game copy, not through game_mods), that the right collision per enemy matters for far groups (they were active from 50-250 m
       away with 112, so probably not), the candelabra objects (1007-1019) and the shadow objects, EU / Asia / Japan.
     - Test aid: DES_MODMENU_TEST_SPAWNPAGE="<sec>:chrs,<tag>" logs every placed enemy's slot, entity id, think / npc, team, HP, flags, position and distance to the player ([nl2] lines).
     - Repro: python tools/make_nl2_enemies.py game; put the zip in mods/; DES_MODMENU=1 DES_WARP_AT=60:7,1,999 DES_TELEPORT_AT=80:140,96.5,-1 DES_MODMENU_TEST_SPAWNPAGE="90:chrs,a" (US disc, mod menu build; DES_GOD=1).

324. **Windows build: tools/lift_opt.py on by default, x86-64-v3 opt-in (branch perf-win-liftopt, 2026-12-21; US lift, 7950X3D pinned to CCD0 with DES_AFFINITY=FFFF, boost off).**
    - setup/build.py passes `-DDS_LIFT_OPT=ON -DDS_LIFT_OPT_PASSES=drain,mem,so,cs,cr` on a Windows host (project/CMakeLists.txt has the same defaults when CMake is run by hand). `DES_LIFT_OPT=0` = off.
      `noalias` stays off: with `__restrict ctx` the clang-cl build hangs at the first guest calls of the boot, cause not found. lift_opt without noalias is the tested set.
    - x86-64-v3 is opt-in: `DES_MARCH=1 BUILD.bat` passes `-DDS_MARCH_V3=ON` (`-march=x86-64-v3 -ffp-contract=off -fno-math-errno` on the lifted PPU + SPU code only; contract stays off because
      a fused a*b+c would round once where the guest rounds twice). cpu_has_v3() (CPUID: AVX2, BMI1/2, FMA, F16C, LZCNT, MOVBE) only warns at build time. A v3 exe refuses to start on a CPU
      without them and names what is missing (DS_REQUIRE_V3 in boot_main.cpp, plain x86-64 code). `port/build_opt/v3.txt` marks a v3 build. The default exe has no such check and runs on any AVX2 CPU.
    - Why v3 is off: it measured the same as the build without it (table), and it would cut out CPUs that are fine today.
    - Measurement (valid route; the first route was invalid: PAD_STICK_SEQ values are 0-255 with 128 = centred, so `0,0,100,0` walked the player off the walkway). Boletarian Palace save,
      DES_GOD=1, DES_TELEPORT_AT=110:-88.37,59.50,-62.08, PAD_STICK_SEQ camera pans (`128,128,190,128` / `128,128,66,128`, 8 s holds), 110 s measured after 14 s. 6 valid runs per build and mode.
      Scripts: testenv/winperf_run/bench2; numbers: testenv/winperf_results.md.
      | build | unlimited fps median | CPU ms/frame (unlimited) | CPU ms/frame at locked 60 |
      |---|---|---|---|
      | base (as lifted, AVX2) | 132.2 | 37.7 | 51.8 |
      | lift_opt | 152.9 | 32.7 | 47.4 |
      | lift_opt + v3 | 153.1 | 32.6 | 47.6 |
      lift_opt vs base: +15.7% fps, -8.5% CPU per frame at locked 60. v3 on top: +0.1% fps, +0.4% CPU per frame at locked 60, within noise.
    - Checks: lift_opt output is byte-identical run to run; tools/tests, setup/tests pass (test_make_mods needs 4 path arguments); mac/tests: the same errors as a clean HEAD~ (posix scripts / wrap_spu_elf on Windows).
    - Not checked: a real CPU without v3, a Linux/Mac build of this branch.

325. **Android controller and audio (GitHub #74): keyboards and mice are not pads, port 0 follows the pad in use, the audio device is reopened (branch android-input-audio, 2026-12-21; compile-checked only, no device test yet).**
     - Cause of the dead pad (from the player's two logs, ISSUE74_ANALYSIS.md, checked against the source): SDL's Android joystick filter admits any device with a d-pad or joystick source, so a gaming
       keyboard and a 2.4 GHz mouse receiver are listed as joysticks with a default game controller mapping. `pad_sdl_scan` opened every such device and gave it the lowest free port: keyboard = port 0,
       mouse = port 1, the Xbox pad = port 2. The game reads port 0 only. With the pad alone it was port 0. An 8BitDo dongle re-enumerates as several devices (new instance ids and names) and each took the lowest free
       port. Nothing on Android moved port 0 to the pad in use (Windows has that since fix 204).
     - `pad_sdl_scan` (deps/ps3recomp/libs/input/cellPad.c, all non-Windows hosts: Android, Linux, macOS): after the open it asks the mapping. A pad has the A button and a left stick or a d-pad
       (`SDL_GameControllerHasButton` A and `HasAxis` LEFTX or `HasButton` DPAD_UP; before SDL 2.0.14 two axes and four buttons of the joystick). Anything else is closed, logged once as
       `[cellPad] SDL ignoring non-pad <idx>: <name> (instance, A button, stick, d-pad, type)` and its instance id remembered (32 ids), so the 1 s rescan does not open it again. PS3_PAD_ACCEPT_ALL=1 turns the
       filter off. The joystick type is only logged: a keyboard with a default mapping reports as a game controller, and rejecting guitar, drum or dance pad types would break titles that use them.
     - Port 0 follows the pad in use (`pad_sdl_follow_port0`, after every poll, under the poll and SDL locks that also hold hot-plug and cellPadSetActDirect). Same rule as fix 204 (pad_xi_route.h's
       `pad_xi_pick_port0`): the pad on port 0 keeps it while it is in use; else the lowest pad in use takes it; nobody in use: it stays, and when port 0 has no pad the lowest port with one moves in. The swap covers controller,
       instance id, GUID history, Nintendo layout flag and this poll's state, so every pad has exactly one port and a reconnecting pad still finds its own. Rumble belongs to the port: both ports are sent their level again,
       which stops the rumble on the pad that gave up port 0. Log: `[cellPad] port 0 <- SDL controller <name> (was port N, instance I; follows the pad in use)`. PAD_PORT0_FOLLOW=0 keeps what a pad got.
     - Audio (deps/ps3recomp/libs/audio/cellAudio.c, SDL backend; the Android parts are `#ifdef __ANDROID__`). Not proven from the logs that a dead stream was ever the cause: both logs show a healthy queue to the end. What the logs do
       show is fixed: (1) the blocks dropped on purpose while the app is in the background counted as the device running dry, and each of those raised the held queue by a block, to 57 ms for the rest of the session
       (the player's log: three trips to the background). The ratchet is now skipped while the app is in the background, while the device is closed, and for 1 s after a stall of the mixing thread of more than 1 s (a frozen
       process); when the app is back the queue is filled to the target with silence at once. (2) A watchdog (audio_stall.h): the queue is looked at every 250 ms; 4 looks in a row with the queue more than 6 blocks
       over the target and not drained by a block, or the device not reporting PLAYING, are a stall; the device is closed and opened again (OpenSL ES allows one at a time), then the queue is refilled. Log:
       `[cellAudio] device stalled (queue N ms), reopening the device`. (3) SDL_AUDIODEVICEADDED / REMOVED for an output device (a Bluetooth or USB pad or headset coming or going) logs the queue level and,
       when it is not within 1.5 s of an open, reopens the device 300 ms later (not in the background). At most one reopen per 2 s; a failed reopen is retried every second, after 5 failures every 30 s (next-allowed time, signed difference; review fix: the 30 s wait wrapped and retried every 5 ms). (4) If the foreground event
       is missed (the background flag would drop every block for good), the flag is cleared 3 s or more after it was set, once SDL's window has the input focus flag (`SDL_WINDOW_INPUT_FOCUS`; review fix: `SDL_GetKeyboardFocus` alone would stay set in the background. SDL2's Android source is not on the review PC, so how the flag follows the activity is not checked). AUDIO_REOPEN=0 turns (2) to (4) off. Windows (WASAPI) is not touched.
       The AAudio driver idea is not done.
     - Tests, no game needed. libs/input/tests/test_pad_sdl_route.c and libs/audio/tests/test_audio_stall.c are plain C and ran here on Windows (clang): the report's device list (keyboard, mouse, Xbox pad, 8BitDo nodes that
       re-enumerate) ends with the pad on port 0, the others ignored and opened once, each pad on one port; the stall rule on a healthy, a dead, a draining, a backgrounded, a paused and a hitching queue, the reopen intervals (also across the wrap of the millisecond counter) and the missed-foreground rule. test_pad_hotplug.c got the two SDL fakes the pad filter needs and runs with PAD_PORT0_FOLLOW=0 (compiled with the NDK clang, not run). libs/input/tests/test_pad_sdl_ports.c
       runs cellPad.c itself over a fake SDL (as test_pad_hotplug.c) and needs Linux or macOS: compiled with the NDK clang (syntax only), not run.
       The Android build of cellPad.c and cellAudio.c compiles with the NDK (aarch64, API 29, -Wall: no new warnings); the Windows (XInput) cellPad.c compiles. patch: regenerated with regen_patch.py; setup/selftest_patches.py passes (fresh apply
       and the update from the previous three versions).
     - Needs a device (nothing was installed on the Thor or the Pixel): keyboard and mouse beside a pad on Bluetooth and on the 2.4 GHz dongle; pad plugged and unplugged while playing; the app sent to the
       background and back (queue back at 20 ms in `[audio-rate]`); a Bluetooth pad connecting while sound plays; the Thor's built-in pad plus a Bluetooth pad.

326. **D3D12: the pipelines the renderer creates are listed and rebuilt at the next start (2026-12-21; branch d3d12-pso-list; not yet built or measured).**
    - The shader disk cache saves fxc only. A pipeline the driver has not cached (cold driver cache) still costs its CreateGraphicsPipelineState when the game first draws with it.
    - File: `pipelines.lst` in the shader cache folder (`scratch\rsx_shader_cache_v*`, or RSX_SHADER_CACHE_DIR). Format and checks: libs/video/rsx_pso_list.h (168-byte records with a checksum).
      A record is the two shader texts (hash + length; the text and bytecode are in the shader cache), the render state apply_render_state reads and the input layout. No resolution scale, no setting and no
      renderer cache key. get_pso() takes a rebuilt pipeline only when what it just produced equals a record, so a stale list cannot give a draw the wrong pipeline.
      A setting or an update that changes a shader text makes a new record; records whose shader files are gone are dropped at start; the newest 4096 are kept.
      Damaged records, duplicates and a cut-off tail are dropped and the file is rewritten. A wrong header or shader cache version starts an empty list.
    - Boot: rsx_live_draw_init starts LD_PSO_THREADS (default 4, at most cores - 1) threads at normal priority and waits for them at most LD_PSO_LIST_WAIT_MS (default 2000, 0 to 10000).
      Then they drop to below normal and finish in the background. `LD_PSO_LIST=0` turns the whole thing off.
    - Priority during loading screens: not changed. The renderer has no loading state. `g_loading` in ds_boss_rush.cpp follows debug prints of the boss rush mod only, and the mod menu's G_LOADING gate
      is a mod menu build's reading of guest memory. Neither is a reliable signal for the normal game. Only the boot wait raises priority.
    - Checked: tests/test_pso_list.c passes; rsx_live_draw.c passes a clang-cl syntax check; patches/ps3recomp-local.patch applies to a clean base and reproduces the files.
    - Not checked: a build, a run, any timing, whether the driver keeps enough of a rebuilt pipeline to matter, a Linux cross build (Proton) and a 2 s wait on the thread that calls init.
    - Measure later (a test copy, never DemonsSouls-play, with nothing else running):
      1. Build: `git checkout --detach d3d12-pso-list` in the test copy, then BUILD.bat (patch_sync puts the new runtime patch on). Check the log for "updating the runtime".
      2. Test program: cd port\build_opt\tests or any empty folder, `clang-cl /W3 <deps>\ps3recomp\libs\video\tests\test_pso_list.c`, run it.
      3. Record a list: start once with `LD_PSO_TIME=1`, play a fixed route (title, load a save, Nexus, one 1-1 walk), quit. Check `pipelines.lst` exists beside the shader cache and keep a copy.
      4. Cold, list off: clear the driver caches (%LOCALAPPDATA%\NVIDIA\DXCache and %LOCALAPPDATA%\D3DSCache; this also makes other games rebuild theirs, so ask first). Keep the shader cache folder.
         Run the route with `LD_PSO_LIST=0 LD_PSO_TIME=1 LD_PRESENT_LOG=cold_off.log LD_PRESENT_LOG_FROM=0 LD_PRESENT_LOG_SECS=0`, stderr to a file.
      5. Cold, list on: restore the copy of pipelines.lst, clear the driver caches again, same run without LD_PSO_LIST, log cold_on.log.
      6. Warm, both: repeat 4 and 5 without clearing.
      7. Compare: the "[pso-list] N of M saved pipelines rebuilt in X ms" line (and whether the wait ran out), "saved pipeline used" lines, "[pso-time] ... create" times, the "draws skipped" count in
         the "[pso-async]" line at exit, psoa / psow / pso notes and frame time spikes in the present logs, and time from start to the first picture. Repeat each at least 3 times.
      8. Failure checks: cut the last bytes off pipelines.lst, overwrite it with random bytes, delete a V_ file from the shader cache, change DES_RES_SCALE between runs. All must start and look right.

327. **Timer slack of 1 ns on every host thread (Linux, Steam Deck, Android; branch timer-slack, 2026-12-21; DOD3_TRICKS.md item 4).**
     - The kernel rounds each sleep and timed wait of a thread up to its timer slack (default 50 us; Android's foreground cgroup profile may use more). The frame is a chain of short hand-offs (guest thread, render, present, SPU jobs, audio clock), each one a timed wait, so the rounding adds up. prctl(PR_SET_TIMERSLACK, 1) removes it for the calling thread; a thread started later inherits it from its creator.
     - Where: deps/ps3recomp/include/ps3emu/timer_slack.h (new) and runtime/diag/timer_slack.c (new), through patches/ps3recomp-local.patch. ps3_timer_slack_init() is the first call in the runner's main (runtime/ppu/tests/boot_main.cpp) and, on Android, in SDL_main after des.ini is read (android/android_main.cpp), before any of our threads start, so every thread made through CreateThread, pthread_create, the SDL threads and the toolkit's PPU/SPU/RSX/audio threads inherits it. As a second line, ps3_thread_name() (called at the start of the audio mix, SPURS, SPU, render, PPU, timer and warm threads) sets it again for the thread it runs on; that part is header-only, so no extra link dependency. Threads made by Java or the system (not by us) keep what the system gave them.
     - On by default. DES_TIMER_SLACK=0 (environment, or des.ini on Android) turns it off. One log line at start: "[timer-slack] 1 ns on the main thread, inherited by the threads it starts (DES_TIMER_SLACK=0 turns it off)" (or "off (DES_TIMER_SLACK=0)"; or "prctl(PR_SET_TIMERSLACK) failed, left as is").
     - Check: about 10 s after the start a one-shot thread asks every thread for its own value. Reading /proc/self/task/<tid>/timerslack_ns of another thread likely needs CAP_SYS_NICE (the first version did that and would have logged "0 not 1 ns, N unreadable", which looks like a pass), so each thread gets one real-time signal (the first free of SIGRTMIN+5..+8) and calls prctl(PR_GET_TIMERSLACK) in the handler. One line, for example "[timer-slack] check: 41 threads: 37 at 1 ns, 0 not 1 ns, 2 real-time (not counted), 2 not verified (name name); NOT VERIFIED". The end is "ok" (every counted thread answered 1), "FAILED: probably moved to a profile that resets the slack" (some thread answered another value) or "NOT VERIFIED" (no answer, e.g. the signal is blocked, or the value could not be read; also no free signal or /proc/self/task unreadable). SCHED_FIFO / RR / DEADLINE threads have no timer slack and are not counted as failures. This is the data for the question whether Android rewrites the slack when a thread changes cgroup (a performance-hint session does move threads).
     - The signal can end one sleep or timed wait early (EINTR) in each thread, once, 10 s after the start. The two guest sleep calls, sys_timer_usleep and sys_timer_sleep (runtime/syscalls/sys_timer.c), now sleep the remainder (syntax-checked with the NDK clang for aarch64 and x86_64 Android; not run). Whether other code here or in a driver mishandles it is not checked. Java/ART threads get it too; how many of them answer is unknown until a device run, so Android may well read "NOT VERIFIED".
     - Windows and macOS: the functions compile to nothing. Not changed: the macOS QoS item (DOD3_TRICKS item 5).
     - Verified here (Windows PC, no Linux runtime): runtime/diag/timer_slack.c and runtime/diag/tests/test_timer_slack.c compile with the NDK clang for aarch64-linux-android30 and x86_64-linux-android30 with -Wall -Wextra and no warnings; thread_name.h compiles for both; timer_slack.c compiles to an empty unit for x86_64-pc-windows-msvc and x86_64-apple-darwin; the patch regenerated with scratch/ds_res/scratch/issues47/regen_patch.py (on ba4d4fc, the fix 324 main) applies to a clean 4e8f3ca8 checkout and reproduces the five files; the .c files also pass with -std=c11. NOT run: the game or the unit test on Linux or Android (no WSL, container or device use allowed in this task).
     - To measure (Steam Deck, then the Thor and the Pixel): A/B with DES_TIMER_SLACK=0 against the default, same save and route (Boletaria or the Valley, 3 minutes each, 5 pairs, alternating the order); take fps and frames over 25 ms per 1000 from the perf recorder (REPORT / perf_report.py; Android: Record performance log). The other project reported +2.29 fps and frames over 25 ms 38.3 -> 17.6 per 1000 on a Deck. Also read the "[timer-slack] check" line on the Thor and the Pixel and note which threads are not 1.
     - Test: cc -Iinclude runtime/diag/tests/test_timer_slack.c runtime/diag/timer_slack.c -lpthread, run once plain (expects main, child and hook slack all 1, a check with waiting threads ok, and a thread that blocks all signals counted as not verified) and once with the argument "off" (expects them unchanged).

330. **A damaged install can be repaired (branch game-repair, 2026-12-21).**
    - Cause: setup.step_game says "already extracted" whenever game/.extracted and EBOOT.BIN exist, so a damaged or missing file was never read again,
      although the README said keeping the image repairs the folder. With EBOOT.BIN gone the whole disc was extracted again over game/, which also put
      1.00 files over update 1.04 while game/.update still said it was installed.
    - setup/repair.py (REPAIR.bat, a button in both Windows launchers): check / repair. The game step now writes game/.disc_record.json (size + sha256
      of every disc file, real names; iso_extract.extract returns per-file hashes, udf_rename.disc_paths gives the names). Older installs make it from the
      image after matching it to the install. Bad files are staged in game/.repair_tmp, all verified, then moved; old ones go to repair_backup/.
    - Update 1.04: tools/ps3_update.py records what it wrote ("written" in game/.update); without that list the package is needed. Translations: files with
      an original in game/*_backup are only checked for being there. Hard-linked copies (game_*) that shared a replaced file are linked to the new one.
    - Without a record the image is proven by the manifest's stream_sha256. Unproven images must match every installed file
      in content, unless --trust-image. check writes no record.
    - AppImage: `repair` command. Only the key file the repair itself fetched is deleted (not setup/cleanup.py's plan).
    - Checks: setup/tests/test_repair.py (small fake discs). Not checked: a real disc or install, a real update package, the launcher buttons.

331. **Rumble stops while the game window does not have the focus (branch pads-ps-rumble, 2026-12-21; unit tests only, no pad test).**
     - cellPad.c keeps what the title last asked for in `s_rumble` and sends zero to every motor while unfocused; requests made then are remembered and not sent. The focus coming back sends the last request again.
     - Windows: focused means the foreground window belongs to the game's process (the on-screen keyboard counts). Checked on every poll and on every cellPadSetActDirect.
     - Linux (SDL window events, host_input_sdl.h) and macOS (hic_tick, host_input_cocoa.h) write `ps3_host_input.unfocused`; the SDL2 pad backend reads it. Android writes nothing, so it does not change there.

332. **DualSense and DualShock 4 on Windows without Steam Input or DS4Windows (branch pads-ps-rumble, 2026-12-21; fake pads and SDL's virtual pad only, no real pad test).**
     - XInput does not see these pads. SDL2.dll is loaded at run time from the exe's folder (pad_win_sdl.h): no link dependency, no headers. Without it, or with PS3_PAD_SDL=0, nothing changes.
     - SDL is started on a thread of its own, which then only handles window messages: SDL's HIDAPI device watcher is a hidden window on the starting thread, and a pad plugged in later is
       noticed only if that thread does so (read in SDL3's SDL_hidapi.c; SDL 2.32 assumed the same, not checked). Started on the cellPadInit thread it would have depended on which guest thread polls.
     - SDL opens PlayStation pads only, through its HIDAPI PS3 / PS4 / PS5 drivers. Its XInput, DirectInput, raw input, WGI and other HIDAPI drivers are off, so an XInput pad is never read twice. Steam Input hides the real pad from SDL itself.
     - DS4Windows can leave the real pad visible beside its virtual XInput pad. Port 0 reads one source, never a mix, and XInput wins: an SDL pad takes port 0 from a connected XInput pad only after 150 ms in use while every XInput pad is idle (pad_win_route.h).
     - XInput slots, the port 0 follow rule (fixes 204-206; PAD_PORT0_FOLLOW=0) and keyboard + mouse are as before. SDL pads take the ports left over. While port 0 is an SDL pad the game shows PS3 button icons.
     - DualShock 3: SDL 2.32 needs a special Windows driver for it. Not tried.
     - SDL2 2.32.10 (zlib licence) comes from SDL's GitHub release, pinned in setup/deps.json (zip and DLL hashes). setup/build.py puts it beside the exe after a build. A failed download prints one line and the build goes on.
     - Tests, no game or pad needed: libs/input/tests/test_pad_win_sdl.c (routing, DS4Windows twin, rumble and focus, no SDL2.dll, and the real SDL2.dll with a virtual DualSense when it lies beside the test), setup/tests/test_deps.py (Sdl2Dll).
     - Not tested: a real DualSense / DualShock 4 (USB and Bluetooth, buttons, sticks, rumble, unplugging), DS4Windows and Steam Input running, the macOS and Linux builds of this branch, the game itself with a pad.

334. **Termux: "could not get the keys ... timed out after 180 seconds" (player report, Europe disc; branch termux-keys).**
    - tools/fetch_keys.py fetches two small files (32 KB and 18 KB; 13 KB and 5 KB with gzip). It had a 60 s socket timeout, one try, no gzip, no output while
      downloading, and setup.py killed it after 180 s with its output captured. urllib applies the timeout to each address in turn and raw.githubusercontent.com
      has 4 IPv4 + 4 IPv6 addresses, so unreachable ones can use up the 180 s. The player's exact cause is not known (no log beyond the message).
    - Now: 20 s without data = retry (4 tries per file), IPv4 and IPv6 addresses alternated, gzip, progress lines, setup.py passes them through (backstop 1500 s).
      SHA-256 check unchanged.
    - By hand: key_vault*.cpp / .h in DES_KEY_DIR, /sdcard/DemonsSoulsRecomp, /sdcard/Download or ~/Downloads are used if the SHA-256 matches.
    - --lift-only (Termux) no longer says "using RPCS3 instead" (RPCS3 does not run there); the failure text says what to do on a phone.
    - setup.py showed only the last line of fetch_keys' error ("They come from: URL"), not the reason; the reason is one line now.
    - A non-ASCII path to a hand-placed file no longer breaks writing the key file; a key_vault file with the wrong
      SHA-256 is named. The phone message for a declined download or full storage says that, not "bad disc".
    - Tested on Windows with a local fake server (setup/tests/test_fetch_keys.py). Not tested on Android / Termux.

335. **Randomiser (enemies): swapped enemies had no AI (player report; branch randomizer-ai; tools only, not run in the game).**
    - Cause: an enemy's AI is Lua. NpcParam.aiThinkId -> NpcThinkParam (battleGoalID, logicId) -> `<id>_battle.lua` / `<id>_logic.lua`,
      and each world's SCRIPT/mXX.luabnd.dcx holds only its own enemies' scripts. make_random.py moved enemies between worlds and
      never touched the bundles. On the US disc, 730 to 817 of 978 swapped enemies (5 seeds) had no script of theirs in their world.
    - Fix: ai_bundles() adds the missing scripts (and those whose functions they use) to each world's bundle, written as
      game_random/.../SCRIPT/mXX.luabnd.dcx.sdat (a plain DCX, as boss rush does; ps3recomp's edat_resolve only uses a .dec cache for NPD files).
      The same 5 seeds: 0 of 978 without a script, 65 to 105 scripts added. goal_list / logic_list are the same in all six bundles,
      and no script differs between worlds.
    - The tool hash is in RANDOM_BUILT.txt, so an existing game_random rebuilds at the next start; same run, seed and enemies.
    - Test: tools/tests/test_make_random_ai.py (made-up data).
    - To confirm in the game: moved-in enemies notice and attack; every world still loads (a bundle grows by up to about 26% of
      script text, and the room in the game's Lua memory is not known); Asia / Japan / Europe discs (only the US files were read).

336. **Randomiser (items): random starting equipment for the ten classes (user request; branch randomizer-ai; tools only, not run in the game).**
    - The classes are CharaInitParam rows 1000-1009 (Soldier, Knight, Hunter, Priest, Magician, Wanderer, Barbarian, Thief, Temple Knight,
      Royalty): their Japanese row names and loadouts are the retail classes, and EBOOT.elf holds the list 1000..1009. No separate rows
      for women (2003-2008 are black phantoms, 0-4 the tutorial's demo characters, 9000+ debug players).
    - random_start() (modes items and both; its own stream 'des-random/start/<seed>/...', so items and enemies for a seed are unchanged).
      Second version (2026-12-22, the user tried the first in the game: it worked, but classes stayed close to their own): no matching of
      types. Each hand the class uses (right, right spare, left) gets a weapon, bow, crossbow or shield; certain are one melee weapon and, for
      a class with spells, one catalyst or talisman of the right kind, each in any hand. Armour in all four places, also for classes with
      none; unisex only (equipModelGender 3). Nothing of the class's own unless nothing else fits (only the Talisman of God of Priest and
      Temple Knight). What another class got is 4 times less likely for the next; the order of the classes is random.
    - Weight: up to the class's own or 2.0 per point of endurance (LOAD_PER_END), whichever is more. Priest, Soldier, Knight and Temple
      Knight start with 2.6 to 3.3 a point, so a light class carries less for its endurance than those. The game's own formula was not read.
    - Requirements: one-handed; a bow, and a melee weapon in a right hand slot, count str x 1.5 (both hands). Ammunition for what is held,
      none without. Spells: same school, exactly the slots the class had (one bigger spell may replace two), faithForGet within its Faith,
      an attack sorcery kept where there was one. Stats, rings, goods unchanged.
    - Pool: weapons and armour in map treasures, GetRateItem rewards, drops of placed characters and ShopLineupParam; no upgraded ids.
      Left out: spells with Magic.param disableOffline (Resurrection, Banish) and weapons with durabilityMax below 30 (Storm
      Ruler 10, Broken Sword 11). A class's own are left out too (above).
    - --start own / DES_RANDOM_START=own keeps the original loadouts; "start" is in RANDOM_BUILT.txt and the run's settings.txt.
      RANDOM_SPOILER.txt has a section per class.
    - Test: tools/tests/test_make_random_start.py (made-up data). On the US disc, several seeds, the written params re-read and checked
      against these rules.
    - To confirm in the game: the creation screen and a new character show the new equipment, attacks and spells work, the roll is as
      before; Asia / Japan / Europe discs (only the US files were read).

337. **Thin rectangle lines round HUD and menu pieces above 1x: DES_UI_EDGE (branch ui-lines, 2026-12-21; on by default since fix 361; run in the game on Windows only).**
    - Cause: the 2D layer is quads cut from texture atlases (menu.tpf), bilinear, one texel per pixel at 1280x720. At 1x every sample is a texel centre. At 2x
      the outermost host pixel is a quarter texel from the sprite's edge, so 25% of it is the atlas texel beside the sprite (more at a corner, up to half at 1.5x).
    - Evidence (Windows dumps of the same menu and HUD at 1x, 2x, and 2x with point filtering): at 2x a light line along the top and bottom of the tab panel
      and dark / light vertical seams inside it and in the HP and stamina bars; none at 1x, none at 2x with point filtering. So it is the filter at the quad's edge, not the
      viewport, the scissor, the present scaling or the blending. Mips and anisotropy: decode_sampler leaves unmipped textures at level 0 and 1x.
      Wrap instead of clamp only matters for a sprite that fills its texture; the cure covers that too.
    - `DES_UI_EDGE` (`LD_UI_EDGE` wins): `off` (0), `clamp` (1, default since fix 361), `texel` (2), `inset` (3), `point` (4). `clamp` stops the coordinate where the 720p picture's
      outermost sample was; `texel` always half a texel inside (differs for sprites the game enlarges); `inset` pulls the UV corners in instead (no extra vertices,
      stretches the picture by up to a texel); `point` is nearest filtering. libs/video/rsx_ui_edge.h says how.
    - Only quads (primitive 8) of the two ds_menu vertex programs, matched on their exact ucode as in fix 250, and only on a target above 1x. 1x and below: unchanged.
      `clamp` and `texel` cut each quad into 3 x 3 (up to 9 times the vertices), so no shader changes and the saved pipelines and shader cache still fit. Such draws
      bypass the vertex cache. The test for a draw that must not be skipped while its shader compiles (6 vertices or fewer, no depth test) still
      sees the game's own vertex count, not the cut one.
    - Direct3D 12: rsx_live_draw.c, ld_ui_edge_kind / ld_ui_edge_apply, right after the fetch and before the topology indices. Vulkan and Metal: the same in the shared
      rsx_draw_engine.c (eng_ui_edge_kind / eng_ui_edge_apply), nothing in either backend. `point` is the sampler: smp_slots there, samplers[0] here. With DES_SCREEN's
      HUD fit the quads are fitted first, then cut.
    - The log says `[ui-edge] mode ...` once, then the first quad draw treated and the first one left alone (a fill without a texture is one, harmless). A UI
      draw that is not quads is not treated and not logged.
    - Tests: mac/tests/test_ui_edge.c (software rasteriser: neighbour share at 1.25x to 4x goes to 0, no pixel lost or drawn twice, the inside unmoved).
    - Not known: whether the start-up logos and the loading pictures use these two programs (if not, they are not treated).
    - Since fix 361 `clamp` is the default; `DES_UI_EDGE=off` is the way back.

338. **Menus with the mouse: title click, System menu, vendor tabs, flicker between rows (branch menu-mouse; unit tests only, not run in the game).**
    Continues 89 and 93. Code: the pointing block in ppu_recomp_086 (lifted-code patches), cellPad.c (Windows and the other platforms).
    - Title: PRESS START (menu parameter 0x14 = 2) asks only for START, and a click was CROSS, or dropped as "no item". Hit state 3 now
      makes a click anywhere START for 3 reports; nothing more until the button is let go, so NEW GAME / LOAD GAME is not taken by the
      same click. Works with DES_POINT=0 too.
    - System menu: func_008AC558(this, r4) was taken for "step, r4 = direction". It is only the step up, r4 = wrap; down is
      func_008AC398. So the arrow could never move the selection down reliably: it stuck on Options, and a click on Load Profile or
      Quit Game waited for a move that did not come and was dropped. Now the row below the wanted one is written and one wrapping step up
      lands on it. Load Profile without a save (+0xF7) and everything but Options with other players in the world (+0xF5) are no items.
    - Category tabs (item vendor, and lists with the same tab bar): the tabs are a dialog of their own (DsMenuDlgEquipListTab), which never
      has the input, so a click there was "no item". Hit state 4 = a tab: the click answers the list's own left / right repeat key
      from the input gate, one tab every 2 steps, until that tab is reached. Empty and dimmed tabs are ignored. Hovering does not switch.
      It gives up when the list does not react, when it goes past the clicked tab, or when the list was without the input for over 10 steps.
      Not covered: the spell list's and the storage's own tab bars, if they differ.
    - Flicker: rows are 3 units apart and a 3 pixel move was enough, so a hand at rest flipped the highlight. The selected item now keeps
      the arrow up to 6 menu units (at most 1/5 of its size) past its edges; other items reach as far, nearest first.
    - Keys, wheel, pad: after one of them moved the selection, the arrow has to move 12 menu units before it selects again (it was 3
      pixels, which turning the wheel does). A move over the selected item is used up, so it cannot act later when the list scrolls.
    - Regions: US, Europe and Asia / Japan 1.04 (same edits, addresses mapped as before). Asia / Japan 1.00: pointing is off there
      (dialogs not mapped), and the title click is not fixed there either.
    - Tests: tools/tests/test_menu_pointing.py (compiles the block from each of the four patches with a fake game),
      libs/input/tests/test_menu_mouse.c in the runtime patch. The real step functions were run in a small interpreter on the US EBOOT:
      every System row from every row, with and without a save; every tab from every tab.
    - To confirm in the game: all of the above (DES_POINT_LOG=1 prints hits and moves).

339. **Launcher: extra mouse buttons, Quality "Custom", first-frame language, the Custom rate line, mods help (branch launcher-fixes, 2026-12-21).**
    - Mouse buttons 4 and 5: no fault found in the Windows Controls page. In Edge (headless, simulated back / forward buttons) they bind as MB4 / MB5
      and the page does not navigate. What did fail: Windows has only five mouse buttons (VK_XBUTTON2 is the last), so a mouse's own software sends the
      others as keys, and the page dropped keys it did not know without a word. Now F13-F24 and the browser back / forward keys (BBACK, BFWD) can be
      bound in the launcher (also in the classic one, until fix 347 took it out) and in cellPad.c (PAD_KEYS), an unusable key is named, and a line says how to set up button 6 and up.
    - macOS / Linux: the game takes Button4 to Button8, but the web view may not report them (WebKit, not checked on a device), so the mouse
      column has a list to pick from while it waits, as the controller column had.
    - Quality "Custom" did nothing: its handler returned, because Custom only named "the values match no profile". It now opens anti-aliasing, sharpening and
      anisotropic filtering under it (the same settings as in the folded picture section) and stays open while they are changed.
    - Language: index.html's fallback words were Portuguese and stood until get_settings answered. They are English now (onepage.test.ts compares them with
      i18n.ts), the page stays hidden (class "booting") until boot.ts has translated it, and lib.rs start_script hands it the saved language before it
      loads. With no saved choice (ui_lang empty, now the default) the first system language the launcher has is used, else English. Existing installs
      have "en" saved and keep it.
    - The line over the "u" of Custom rate: .set-card .opt's padding overrode .opt.sub's indent, so the elbow line ran through the name.
    - Mods: the section says an archive in the mods folder is all it takes and lists the archives there (list_mod_archives, the same rule as
      make_mods.mod_archives), on every system. Same words in mods/README.txt and README.md.
    - Review: with no saved language the trophy names stayed English on a Portuguese system (list_trophies now gets the page's language);
      list_mod_archives ran on the main thread at every focus, where a search for the port folder can hold the window (now off it); the
      mods text says an archive with a program in it is not used.
    - Checks: tsc, vitest, cargo test, selftest_patches.py, and the built page in headless Edge with a stubbed backend. Not run: the launcher itself (WebView2),
      a real mouse, the game, macOS, Linux.

340. **Auto-save notice can be skipped; Shift / Ctrl beside the menu tabs are beige; button icons with menu art mods such as Royal HUD (branch notice-icons, 2026-12-21; read and unit-tested, not run in the game).**
    - **DES_SKIP_NOTICE=1 (off by default; all discs since fix 486).** The notice (menu FMG entry 78, id 45000) is opened by state 2 of the title step (func_0018C8C8; state at +0x8, handler table at
      0x018D1AE4 = state 0). State 3 (func_0018CAC8) sets a byte, waits for the box (menu job 0x11) to be answered, resets the answer (func_007216D0(-1, -1)) and goes on; state 4 only counts;
      state 5 (func_0018C7E0) waits for the save data check by itself. PORT PATCH in state 2: the box is not opened, state 3's byte and answer reset are done, and the state goes to 4. The logos and
      the opening movie are as before. DES_SKIP_INTRO=1 already covers the notice (it presses CROSS on it) and works on every disc.
    - (In all patches since fix 486.) Was not in the Europe, Asia, Japan and 1.04 patches: their unpatched lifts were not on this machine, and the hunk needs the function's text (to find it: the only `| 0xAFC8` in the US lift).
      The setting does nothing there. No launcher checkbox (the launcher was being changed on another branch): Extra settings, or the environment.
    - **Icon colour.** "Ctrl" / "Shift" next to the menu tabs (the engraved L2 / R2 cells of Menu00, fix 91) were drawn in a blue-grey; menu.drb draws those sprites white, so that was the colour seen.
      Now the same beige as the other icons with a dark edge. LT / RT of the Xbox set use the same cells and change too. kbm_icons.py VERSION 3, XBOX_VERSION 2: made again by the launcher or BUILD.bat.
    - **Royal HUD, menus: our side, fixed.** The runtime finds an icon file by the KEY of the texture, a hash of its data. Royal HUD changes other parts of Menu00 (crosshair, slot frames, eyes), so its Menu00
      has another KEY, no file matches and the menus fall back to the PS3 buttons, with keyboard and pad alike. (A textures\replace file is not involved: an icon file always wins over it.)
      Now make_mods.py calls kbm_icons.mod_icons() at each start with mods: for DSFont24_1000 / Menu00 / Menu08 that game_mods has changed it works the KEY out from the file (texture_key = the
      runtime's hash; gives the three known KEYs exactly), draws our cells into the mod's atlas and saves <KEY>_kbm_mod_<name>.png and <KEY>_xbox_mod_<name>.png. Again only when the mods' files, the key
      bindings or the art change, or one of its files is gone (kbm\mod_icons.txt); files of an earlier set of mods are removed when
      another set is played (with every mod taken out they stay; nothing in the plain game has their KEYs). No runtime change.
    - Only cells where the mod still has the game's button are drawn (mean difference up to 4 of 255; Royal HUD's saved-again cells measure 0.0 to 0.42). An atlas of another size is left alone (HD fonts).
    - **Royal HUD, the HUD itself: the mod's own art, not changed.** It has emptied the L / R / square badges of the item slots in Menu08 (FE_key_L / _R / _Square), so there is no button to redraw.
      DES_MOD_HUD_ICONS=1 draws the keyboard / Xbox badges there anyway. The icon beside the area name is eye_BG_s (Menu08 300,276-374,323) + icon_eye_normal1 (Menu00 264,313-303,352): the mod has emptied both,
      because the big eye by the health bar uses the same Menu00 cells and it draws that one in Menu08 instead. Bringing it back needs a change to the mod's art or to menu.drb; not done.
    - Tests: tools/tests/test_kbm_icons.py <usa game dir> <empty work dir> (KEYs, made-up mods); Royal HUD "Big Status Icons" merged by make_mods' own merge_tpf, both settings, looked at as pictures;
      the edited ppu_recomp_018.cpp, also after lift_opt.py, passes clang-cl -fsyntax-only.
    - To confirm in the game: all of it. The other Royal HUD versions were not looked at.

341. **Translations on every disc, and a check script (branch translations-all, 2026-12-21; not run in the game).**
    - Arabic was tied to the USA disc by translation.json ("disc": "US") and by MSG/NA_ENGLISH and FONT/NA_ENGLISH written into the
      scripts. The string ids are the same on all discs. What differs is the folder the executable reads for English: Europe
      MSG/UK_ENGLISH + FONT/EU (its NA_ENGLISH folders are never opened), Asia ASIA_ENGLISH, Japan MSG/ and FONT/ themselves.
      Read from the US and EU EBOOTs and the Asia / Japan 1.04 ones; translations/gamefiles.py has the table.
    - translation.json now has "discs"; the old "disc" still works. A disc that is not listed gets a note that names the ones that are.
    - Fonts: FONT/EU has no room left for 129 glyphs (accented letters), so on that disc they go into its FONT/NA_ENGLISH font (the USA
      one) and the result is installed as FONT/EU. The Japanese fonts have 19-20 full pages; the emptiest other page is used
      when the main one is full, and the baseline follows that font's own.
    - menu.drb: text boxes are found by content, not by index (each release has its own file).
    - A file's .dcx is read before the plain file: update 1.04 replaces only the .dcx, and the plain one next to it is old.
    - Strings kept as on the disc: the copyright line off the USA disc (another publisher); 2 button hints on Europe and 1 on Japan
      (other buttons than on the USA disc).
    - "English" on the European and Asian discs set no PS3_LANG, so the game took the PC's language: a French Windows played in French
      with English chosen. The choice (and any translation) now sets PS3_LANG=en there.
    - tools/ps3_update.py takes an installed translation out before installing 1.04: over it, the two would mix, and removing the
      translation later would bring 1.00 texts back. If it cannot be taken out, the update is not installed.
    - translations/check_translation.py: placeholders, control codes, ids, glyphs of a translation folder. It refuses a
      game folder with a translation installed (it would compare the translation with itself).
    - Side effects while Arabic is installed: FONT/EU without accented letters (names typed with them); on Japan a few kana that the
      disc's own text never uses are overwritten.
    - Tested: tools/tests/test_translations.py (made-up data); the built USA files are byte-identical to those before; built, installed
      and removed again on file copies of the European disc and of Asia / Japan 1.04 (all files back to the original bytes). The
      1.04 trees used the European and USA discs' copies of the fonts (same file sizes in the Asian / Japanese file lists).
      Not tested: anything in the game, the title movie off the USA disc, the Asia 1.00 and Japan 1.00 text and layout.
    - In the game on the USA disc (2026-12-22): right but for the Status tab, where name, sex and class were drawn over their labels (older than this fix). Those
      three boxes are as wide as the row (12 to 336) and drb_rtl.py aligned them right, where the value stands. They stay left now, by string id (FMG 77,
      32000-32002) and box sides, as the creation and profile screens use the same strings in narrower boxes. The bit was tried by hand in the game; the
      script's output was compared on copies of the USA and the Asia / Japan 1.04 menu.drb (same boxes). Europe: the boxes were not looked at.
    - Seen, not changed: make_boss_rush.py eng_dir() and kbm_icons.py eng_dir() use NA_ENGLISH on the European disc, which the game does
      not read there.

342. **Setup downloads: big files come over up to 8 connections (player report: LLVM at 803 KB/s on a much faster line; branch fast-download, 2026-12-21; local test server only).**
    - setup/dl.py fetched every file over one connection. It has no speed limit of its own; the slow part is the route or the host's limit per connection.
    - Now: the first request is the same plain GET. When the answer says `Accept-Ranges: bytes`, has a length and at least 8 MB are left, further connections (one for each
      4 MB, at most 8) take ranges of the same file. An idle connection takes a free range, half of the biggest one, or all of one that hangs (10 s) or crawls.
      Smaller files and servers without ranges: one connection, as before.
    - All write into the one `<dest>.part`, which gets its full size at the start. The missing ranges are in `<dest>.map.part` (saved every second, and at Cancel): a killed or
      cancelled setup goes on from there. A .part from an older version (first bytes only) is continued too. An older dl.py that finds such a .part gets a 416 and starts over.
      Windows fills the .part with zeros up to that size (0.9 s for 264 MB on an NVMe disk; no progress and no Cancel meanwhile). A setup killed in that moment, or a disk
      that gets full there, leaves a .part of some size between: only its bytes before the first hole are used, the rest is cut off (found in review; the update zip may have no checksum).
    - Every 206 must have the right start, length, ETag and Last-Modified. If not (file changed, ranges ignored or refused), the download starts over with one connection.
      The SHA-256 check is the same, over the whole file; a mismatch of a download made of several answers is tried once more over one connection before it is an error.
      A resume answered with 400, 403, 405 or 416 asks for the whole file; the .part is given up only when that really comes (a host that refuses for a while costs nothing).
    - Failures: a connection gives up after 4 in a row (or at once on an HTTP error while others work); fetch() still has its 3 tries, the last one with one connection.
      Text mode, events and error codes are unchanged. `DS_DL_CONNECTIONS=1` (to 8) sets the number.
    - setup/netcert.py: when Windows downloads a file itself (missing root certificate), the Range header is left out: WebClient refuses it, so a resume could not work there.
    - Uses it: LLVM, PortableGit (Android), the update zip, the launcher. Not changed: setup/fetch.ps1 and the launcher's bootstrap.rs (Python 15 MB, MinGit 40 MB, before Python
      exists), RPCS3 (only when the key route fails), tools/ps3_update.py, xwin's own downloads.
    - Tests: setup/tests/test_dl_multi.py (local server: slow, hung, dropped and refused connections, no or wrong ranges, a changed file, cancel, kill, full disk).
      A server with 4 MB/s per connection: 64 MB in 2.3 s instead of 16.2 s. GitHub's release host answers a range request for the LLVM file with 206 and the same ETag (checked).
      Not tested: a whole download from GitHub, the player's line, the launcher's progress bar, Linux / macOS / Termux.

343. **A save is all old or all new after a crash or a power cut (study idea 4; branch safe-saves, 2026-12-21; unit tests only, not run in the game).**
    - Before: cellSaveData.c opened the live files with wb / r+b, and deletes ran at once. An autosave is "delete 02USER.DAT, write 202USER.DAT" (262144
      bytes; the two or three names rotate, seen in the logs), some also write ICON0.PNG and PIC1.PNG. A stop in between left a mix or a cut file, nothing was
      flushed to the disk, and PARAM.SFO errors were ignored.
    - Now (libs/system/ps3_save_txn.h, header-only; cellSaveData.c uses it for every write, delete, PARAM.SFO and PARAM.PFD): all operations of a save stay
      in memory until the game's last callback. They then go into one journal file in the save folder (`~txn0`..`~txn3`, CRC-32 over the whole file), which is
      flushed and read back: that is the point where the save counts. After it each live file is replaced (`~txn.tmp`, flush, rename), deletes
      last, then the journal is broken, flushed and removed. The save files' formats and names do not change.
    - Recovery: at the first savedata call of a run every save folder is checked, and each save or load checks its own folder. A complete journal is applied, an
      incomplete one is dropped.
    - A file another program holds open: tried again for 1.5 s, then the save stays in its journal and the game gets OK. Loads read from the journal,
      later saves include it, and each later save, load or start tries again. A journal that cannot be read at all: save and load return ACCESS_ERROR and touch nothing.
    - The journal is in the save folder so that backups, restores and copies of the folder take it along. The launchers and the mod menu copy whole folders and
      replace them whole; they were read, not changed. If a file is neither the old nor the new content (put there by hand), the journal is set aside as `~txn.bad`.
      The game never sees `~txn*` files. An older build ignores them, so do not go back to one while a `~txn0` is there.
    - Changed behaviour: a save the game ends with an error now changes nothing (before, the files written so far stayed). A folder with no files in
      it is not listed as a save. A second save or load at the same time waits (10 s, then BUSY): both would use the same callback memory. Files whose content is the
      same are not written again. A read-only save file still makes the save fail; a read-only PARAM.SFO or PARAM.PFD just stays as it is (as before).
    - Moving loose saves back (fix 200) also survives an interruption now: PARAM.SFO moves last and the next run goes on.
    - Cost: 4 flushes plus one per changed file. The commit of 262144 bytes + a delete took 26 to 217 ms here on a busy NVMe drive (before: 1 ms), with the two pictures 50 to 84 ms. The log
      says `[cellSaveData] written to disk in N ms`. The game's log shows other file calls between two save callbacks, so it seems to save on its own thread, and on a PS3 this call takes long too; check it.
    - Test: libs/system/tests/test_savedata_crash.c, through the real entry points: a process killed after every disk step, the recovery killed after every step,
      a model of a power cut (any unflushed rename / create / delete lost, unflushed data cut, zeroed or old), every step failing once or from then on,
      files held open, read-only files. With either of two folder flushes taken out, the power model fails, as it should. Run on Windows only; the POSIX code was compiled for
      Android (NDK) and never run. test_savedata_param_sfo.c was adapted.
    - Relies on: a drive that honours a flush, an atomic rename. Under Proton the folder flush (FlushFileBuffers on a directory) is assumed to reach fsync; not checked.

344. **Northern Limit 2 enemies: no AI scripts and no navmesh are loaded for that world (branch nl2-enemies; tools only; run in the game on the USA disc 2026-12-22).**
    - First cause, from the disc and the lifted code: there is no SCRIPT/m07.luabnd (every played world has one). func_0034E338 asks for
      script:/m%02d.luabnd and gets a file object even when the file is missing; func_001419D8 then loads the loose AI list
      (ai:/ai_script.loadlist) only when that object is null, so it never does. The event scripts are asked for by name, which is why the loose
      m07_01_00_00.lua runs. So the Shadow Men (NpcParam / think 212000, 212000_battle + 010000_logic, the same as in Latria 3-2) had no script.
      A log of an older run of the randomiser without fix 335 shows the same rule: the missing AI scripts were never opened as loose files.
    - Navmesh: MAP/M07_01_00_00 has 43 loose nXXXXb1.nvm + n_layout.nvm, but no .nvmbnd, and its .arealoadlist does not name one (Northern Limit 1
      has the file but not the line). The .mcp lists the 43 rooms. n0035B1 has the group bits of n0034B1 in the MSB (a slip: h0035B1 has its own).
    - Collision index: navmesh nXXXX and collision hXXXX cover the same floor (42 of 43 by a rough check of their extents, h0001B1 not confirmed; no enemy is on it), and every enemy stands on a navmesh
      (gap 0.0-0.5 m). Fix 322 gave them all part 112 (h0008B1), whose floor none of them stands on. The finished maps mostly use the enemy's own: of 952
      placed enemies on 16 maps, 651 have the number of the navmesh under them and 36 another number of the same group; 265 have neither.
      A guess, not checked in the code: the game moves an enemy only while the room of its collision part is near the player. The parts 104-107 that
      made enemies fall in fix 322 are rooms 0-3, at the test spot (140, 96.5, -1), so enemies of rooms that were not loaded would have dropped; and with 112
      (37 m away) they may have stood only because they were frozen. It does not explain 122-124 (rooms 18-20, over 100 m away). So
      `--coll 112` is not proof of a good index, only fix 322's state again.
    - Events: the lua only hides and shows the enemies (SetDrawEnable); nothing in it turns their AI on or off.
    - tools/make_nl2_enemies.py now also writes SCRIPT/m07.luabnd.dcx.sdat (shared scripts, the m07 event scripts, AI library, the 4 AI scripts these
      enemies need, copied from the other worlds), m07_01_00_00.nvmbnd, the load list line, each enemy's own collision and the n0035B1 bits.
      18 of 21 enemies: c4040 / c7050 / c7090 point at an NpcParam that does not exist (705000) and stay inactive (322 activated them).
      `--coll 112 --no-ai --no-navmesh` gives fix 322's enemies again (one MSB byte differs, the n0035B1 bits), to try the parts one by one.
    - The bundle is for the whole world: with the mod, Northern Limit 1 and 3 also take their event scripts from it (the same text).
    - NVM (big-endian): u32 1, vertex count / offset, triangle count / offset; vertices 3 x f32, triangles 28 bytes (3 vertices, 3 neighbours, flags).
    - Tests: tools/tests/test_make_nl2_enemies.py (made-up data); on the US disc's files the archive builds and make_mods.py takes all 5 files.
    - In the game (USA disc, next-batch e4512c8, 2026-12-22, reached by teleport): without the mod all 20 characters are inactive. With it the 18 that
      have a floor are active and none fell (322 saw falls with parts 104-107 and 122-124, which include floors now used: h0000, h0018, h0019). All 16
      Shadow Men notice and chase a player in front of them; hits seen from all groups but 762 (it chased, then stayed 3.5 m away for 24 s). They can be
      killed (310 HP each; tried on groups 737, 757 and 750-752, the player's souls went from 3068 to 3494). c1030 (812) and c2130 stand but never act: the disc gives them no parameters. c4040 / c7050 / c7090 stay
      inactive, as meant. Northern Limit 1 and Boletaria still load with the mod.
    - The game's own data, not a fault: they do not react to a player behind them (parameter 212000: hearing 0.1 m, sight 20 m, 120 degrees in all).
    - Not tested: Asia / Japan / Europe, breaking a candelabra, boss events, Northern Limit 3 with the mod, a full walk through the level.

345. **Sound out of sync (player report, Europe disc on Windows, custom 120 fps; branch sound-sync, 2026-12-21): what can make sound late,
     two faults of the output fixed, the delay now in the recording. The player's own cause is NOT known; nothing here was run in the game.**
     - Checked and ruled out:
       - Clock drift between the sound device and our 5.33 ms clock: the queue is steered by 1/16 (6.25%). A model with the device clock off by
         0.02% and by 2% keeps 11-19 ms queued for an hour. Windows never had more than 25.7 ms held + a block, so this queue cannot be 100 ms late.
       - Frame rate and PS3_CLOCK_SCALE: the mixer runs on real time only. 9 recordings of this PC (50-240 fps, 10 to 470 s): game time minus real
         time is within 0.05% outside freezes. The game step is capped at 1/30 s, so under 30 steps a second the picture runs slow, not the sound.
       - Europe's 50 Hz: nothing in the sound path reads the video mode. The synth2 speed-ups (fixes 59, 143, 152) are the same code in the Europe and USA
         patches on x86-64. Asia and Japan 1.00 had no native resampler until fix 486, and only USA had the arm64 versions (fix 221) until fix 479 brought them to all five.
     - What can still make sound late, now measured: (a) synth2 behind: up to 32 commands wait in its queue = 170 ms; it catches up only with CPU to
       spare, and 120 fps leaves less; (b) blocks the game's mixer misses (its queue holds 2 events): music and cutscene voices lose 5.33 ms each time;
       (c) a frozen game step over 100 ms is not paid back (fix 72), so a cutscene's sound is ahead by that much until it ends, as on a PS3;
       (d) the device: Bluetooth adds its own 100-250 ms that no program can count.
     - Fault 1, one hitch raised the queue for good (cellAudio.c, all hosts): the target went up on every block mixed while the queue was low, and
       after a hitch the queue came back only by the 1/16 stretch. One 60-80 ms hitch of the mixing thread: 15 -> 25.7 ms on Windows; 20 -> 41 ms
       on Linux / macOS / Android, 57 after repeated ones; never lowered. Now (audio_hold.h) the target goes up at most once in half a second (the time the queue needs to
       come back), for a hitch over 50 ms only when the queue also ran low in the minute before, and a minute with a block to spare lowers it
       again; each time that turns out too low the wait doubles (to 16 minutes). Repeated hitches still raise the target to its limit. This
       is 10 ms on Windows: real, but too small to be the whole report. (A first version also refilled a low queue with silence at once:
       dropped in review, in the model it made one 60 ms hitch 15-20 ms longer to hear and could cut sound the device still had.)
     - Fault 2, a lost device stayed lost (Windows): after an unplug, a format change or a restart of the Windows audio service, cellAudio paced on
       the clock and stayed silent until the game was started again. Now it opens the default device again (once a second, every 10 s after six
       tries in a row without a device that lasted 10 s; also when there was no device at the start). AUDIO_REOPEN=0 = off. Not changed: when the default changes while the old
       device still works, sound stays on the old one.
     - The recording: one `# <us> snd rate= queue= min= max= hold= delay= dry= late= dropped= missed= gaps= voice= voicelost= reopen=` line a second (dry =
       blocks mixed with under 2.7 ms left in the queue, not always heard) and
       a `sndinfo` line per opened device (bus, format; not its name). delay = our queue + what Windows holds, from IAudioClock. voice = most commands
       waiting for an SPU thread (sys_event_spu_backlog), 1 is on time. The mixing thread only fills a slot, the recording's own thread writes.
       perf_report.py prints a "sound:" block (first / last minute, synth2 behind, events, time lost in freezes, each F8 mark); log_notable.txt
       keeps the [cellAudio] lines. Windows build only (also under Proton); native hosts have AUDIO_RATE=1, with the voice backlog and missed blocks added.
     - Tests, no game: libs/audio/tests/test_audio_hold.c (model, with the old rule as control) and test_audio_wasapi_loop.c (the real mixing thread
       on a made-up device: 80 ms hitch, device gone for 3.5 s, a device that dies at once; the old file never reopens). The same thread on this PC's
       HDAUDIO output, silent, 9 s: queue 15 ms, delay 35-36 ms, back at 35 ms after a 300 ms stop. tools/tests/test_perf_report_sound.py.
       cellAudio.c and sys_event.c pass a syntax check for Android; not compiled for Linux or macOS. setup/selftest_patches.py ok.
     - 2026-12-22, a raised queue came down after two minutes, not one: the half second in which it refills counted as "near empty" and spoilt the first
       minute. That half second is left out now (audio_hold.h). In the model a 30 ms hitch is undone 60.5 s after it; not run in the game.
     - Open, older than this fix: a stall of 10 to 48 ms of the whole program adds silence of about its own length (the Windows loop mixes the missed blocks back to
       back and the game has filled only one of them). Over 50 ms adds none. Cured in fix 378.
     - Next report: "voice synthesis behind" at the marks = CPU; "missed" = the game's mixer starved; delay growing from the first to the last
       minute = the output; all flat = Bluetooth / the TV, or a freeze during a cutscene.

346. **macOS: tools/lift_opt.py on by default, user-interactive QoS on the threads a frame waits on (branch mac-perf, 2026-12-21; NOT run or built on a Mac).**
    - *lift_opt.* mac/rebuild.sh built the lifter's output as it is. It now passes -DDS_LIFT_OPT=ON with drain,mem,so,cs,cr,vscr,vbyte,nan,tail: Android's
      arm64 set (fix 240) without noalias (it hangs the clang-cl build, fix 324). vbyte is in because its NEON form is chosen by __aarch64__, not by Android.
      project/CMakeLists.txt has the same defaults for an arm64 Mac; Linux, Android and Windows are unchanged. `DES_LIFT_OPT=0` turns it off, `DES_LIFT_OPT_PASSES=a,b,...` picks passes.
      Costs: all lifted files compile once more, a second copy of the C++ (about 440 MB) in port/build_mac/lift_opt, and lift_opt.py runs at every configure
      (69 s in one process on the busy Windows PC; the Mac uses all cores).
    - *QoS.* Our own threads asked for no class, so they ran at QOS_CLASS_DEFAULT. ps3_thread_name() on macOS now also asks for QOS_CLASS_USER_INTERACTIVE when
      the name is on the list in include/ps3emu/thread_qos.h: guest main, HighGraphics, ChrInsMan, ChrProxy, Havok and its helper, the sound mixer threads, all
      SPU / SPURS threads, and the frame clock (boot_main's vblank_ticker, which drains the FIFO and draws; named "rsx render" on macOS now). The guest's loading,
      decompression, trophy and network threads stay at the default, but the SPU jobs they start run in the shared "spu job" pool, which is user-interactive. The audio mix thread keeps its real-time policy. `DES_MAC_QOS=0` (at run time) turns it off.
      Log: "[qos] ppu main: user-interactive", or "not set (error N)".
    - win32_compat.c's SetThreadPriority also sets a class, but calls pthread_setschedparam first, which takes a thread out of the QoS system. No thread
      on the list goes through it on macOS, so it was left alone. Do not add such a call to one of them.
    - Checked on Windows only: lift_opt with these passes on the US lift (no writer of g_trampoline_fn left). Units 000, 013, 040, 075, 126, the function table and
      ppu_opt_rt.cpp of the result compile for arm64-apple-macos13 with LLVM 23 and stand-in system headers (not Apple's SDK or compiler). Unit 013's code: 2575 -> 1274 KB. The weak
      reference to ppu_pgcls in spu_coherency.c links to the hidden definition with ld64.lld. mac/tests/test_thread_qos.c's name list passes; its QoS half was only syntax-checked.
      Difference from Android: the lifted code keeps its stack-protector checks here (Android turns them off, fix 240). A small sample shows clang 23 puts the check before the musttail jump.
    - To do on the Mac (repo at this commit, plugged in, nothing else running):
      1. `mac/rebuild.sh toolkit` then `mac/test.sh -R thread_qos` (must pass: it reads the class back), then the whole `mac/test.sh`.
      2. Old code, own folder: `DES_BUILD=$PWD/port/build_mac_nolo DES_LIFT_OPT=0 mac/rebuild.sh build`. New: `mac/rebuild.sh build`. The configure output must say "Lift optimiser: 130 files, ...
         (drain,mem,so,cs,cr,vscr,vbyte,nan,tail)". If the configure step sits for minutes in lift_opt.py, stop it: its worker processes hang (then -j 1 in project/CMakeLists.txt, as on Windows).
         Note the build times and any warning or link error (duplicate or undefined ppu_pgcls, ppu_drain_slow, func_*).
      3. Start `mac/play.sh`. logs/last_run_err.txt must have "[qos] ... user-interactive" for ppu main, ppu HighGraphics, rsx render, spu job, and no "not set". With DES_MAC_QOS=0: no [qos] line.
      4. Play: title, load a save, Nexus, 1-1 to the first gate, one death and reload, one archstone trip, a movie, save and quit. Look for a hang at boot, a crash, wrong
         physics or animation, exploded vertices, wrong shading, missing sound. If something is wrong: DES_LIFT_OPT=0 first; then drop passes from the end (tail, nan, vbyte, vscr) with DES_LIFT_OPT_PASSES.
      5. Speed, same save, standing at the Boletarian Palace start and at the Valley spot, 120 s each after a 60 s warm-up, 3 alternated rounds, DES_FPS=unlimited and then 60:
         A = DES_BUILD=port/build_mac_nolo DES_MAC_QOS=0, B = DES_MAC_QOS=0, C = defaults. B against A is lift_opt, C against B is QoS. Take the frames published a second (mean, lowest second)
         and the uneven share from the window's stats line (PS3RECOMP_HOST_STATS=1), and the game's CPU time over the run (ps -o time).
      6. C for 20 minutes at 60: sound without gaps, menus and other apps still responsive, loading screens not longer than with B.

347. **The classic Windows launcher is gone (branch drop-classic, 2026-12-21; unit tests only, nothing run on a clean Windows).**
    - Removed: project/launcher (launcher.cpp, launcher_res.h, copy_to_root.cmake), its CMake target, its release step and place in the ZIP, the
      "More settings (classic window)" row, and the tests that read its source. The Tauri launcher (mac/launcher) is the only one on Windows.
    - The game build only ever made the classic. A git clone gets the Tauri exe from the newest release (setup/update.py update_launcher, digest-checked) at
      the end of SETUP.bat and of an update, and now also after BUILD.bat when the folder has none or still a classic one (ensure_launcher; never fails the
      build). Building it on the player's PC would need Rust and Node. Offline: a message that PLAY.bat starts the game and the next BUILD.bat tries again.
    - DemonsSoulsLauncher-classic.exe is deleted after an update or build, only when DemonsSoulsLauncher.exe is the Tauri one. Running, or no WebView2
      on this PC (it is then the only launcher that opens; it gets no more updates): it stays, with a message. Desktop shortcuts to it stop working; the message and README.md say so. DES_KEEP_LAUNCHER=1 still means no launcher is downloaded.
    - SETUP.bat: a launcher that cannot be downloaded (bad checksum, antivirus) no longer stops the setup after the game is built; under the launcher it is
      still an error with its advice.
    - An update started by a classic launcher: it closes, its script runs update.py and the new BUILD.bat, then starts DemonsSoulsLauncher.exe. So
      `update.py --check / --install`, PLAY.bat's DES_LAUNCHER without DES_BUILD_CHECKED, and setup/rebuild_window.bat stay.
    - No WebView2: a message box names Microsoft's WebView2 Runtime with its address and says PLAY.bat still starts the game (win.rs no_window_text). A damaged
      WebView2 made Tauri panic with nothing on screen; a panic hook now shows the same box with the error until the window is made.
    - launcher.ini is unchanged; every key the classic wrote is still read and passed to the game.
    - Moved to the Tauri launcher (branch coop-code): Co-op Host asks the router for the internet join code, or says why this connection cannot host, and a
      misspelt join code is turned away before Play. build.rs compiles project/ds_upnp.cpp and ds_joincode.cpp into it (crate cc), so the launcher and the
      game share one word list. The launcher only reads from the router; the game opens the ports.
    - Lost with it (only the classic had these on Windows): the question to make a report right after a
      crash (Report is under Troubleshooting); `--play` with no window, ending with the game's exit code (the Tauri --play opens its window; --exit-with-game
      closes it after a normal end); menu entries for the F12 captures, frame-timing recordings and models folders; the message for a badly typed
      Extra variable; a window on PCs without WebView2.
    - Not checked: a real Windows with WebView2 missing or damaged, a real update from v2026.12.17, a git clone's SETUP.bat, the release workflow.
    - Faults seen in the launcher's pictures of 2026-12-22, changed the same day (built and looked at in the real program on 2026-12-23, see 421):
      the Mac page showed for 0.3 s at every start on Windows. boot.ts now sets the system's rows, its name and the language box before the page, which shows once the
      settings and the first status are in it (after 1.5 s at the latest). The window was white before the page: tauri.conf.json backgroundColor = the page's --bg.
      A refused Join was English and grey: coop.rs join_problem gives a word (empty, list, misspelt, spaces), i18n.ts has the sentences, in the warning colour, and the box is
      marked. The Join box is as wide as the card (longest code 35 letters); a code no longer breaks at a hyphen on the Host page. WebView2 registered but its files gone:
      webview2_ready asks for the version as Tauri does, before Tauri, so only our box comes up.

360. **Randomiser (enemies): at least six enemy types in every block (user: "I swear I see the same ones"; branch randomizer-ai).**
    - Measured over 100 seeds: the draw was fair (33 models, 2.6 to 3.5% of all enemies each), but a block got only max(3, its own type count)
      models, at most 4 new: 3 types for the 116 enemies of m02_00. And four of the 33 are Giant Bearbugs, three Skeletons: 12% bearbugs.
    - pick_types(): MIN_TYPES 6 (or the block's own count if more), NEW_TYPES 6, and models that look alike (LOOKS) share one chance. Each type
      picked is placed at least once. 100 seeds after: 6 to 7 types in every block, the most common one about 23% of a block (was 24 to 52%),
      bearbugs 4%. Two worlds now share a type in a block about 80% of the time (was 25 to 65%): with more types drawn that must rise.
    - Memory: the original blocks list up to 103 MB of character files, six new types add 20 to 56 MB, loaded when the player comes near. Tested in
      the game (Windows, US disc, 60 fps) with a world of only the heaviest models (c2100 c3050 c3030 c3133 c2020 c4020 c2080 c4030) in every
      block: 14 teleports from enemy to enemy in each of m02_00, m03_02, m04_01, m05_01, m06_01 (190 s each). All loaded, drew and
      attacked; no crash, no missing models, 60 fps. A few stops landed outside the map. Not tested: a long play session, other platforms.
    - The enemies of an existing run change with this (same seed, another draw); its items do not.
    - Test: tools/tests/test_make_random_enemies.py.

361. **Crash 1 to 2 s after the start with the saved pipeline list (fix 326); DES_UI_EDGE=clamp is the default (branch pso-crash, 2026-12-22; built and run on Windows: 120 starts, no crash).**
    - Seen in the next-batch tests: 10 of about 93 starts with the list on died with 0xC0000005 or 0xC0000374, or stopped without a message, often after
      "[pso-fail] create hr=0x80004005 / 0x80070057 / 0x8007000E". 0 of 19 starts with LD_PSO_LIST=0 did. (19 good starts alone prove little at that rate: 12% by chance.)
    - Cause: AddRef and Release of an ID3DBlob in d3dcompiler_47.dll are not atomic. AddRef is mov eax,[rcx+8] / inc eax / mov [rcx+8],eax, for blobs of D3DCreateBlob
      and D3DCompile alike. shader_blob_cache_find called AddRef under a shared lock and build_pso called Release with no lock, from four workers that start on the same few
      vertex shaders (a list of 685 pipelines has 38). One lost AddRef and a later Release frees a blob the cache still holds. Then the next user reads freed
      memory (a bad shader for the driver, hence the error codes), calls into it, or frees it twice (heap damage, seen on the driver's own threads).
    - Proof in the logs: three of the crashes are the AddRef in the cache lookup itself, thread rsx_pso_list. In two, rcx is a freed heap block whose first words are the heap's
      free-list links and the call lands on the block itself; in the third, the crash address in the tested exe disassembles to that lookup loop, with 0x10 where the
      blob's function table pointer should be.
    - Not only the list: fix 62's workers and the drain thread, and the preload of fix 63 (AddRef into the cache, then its own Release), had the same race with fewer
      collisions. LD_PSO_LIST=0 is therefore no full cure for older builds. Wine's own d3dcompiler counts atomically (not checked here), so Proton may never have had it.
    - Fix: libs/video/rsx_blob_cache.h. The cache owns its blobs for good and hands out borrowed pointers; nobody calls AddRef or Release on a blob another thread can see.
      A new blob is handed over (rsx_blob_cache_adopt). If another thread was first, the new one is released before anybody has seen it. Only a blob that a full cache turned
      away stays with its caller, who releases it after use.
    - Also: a shutdown with a worker still inside a driver call no longer frees that worker's job, blobs, root signature and device, and it now stops the preload thread too.
      The game itself never runs this shutdown (closing the window ends the process), so it was not part of the crash.
    - Looked at and left: the root signature, the depth format and the device are set before the workers start and never replaced; the input layout is on the worker's own stack;
      list records are checked by hash and range; the finished flag of a rebuilt pipeline is written after the pipeline; a lost device only makes the builds fail.
      A record whose build crashes inside a graphics driver would crash at every start until pipelines.lst is deleted (or LD_PSO_LIST=0). Not seen, no guard added.
    - DES_UI_EDGE (fix 337): unset, empty or an unknown word is now `clamp`. `off` (or 0) is as before. In the game test at 2x, 1.5x and 3x clamp took the light seam of the
      inventory bar from 53 / 105 / 70 (of 255) to 0 / -1 / 0; 1x shows -2. The log always has one line at the first quad draw:
      "[ui-edge] mode clamp (DES_UI_EDGE=not set, the default; off, clamp, texel, inset or point), only above 1x".
    - Tests: libs/video/tests/test_blob_cache.c (threads on the real cache header; `--old` counts the lost references of the old way), mac/tests/test_ui_edge.c.
      Both pass on Windows; `--old 8` shows the lost references. `clamp` was run in the game on Windows (Direct3D 12) only, not on Vulkan or Metal.
    - Game test (2026-12-22, RTX 4090, 834 pipelines in the list, 6 s a start, old and new program in turns). Bad = a crash or a "[pso-fail]" line.

      | Program | Starts | Bad |
      |---|---|---|
      | with this fix, defaults | 60 | 0 |
      | with this fix, LD_PSO_THREADS=8 | 30 | 0 |
      | with this fix, RSX_SHADER_PRELOAD=0 | 20 | 0 |
      | with this fix, a fresh copy of the program each time (cold driver cache) | 10 | 0 |
      | before (d99da58), defaults | 30 | 3 |
      | before, a fresh copy each time | 10 | 0 |

      The three bad ones were the known fault: "[pso-fail] create hr=0x80004005", then a crash on rsx_pso_list or on a D3D background thread, or 0xC0000374 (heap damage).
      With an empty shader cache a 150 s run and the two starts after it were clean (207 of 207 rebuilt). At 2x with DES_UI_EDGE unset the seams measure as with
      `clamp`, with `off` as before, and 1x is unchanged. Not run: an AMD or Intel card, Proton.
    - To judge a start by its log: "N of N saved pipelines rebuilt" is the normal line. "M of N ..., the rest continues in the background" is no fault: the 2 s wait ran out, as the first
      start after a new build or a driver update can do. A crash, a "[pso-fail]" line or a start without any "[pso-list]" line is.

362. **Category tabs with the mouse: no item opens from a tab on the way, one sound for a click (branch menu-tabs; unit tests only, not run in the game).**
    Continues 338. Found by its game test: a click on a far tab of the inventory, then one on an item 0.13 s later, opened an item of a tab in
    between, and the jump played one cursor sound for each tab. Code: the pointing block in ppu_recomp_086 and the sound hook in
    ppu_recomp_046 (lifted-code patches: US, Europe, Asia / Japan 1.04). No change in the runtime (cellPad.c).
    - Cause: the clicked tab is reached one tab every 2 steps with the list's own left / right key. In between the list shows each tab's
      items, and its rows were items for the mouse as always.
    - While the tab is on its way, and for 2 steps after the last switch, no row is an item (hit state 0), the arrow selects none, and the
      list's confirm key (0x88) is answered "not down", so Enter / E and the pad cannot open one either. An item click in that time is
      dropped, unless the tab arrives within the 3 pad reports for which cellPad.c looks again: then it counts for the clicked tab's list. The arrow's row
      is selected when the tab is there. Back, and a click on another tab, work at once.
    - Sound: the switch and its func_0072D970(0) run in the step in which the key was answered (all six lists that call the tab switch
      func_007413E8 do so in the lifted code; seen in the game's log for the inventory and the vendor). des_pt_sound now returns 1 for sound 0 in such a step
      once this click has had its sound, and func_0072D970 returns at its entry. Other sounds, and the d-pad's own tab switches, are not touched.
    - Limits: the move still takes 2 steps for each tab, so from the first tab to the seventh item clicks are ignored for about 0.2 s at 60 fps and
      0.4 s at 30 fps. A second click on the same tab while it is on its way plays its own sound.
    - Not done: a jump straight to the tab (writing the menu parameter). The game first saves the list position under the parameter's old
      value and tells the tab bar by message, so a parameter changed from outside would save it under the wrong tab.
    - Asia / Japan 1.00: pointing is off there, not changed.
    - Tests: tools/tests/test_menu_pointing.py on all four patches (seven broken variants of the change each fail it). The US patch was applied to a copy of the lifted
      files 046 and 086, put through lift_opt.py, and both files compile (syntax check). Europe and 1.04 have the same changed lines but were not applied to
      their lifted code. setup/selftest_patches.py passes.
    - To confirm in the game: the click pair above, and one sound for a far tab, in the inventory and at a vendor (DES_POINT_LOG=1 marks the ones left out "muted").

363. **Breaking many objects at once: test switches and perf log lines (Dr Cage's report: frames drop when boxes break; branch break-objects, 2026-12-22; drop measured on our test level, switches not yet).**
    - What a break does: the game thread swaps the object for its loose pieces, each a Havok body, in one step (func_002484C8). From then on they cost
      the Havok PPU thread and SPU images 6 to 8 (integrate, collide, query) until they rest. The game counts the moving pieces every step (func_0024E0B0) and
      cuts back itself: level = pieces / 200; at level L one piece in 2^L stays in collision layer 14, the rest go to layer 15 (func_00247448); from level 5
      pieces are taken away. Known on Windows so far: in one recording of Palace 1-1 the Havok PPU thread rose from 7 to 21% of a core and the SPU jobs from 159 to
      216%, at 50 fps without a drop. The cause of the reported drops is not proven.
    - Perf log, Windows only (PLAY.bat records every session): "debris <pieces> <level>" when it changes (US disc) and "copies <depth> <depth as colour>
      <own target>" once a second when not all are 0: the full-size copies the renderer made for draws that read the scene depth or the picture they draw into.
      tools/perf_report.py compares the frames with moving pieces with those up to 20 s before and after, and shows the three kinds of copies before an F8 mark.
    - Off by default: SPU_POLL_PEEK_US=<n>: waiters of Havok's SPU lock (fix 245) read the lock word for up to n us instead of renewing their
      reservation without a pause; they never sleep. SPU_POLL_WAIT=1 (sleep, on by default on Android) still wins over it. With SPU_LR_WAIT_STATS=1 the plain
      spin is counted too, and each line ends with the time waited.
    - Off by default: DES_DEBRIS_LOD=<n> (US disc): the game's own reduction, one level per n pieces instead of 200, never above level 4. More pieces pass through each other.
    - Build option: DES_PPU_HAVOK_O2=1 with BUILD.bat (CMake DS_PPU_HAVOK_O2): lifted units 092 105 106 107 (collision agents, broadphase, MOPP, continuous
      physics) at -O2 instead of -O1. Without it the next build goes back.
    - Test: DES_BREAK_AT=<sec>:<radius>[:<max>],... breaks the nearest objects round the player that a hit could break in one step (US disc), through the function
      the game uses for a co-op partner's break. Up to DES_BREAK_HP=<n> hit points, 1 by default. The spot with the most objects is in Stonefang: DES_WARP_AT=50:6,0,999, DES_TELEPORT_AT=85:179,5.5,36.
    - Green summon fog: not reproduced. Read in the code: a draw that samples the picture it draws into gets a copy of the whole target per draw
      (surface_feedback_srv), and a soft particle draw after a depth write one full-size depth pass. Both grow with the internal resolution. Whether the
      fog does either is not known; the "copies" line of a recording at the fog says so.
    - First runs in the game (2026-12-22, test level of fix 366, 7950X3D + RTX 4090, 120 fps mode, 720p window): **the drop shows on this PC.** 1 clean compared run, 2 clean warm-up runs and
      1 run with the user at the PC, all alike; a full three rounds is still to do. 150 objects at once (3,858 pieces): 120 -> 18 fps for the worst half second, frames up to 78 ms,
      normal again after 2.6 s. 50 objects (1,118 pieces): 106 to 108 for the worst half second, frames up to 16 ms. 10 objects: nothing. Without a break (2 runs): 120 throughout.
    - Who works then: the SPU job threads together (about 105 -> 440% of a core in the worst second) and the Havok PPU thread (0 -> 53%); the game thread uses 27 ms in the step that
      breaks 150 objects and about 2 to 4 ms per step after it. Two rows of powder barrels are a different case: 740 pieces, but 120 -> 60 fps for 2.4 s with HighGraphics at 99% of a core.
    - Still not run: the switches above, the -O2 program, the share of lock waiting (SPU_LR_WAIT_STATS), fewer cores, 60 fps, Stonefang, real hits. No default changed.
    - Not tested: the switches in the game; the EU, Asian and Japanese discs have none of the US-only parts.
    - Tests: tools/tests/test_perf_report_breaks.py, setup/tests/test_perf_flags.py.

364. **Android: the performance recorder, and the mod menu on a small screen (branch android-recorder, 2026-12-22; no Android or Windows build made, nothing run on a device).**
    - The recorder of branch android-perf-log (its NOTES number there was 324, which is another entry here) is merged. Row **Performance recording** on the first screen, off by default.
      Guide: docs/ANDROID.md "Recording a performance run".
    - It added weak functions to the shared runtime. Windows object files have none, so a Windows link would fail. Now include/ps3emu/perf_hooks.h has one pointer to a struct of three functions, null unless
      a recorder registers; the variable is defined in the header (selectany on Windows, weak elsewhere), so tests that link one runtime file need nothing new. Off: one load and one branch per place.
    - New: stop from the pad or the screen (the mark held for 3 seconds), a 60-minute limit, no samples in the background and no false hitch after it (flag B in frames.csv, known to
      tools/android_perf_report.py), files closed at the end, addresses / names / passwords left out of info.txt, SHARE RECORDING on the first screen (PerfShare.java: a zip in Download through
      MediaStore and the share menu). PULL_THOR_PERF.bat is PULL_ANDROID_PERF.bat; it takes the game's log only when that log is the run's own. The report tool reads the zip.
    - The hold that stops also makes a mark at its start; the report leaves that one out, marks.jsonl has it.
    - Mod menu: a row on the first screen; the touch controls had no L3 and so no way to open it: a MENU button (it holds SELECT + L3 for 0.3 s). DES_MODMENU_SCALE (percent, Android 135, desktop 100 =
      unchanged), cut to the picture; in the middle while the touch controls show (ds_modmenu_ui.h panel_place). The font is in the APK now; before, Android always drew the 5x7 fallback.
    - docs/ANDROID.md, Termux: how to get the script without the app, the `$` wait, and the paragraph that said releases/latest is the December 5 release (it is v2026.12.17, which has the script).
    - Left out of the old branch's uncommitted work: the hint thread that keeps its session (DES_PERF_HINT_RECREATE) and build_so.sh's DES_ANDROID_CPU; no measurement of either was found.
    - Checked: tools/tests/test_android_perf_report.py (12), tools/tests/test_android_app_glue.py (5), the packing code on a desktop Java with made-up runs, panel_place in mac/tests/test_modmenu_ui.cpp
      (that function only, on Windows), a two-file link and run of perf_hooks.h on Windows, javac against the Android 35 API, and -fsyntax-only of every changed C / C++ file for arm64 Android, all but
      rsx_vulkan_backend.c and the android/ files also for Windows. The recorder's cost was measured on the Thor for its first version only (docs/ANDROID.md).
    - Not checked: any full build, the app on a device, whether the text fits on a real screen, the share menu, the recorder after these changes.
    - Review, same day. Fixed: the app could read "could not start" during the recorder's first moments and drop the MARK button and the stop for a recording that ran; the first frame after the background
      could miss its B flag; a mark or hitch window could reach back over the time in the background; a reused thread number gave a huge CPU time; vblanks were counted twice where the game has a vblank
      handler (vb and vbh lines); the last lines before a stop could be lost; a file that cannot be opened now ends the recording with a message; PS3_RIF_KEY, PS3_OPEN_PSID and OSK_BOX_AUTO are left out of
      info.txt too; SHARE RECORDING makes the zip again when it was deleted and shows the name Android gave it; des.ini lines with spaces around "=" turn the rows on in the app as they do in the game;
      pull_perf.sh takes only a run's name. Checked: the same tests, javac, -fsyntax-only for arm64 Android of the two android/ files, the ring with 4 writers and 1 reader on Windows. No build, no device.

365. **Android: a graphics driver of the player's choice on Adreno, off by default (branch android-gpu-driver, 2026-12-22; compiled for syntax and unit-tested, never built or run on a device).**
    - The first screen has a row "Graphics driver" on Adreno devices (/dev/kgsl-3d0 exists): System, Custom, Choose file. The player picks an adrenotools
      package (.zip with meta.json); no driver is bundled, linked or recommended. DES_GPU_DRIVER=custom in launcher.ini or des.ini.
    - DriverPackage.java checks it before it replaces an installed one: no unsafe path in the zip, no name twice, at most 256 files and 256 MB, meta.json at
      the top with schemaVersion 1, name, minApi and libraryName, every .so a 64-bit ARM shared object, and the driver itself has the HMI symbol Android's
      loader asks for (a Linux build of Mesa has not). Only the top-level .so files are unpacked, read-only, into the app's private storage.
    - libadrenotools 8fae8ce and liblinkernsbypass aa39758 (BSD-2-Clause) are fetched by android/build_deps.sh, pinned by commit and sha256, and built as
      libraries of their own. libmain.so does not link them: libadrenotools.so runs code when it is loaded that crashes on Android 17 (its issue 26), so
      android/gpu_driver.cpp opens it only for a chosen driver, on Adreno, below API 37. A build where it cannot be fetched has Custom and Choose file greyed out.
    - Its README asks for useLegacyPackaging = true, which would unpack the 330 MB libmain.so as well. Instead the two hook libraries it needs are copied
      out of the APK into private storage before the game starts, and that folder is what it is given. Unproven until it runs on a device.
    - rsx_vulkan_backend.c (Android only, three weak hooks): a loader from the app instead of the system's libvulkan; the surface made on SDL's native
      window with that loader (SDL makes surfaces only with the system's); the pipeline cache file named by the driver's UUID as well. With the option off
      the calls are the ones from before.
    - Falling back to the system's driver, with a toast, a log line and a line on the first screen: not Adreno, Android 17+, no driver, load failure, no
      device, no picture surface. libadrenotools quietly takes the system's driver when the file does not load, so /proc/self/maps is asked whether the
      chosen file is really there. For crashes, gpu_driver/state.txt says "starting" from before the load until 300 frames were shown; a start that finds
      it there does not load the driver again until the player chooses Custom once more. An app closed by hand before the picture counts as a failed start,
      and a crash after 300 frames does not. The 300 are counted twice: the game's own flips, and presents that Vulkan accepted with the device not lost
      (the game flips on without either). A wrong or black picture without an error passes.
    - The driver's file is installed as "gpu_driver." + its name. Android's linker answers a load by name with a library that already has that name, and
      SDL has loaded the device's vulkan.adreno.so by then (libadrenotools' hook_impl.cpp has a TODO on it): a package whose file has the same name
      would always have been refused with "Android could not load it". From reading the code, not seen on a device.
    - SDL still loads the system's libvulkan for its window, so both drivers are in the process; only one gets an instance.
    - Tested on the PC: 33 good and bad packages against DriverPackage.java, the fallback rules (static_asserts), all Java against android-35, the changed
      C / C++ and libadrenotools' sources with the NDK's -fsyntax-only, the patch on a clean base. Not tested: the native libraries' build, the APK, any
      device, any driver, and whether a driver other than Qualcomm's helps at all (the Thor is limited by its processor).
366. **Our own test level: a field of things that break and explode (user's wish; branch test-level, 2026-12-22; works in the game: a fire bomb sets off a row of barrels, with sound).**
    - `tools/make_test_level.py` makes the map m99_70_00_00 from the player's game folder: docs/TEST_LEVEL.md. Section 1 at medium size: 305 breakable objects of 16 models, 31 explode, 8,534
      loose pieces, two floor tiles. The layout is the list SECTIONS. Output: a second game folder of hard links (or only the 12 files). No mod zip: a mod would run on the player's own saves.
    - Why area 99: the disc has loadable developer maps there (m99_60_00_00 and others) with loose files and no bundles, block 70 is free, and no player gets there. Floor, collision, navmesh, mcg
      and mcp are m99_99_98_10's (a flat 100 x 100 m square). Changed in them: the map id at 0x10 of the mcp (63460000), its box, and the map name inside the nvmbnd.
    - The MSB is new: floor and collision once per tile, the objects, the player starts (999, -1, 101-103), one hidden character (c2110, NpcParam 211099, entity 400) and one tree node. Every field that
      is not a position, name, id or the player starts' yaw equals a part on the disc (m99_99_98_10; the hidden one m06_00_00_00 c2110_0042), compared byte by byte, but for the objects' draw group 1.
    - Explosions as in Boletaria's script (m02_00_00_00.lua): OnFireDamage on the barrel -> CastPointSpell(400, barrel, 10190 or 10200, 0, 0, 0). Entity ids 2001 on, event flags 13101 on: no script, talk
      script, character script or map event of the disc holds a number in 13086-13499.
    - Effects: SFX/ds_sfxbnd_mNN.ffxbnd is loaded per area by func_00515728(area), and 99 has none, so explosions would be invisible. The lifted function now asks ds_test_level_sfx_area (99 -> 2,
      Boletaria's); every other area is unchanged. US patch only, as for the other US-only test parts.
    - Sounds (measured, see the second session below): the same hook in func_003DDF38(area), which loads ds_se_mNN and ds_bgm_mNN. Both explosion effects (f0096108, f0092001) play sound 96108: the record 4B .. 3E <number> in the .ffx (230 of the
      disc's 243 such numbers are names in its sound banks). s000096108 is only in ds_se_m02 and ds_se_m06; ds_se_m99 holds two names. The unloader func_003DDD28 uses the number stored at +0x10, so it
      unloads what was loaded. o4211, o4215, o4217, o6750, o6751 and o6752 have their sounds in areas 4 and 6: silent here, so they stand only in the sample row.
    - Which way a start looks: along -(sin yaw, cos yaw). Seen in old recordings with the stick held forward: 1-1's start (yaw 175) walks along +z, the Nexus start (yaw 0) along -z. So the
      starts have yaw 180; with 0 the player stood with his back to the field.
    - A way in: `DES_TEST_LEVEL=1` = row "Test level" in the mod menu's Worlds list when the folder has the level; `go` = also there by itself once the save is loaded. DES_WARP_AT=<sec>:99,70,999 works too.
      The saved spots refuse the level, so no spot can lead a normal game into a map it does not have.
    - `DES_BOOM_AT=<sec>:<id>[-<last>][:<behaviour>[:<owner>]],...` (ds_break_test.cpp): func_00446260, the script function above, at the given objects, with a "boom" line in the perf log.
    - Saves: arriving makes an autosave with this map's id. The level needs a PS3_GAMEDATA_ROOT of its own; without one DES_TEST_LEVEL does nothing (the
      program would use ./gamedata, the normal saves). DES_WARP_AT has no guard. On Android the app itself always
      sets PS3_GAMEDATA_ROOT, to the normal saves, so this check passed there: android_main.cpp now drops DES_TEST_LEVEL unless des.ini names the folder (from reading; the level has
      not been tried on Android).
    - `--block 60` writes the same level in place of the disc's m99_60_00_00: the fallback if only the new block does not load.
    - Tests: tools/tests/test_make_test_level.py (18, no game data: sizes, chains reach the next barrel, the way is clear, what breaks is in view, the check finds 18 made faults, a second section, the source stays as it is),
      mac/tests/test_modmenu_world.cpp. A run on the US disc's files with `--check` at four sizes, twice the same bytes. The lifted patch applied to a clean copy of its file, the two project files checked
      for syntax on Windows.
    - First run in the game (a32a3ee, US disc, 60 fps, muted, two runs, exit code 0): the disc's m99_60_00_00 loads, and so does m99_70_00_00. The player stands still (y 1.5 = floor 0), looks at the field,
      305 objects are breakable, whole and on the ground, with a ground texture and a plain grey sky. DES_BOOM_AT at 2001 and 2011: "1 of 1" twice, fire in the pictures, then loose pieces: so the effect
      hook works. Arriving saved the game with the map id 63460000, in the test's own save folder only.
    - Not working in that run: the level's script never started (no print, the .lua files never opened), so a row did not go on by itself: only the barrels within the explosion's reach broke.
      Cause: func_00493E48 looks an event script up among the loaded files and does nothing when it is not there. The files come only from script:/mNN.luabnd, and func_0034E338 skips that request for area 99
      (compare with 0x63 before 0x0034E494). No loose .lua is ever read for events. (The same for area 7: a run of Northern Limit 2 without the mod opens no event script, so what fix 344 says about the
      loose m07_01_00_00.lua is wrong.)
    - Fix: make_test_level.py writes SCRIPT/m99.luabnd.dcx.sdat (shared scripts, the level's two, the AI library and the owner's AI scripts; script_bundle of make_nl2_enemies.py, whose m07 bundle is
      known to work), and the lifted function asks for it when the file is there (ds_test_level_bundle). Without the file the disc's area 99 maps stay as they were.
    - Second session, same day (program of ae98172, 60 fps, muted, every run exit code 0). **The script bundle cures it**: "Initialize m99_70_00_00 end", "31 objects explode". DES_BOOM_AT at 2001 and
      at 2011 broke 20 of 305: both rows to the end. A barrel follows the one before by 0.03 s (perf log), a row of ten takes 0.3 s; there is no half-second fuse.
    - A real fire bomb (Square, no DES_BOOM_AT) from x -5, z 6: 0 -> 10 broken, the whole small row; from z 17: the whole big row, 10 -> 20. The bomb needs 1.8 s from the button to the barrel.
    - Sound, from AUDIO_WAV with loud.py: the bang alone at the already broken barrel 2001 has 85% of its energy below 200 Hz, ten breaking objects 42%; the row of ten is one burst of 4 s. Ten bangs in
      0.3 s reach the limit of the mix for 0.7 s (8% of the samples at 1.0): rough for a moment. Whether the PS3 did the same was not looked at.
    - Back to 1-1 by warp: map 2,0 at its start, its script runs. The floor's seam: walked from z 46 to 83, y 1.50 all the way.
    - Breaking in groups (120 fps): 10 of 10 (220 pieces), 50 of 50 (1,100), 150 of 150 (3,870) in one step, both rows, the nine barrels among the crates, then the last 26: all 305 gone, no crash. That was
      a look, not a speed test. A weapon hit (R2) on a powder barrel only breaks it, the row stays.
    - For the speed test of fix 363 on this level: a short DES_TELEPORT_AT to the side turns the camera. From the start to -12, -45 it ends up looking along -x with the field only at the right edge
      of the picture. A longer way forward leaves it behind the player (to -5, 6 it looked at the rows). Look at a picture before measuring.
    - The user's way in, a copy of his PLAY_TEST_LEVEL.bat run by cmd (muted, saves copied, god mode off): DES_TEST_LEVEL=go brought him to the start point by itself; both rows by fire bomb; out to 1-1 and
      in again: 305 whole; a deadly fall: YOU DIED, back at the level's start with 305 whole. The Fireball spell sets off a row too. The saved pipeline list was on: 1132 of 1132.

371. **A timeline of the frames with many breaking objects, and stack samples on Windows (user's wish: explosions and broken things must not touch the frame rate; branch break-opt, 2026-12-22; built and run on Windows, off by default).**
    - `PS3_FTRACE_DETAIL=1` beside `PS3_FTRACE=<start s>:<seconds>:<file>` also records who woke whom (syscalls that signal, events put into a queue, the store that ended an SPU's reservation), when a task was
      handed to a host thread, waits for Havok's SPU ticket lock, the game step, and the begin and end calls of the game's own profiler (func_00046AA8 and func_00046AB0, empty in the release build but still
      called; hooks in units 011 and 012 of lifted-code.patch, US disc only). Every line has three more numbers: the object, the CPU time (Windows only) and the host thread. The D3D12 backend records Present and
      the render thread's waits round it. Without PS3_FTRACE each hook is a load and a branch. tools/ftrace_report.py of the runtime reads old and new files.
    - `PS3_TPROF=<file>`, `PS3_TPROF_AT=<s>:<s>[,...]`, `PS3_TPROF_INTERVAL_US` (500), `PS3_TPROF_WHO=<PPU thread>` now work on Windows x64: a sampler thread stops each thread that used CPU, copies the top of its stack
      and walks it with the exe's unwind tables. PS3_FTRACE has to record too (its clock and thread names). The names come from a linker map (CMAKE_EXE_LINKER_FLAGS=/MAP).
    - tools/ftrace_frames.py: what the worst frames were made of, walked backwards from Present along the wake-ups; `--totals` also gives waits by kind and SPU time by image. tools/tprof_samples.py: ms of CPU by
      function and thread. Both know the test level's events (b1 b2 b3 chain all). tools/tests/test_ftrace_frames.py runs them on a made-up trace.
    - What it showed at 120 fps on the test level without rest poses (one run each, so rough): with 150 objects broken main waits 43 ms a frame for physics; there the one Havok PPU thread works 15 ms and polls the job
      queue's mutex for 14 ms, and the collide threads have an empty queue for more than half of their time. That led to fixes 375 and 376. In the chain of barrels it is the particles (fix 377).
    - A switch of this branch that made the mutex wait in turn (PS3_TRYLOCK_TICKET) is gone again: fix 375 does it with checks.
    - Not known: how much a recording itself slows a run. 60 fps was not recorded. Not tried on Linux, macOS or Android, where the CPU column stays 0 and the sampler keeps its old form or does not exist.
372. **The drawing side of many broken pieces: native bone palette, pose bones and constant upload, and SIMD vector compares (branch opt-hg, 2026-12-22; compared in the game, speed not known).**
    - Why: in the barrel rows of fix 363 HighGraphics is at 99% of a core, 14.8 to 15.5 ms a frame at about 855 draws, roughly 28 us for each draw more. The goal is under 7.5 ms. What those 28 us
      are is not known yet: no stack samples of that moment exist.
    - Vector compares (always on, runtime/ppu/ppu_vmx.h): vcmpeqfp, vcmpgefp, vcmpgtfp and vcmpbfp now have an SSE4.1 and a NEON form next to the scalar one, like the other operations of fix 54.
      Result and CR6 are the same by proof of the unit test; PPU_VMX_FAST=0 gives the scalar form (with everything else of fix 54). tools/tests/test_vmx_cmp.py: 110,592 special and 52,000,008
      random compares, at -O1 and -O2, against the scalar form and against a second model of the bits: 0 differences. vcmpeqfp 9.2 -> 1.7 ns at -O1. The first form, one call per compare with
      16-byte loads, was slower than the scalar one inside the palette function (a load right after four 4-byte stores waits); two 8-byte loads and the check inlined cured that.
    - `DES_DRAW_NATIVE=0/1/2` (off, on, compare; off by default), project/ds_draw_native.cpp, US disc:
      palette = func_0006DF60 (bones of a draw into the shader's constant shadow, only what changed, with the dirty bits), bones = func_000EF3A8 (the bones of a new pose for one draw entity),
      constants = func_00CFEC70 (dirty constants as commands into the ring to the SPU dispatcher). `DES_DRAW_NATIVE_PARTS`: the sum of 1 palette, 2 bones, 4 constants; 7 by default.
      The commands in the ring are the same bytes in the same order. The write position of the ring moves once at the end of a run, at a wrap and before every wait, not once per command.
      Each function starts with one line, `if (ds_x(ctx)) return;`. Another TOC than the US disc's, or PPU_VMX_FAST=0: the lifted code stays.
    - Compare mode: the native code runs into a buffer, then the lifted code runs and stays, then memory, registers and CR are compared. Every 10 s one line per part, "[draw] compare palette: N calls, N with
      differences, N not compared"; the first 10 differences in full as "[draw] DIFFERENCE". Not compared: a constant upload that would have had to wait for room in the ring.
    - tools/tests/test_draw_native.py takes the lifted text of the three functions from port/recompiled and compares with made-up data, 20,000 cases each, for the plain text and after the lift passes of
      Windows and of the others: memory, registers and the stream a reader takes from the ring are the same, in mode 1 and in mode 2; 200,000 uploads with a second thread reading at the same time.
      11 faults put in on purpose were all found. It needs an own lifted tree, or it skips.
    - Times of the unit test (one core, made-up data, the game was in use at the same time): palette of 28 bones 2,100 -> 200 ns, 1,300 to 1,700 -> 120 ns for a pose, constants of a draw
      about 300 -> 200 ns. Guess from that: 2 to 3 us less per draw with bones, 2 to 3 ms of the 15. That alone does not reach 7.5 ms.
    - Not written: a cache of whole palettes for pieces at rest. One shader's shadow serves many objects in turn, so the palette before is mostly another object's, and comparing the source bones costs as much
      as the native calculation (145 ns when nothing changed).
    - Found, not changed (who marks the bones of a broken object as new): bits 63 and 62 of draw entity +0x90 come from func_000EEE58, the handler of draw command 0x8028. DsModel queues that command in an
      update when bit 0 or 1 of model +0x54 or of +0x50 is set. func_00245AA8, the update of a broken object, sets bit 1 of +0x54 in every step while the object has its physics (object +0x94), also when only one
      of its pieces still moves or none does, and then all bones are copied and the box is made new. When func_001E2D78 counts no moving piece the physics goes and with it the mark. The constructors of
      DsModel set +0x50 to 0; no other writer of +0x50 was found, but not every indirect one can be excluded. So a retired object should cost no new pose, a half resting one costs all of it. A test
      "no piece of this object moved in this step" belongs in func_00245AA8, before the mark.
    - How to measure: stacks first (tools of fix 363, `break_ab.ps1 -Spot testlevel -Mode stacks -Arms base -Rounds 1`) to see whether HighGraphics works or waits. Then DES_DRAW_NATIVE=2 over a whole run: 0 with
      differences in every line. Then 0 against 1, three rounds in turn, HighGraphics' ms a frame during the barrel rows and in the quiet part before. No gain above the spread: it stays off or goes.
    - Not checked: any build, any run, the NEON forms on an arm64 device (see the review). The EU, Asian and Japanese patches have no hooks.
    - Review (second reader, the same day): the lifted text of the three functions read line by line against the native forms; five other random seeds, 100,000 cases for each function: 0 differences. The logic of
      the NEON forms now runs on an x86 PC through tools/tests/neon_shim/arm_neon.h (the intrinsics in plain C; test_neon_forms in both tests): 0 differences. That says nothing about arm64 speed. No fault found
      in the code. For measuring: the tools of fix 363 start the program without PLAY.bat, so their base arm still has DES_DISPQ_BATCH off and is not what a player gets.
    - DES_DISPQ_BATCH=1 (fix 150) is now set by PLAY.bat, mac/play.sh and linux/play.sh (Proton) when the variable is not set; native Linux and Android had it already. In a commit of its own, so it can be left
      out. What speaks for it: fix 150's runs (199 M entries compared at 1-1 and 187 M on the tour, 0 mismatches; 24.7 -> 29.2 pictures a second at 1-1 on a laptop). Not done: a verify run
      (DES_DISPQ_BATCH=3) while many objects break, any run on a Mac. The program's own default is still off: a test that starts the program without a launcher sets the variable itself.
    - **Compared in the game (break-all, 2026-12-22, test level and Stonefang's barrel room, 8 runs):** DES_DRAW_NATIVE=2 gave 0 differences and nothing left out: 6.9 M bone palettes, 42,000 sets of pose bones and
      9.4 M constant uploads in the largest run.
373. **The step in which many objects break: native code for its costly parts, rest poses for the test level (user's wish; branch opt-spawn, 2026-12-22; all switches off, compared in the game, speed not known).**
    - **The test level was harsher than any real map.** From level 5 on (1,000 counted pieces; those of a new break count twice at first, so 500) the game puts most pieces straight to a recorded place of rest: MAP/BREAKOBJ/<map>.breakobj, a record per
      object of the map. Area 99 has no such file, so on our level every piece fell. make_test_level.py now writes one (`--rest-poses on|off`, on by default): recordings of the same models from the 20 real files, the
      flattest first, up to eight in turn. By the tool's own count 8,032 of the 8,534 pieces rest at once in a big break. The game never asks for the file in area 99 (compare with 0x62 in func_0034E338);
      now it does when the file is there (ds_test_level_poses). So speed figures from before this fix and after it are not comparable.
    - Format, checked on all 20 files (read and written back byte-equal): "OBJB", 0x08051701, u32 number of objects, then one bit field over all objects in the order of the MSB, lowest bit first: a u16 with
      the break type in bits 13-15 (1 in 3,647 records, 2 in the other 28; the breaks looked at use 1) and the size, u8 pieces, 8 bytes a piece (direction, angle, place in 1/64 m; the lowest bit set = this piece goes on moving).
    - Perf log (DES_PERF, US disc): "queue <objects> <pieces> <new> <at rest> <out> <level>" for a physics step that puts in, leaves out or takes out ten pieces or more. It answers the open question of whether real maps
      add as many bodies as the test level did. tools/perf_report.py passes over the line.
    - **DES_BREAK_NATIVE=1 the native code, 2 compare, 0 the lifted code (default)**, for three functions; each also alone: DES_BREAK_BATCHADD (func_01242970: up to 64 new bodies into Havok's broadphase),
      DES_BREAK_PAIRS (func_015C1CD0: which new pairs may collide; the game's filter func_001CAD78 worked out in place), DES_BREAK_CLONE (func_001E19F8: layer, friction, damping of a clone's pieces).
      Code: project/ds_break_native.cpp. Anything it does not know goes to the lifted code, with one line in the log. Lists still grow through the program's own functions.
    - Compare: "[break] compare <what>: N calls, N items, N calls differ, N left to the lifted code" at the first call and every 10 s, and the first ten differences in words. The program's own answer counts.
    - The game's memory is the same byte for byte with one exception: with more than 256 bodies open along the x axis the lifted broadphase borrows memory for its own lists and the native one does not, so a list that
      grows in that call can land at another address. The unit test compares contents, not addresses.
    - **DES_BREAK_SPREAD=<n>, off, not the same result:** when more than 600 new pieces wait at the start of a physics step, about n go in, whole objects in their order, the rest in the next steps. Pieces to be taken
      out never wait. Held pieces stand still for those steps, and at level 5 and more they can be put to rest without having moved. For the case that the native code is not enough.
    - Build option: DES_PPU_BREAK_O2=1 with BUILD.bat (CMake DS_PPU_BREAK_O2): lifted units 020 022 097 098 101 102 103 104 105 123 at -O2 instead of -O1.
    - Not written: func_001E1060 (its loop runs over constraints; loose pieces have none, a guess) and func_001E3000 (nearly all calls of other functions, whose order is fixed). What else of the clone is worth it has to
      come from stack samples.
    - Unit test, tools/tests/test_break_native.py (made-up data, needs a compiler and a build folder: DES_TEST_PORT=<port/recompiled>, else skipped): 100 worlds of up to 700 bodies in batches of 1 to 64 and one of 8,000,
      with many equal positions and with markers; 11,932 pairs; 6,199 pieces of clones; all the same. Compare mode finds each of the faults made on purpose. Time there, on a PC in use, so only a rough idea:
      a batch of 64 among 1,000 to 2,000 bodies 228 us lifted, 46 us native; among 4,000 to 8,000 bodies 1,216 and 107 us; a pair 0.081 and 0.049 us; a clone's piece 0.17 and 0.09 us. Against the lifted text
      after lift_opt.py, which is what the Windows build uses: 180 and 46 us, 970 and 112 us, 0.070 and 0.038 us, 0.107 and 0.073 us.
    - **Review of the same day, three faults corrected, none of them seen in a run:** (1) ds_break_native.cpp did not compile in a Windows, Mac or Android build: it read ppu_mm's spans, and the ppu_recomp.h that
      lift_opt.py writes has none. (2) A list grew with the r2 of the wrong module: 01099730 and 01099810 are reached through 0117F548 and 01180A68, which change r2. Those two functions and the memory functions
      they call do not read through r2, so it would probably have done no harm. (3) A body in the broadphase whose x range is the wrong way round (a NaN in one end) stopped the native walk, and every pair after it was
      lost: a piece could have fallen through the floor. Now a new box like that goes to the lifted code, and an old one costs no pair. The unit test runs with both headers and checks all three; it also has NaN, infinity,
      denormals and minus zero in boxes and friction, and a made fault for the pair filter's compare mode.
    - Checked against the program file in the review: the filter's class table, the constants of the broadphase and the clone, and that all 1,102 recordings of our models have as many pieces as the model.
    - Other tests: tools/tests/test_make_test_level.py (25, with DES_TEST_GAME also the real files), setup/tests/test_perf_flags.py. The patch applies to clean copies of units 020 027 105 123; the four units after
      lift_opt.py and both project files pass a syntax check; CMake configures with the option on.
    - Not checked: any build or run of the game, the poses on screen, the compare modes on real breaks. US disc only: the other discs' patches have no hooks, so the switches do nothing there.
    - **Compared in the game (break-all, 2026-12-22; test level with and without rest poses, Stonefang's barrel room near 80.0, 39.8, 97.2; DES_BREAK_NATIVE=2): 0 differences.** Largest run: 7,570 bodies into the
      broadphase, 370,245 pairs, 35,564 pieces of clones. None left to the lifted code, but for ten pair calls at the start (a world with hkpNullCollisionFilter).
    - **Found there: the pair filter never took a call.** The filter of a map's world is a list (hkpCollisionFilterList, func_0102F480) of Havok's filter for bodies joined by a constraint (func_0131A590) and the game's own. ds_brk_pairs
      knows that list now. A pair that a constraint joins is asked of the program, since the constraint's kind is a virtual call away; it did not come up in any run (counter g_asked: 0). In the unit test, which now has such a list and joints:
      0.135 us a pair lifted (after lift_opt.py), 0.080 us native.
    - **Rest poses in real maps (the question of the queue line): yes, they are used, but only from level 5 on, and a real hit counts its pieces once.** func_002484C8 (the break) and func_00245AA8 (the object's step) both add to the count
      (+0x268 of the object manager), so pieces broken by a script at the top of a step (DES_BREAK_AT) count twice in that first step, and 500 are enough. Pieces broken by an explosion or a weapon were counted once in every run: 1,000 are needed.
      Stonefang, 26 barrels blown up in one step by the game's own explosion: 1,060 pieces, count 1,030, level 5: 553 moving, 477 at rest. One barrel there: 5 objects, 200 pieces, all moving. A thrown fire bomb: 125 pieces, all moving.
      Fireballs and swings on the test level: up to 88 new pieces a step, all moving. DES_BREAK_AT at Stonefang: 21 objects, 705 pieces: 139 moving, 566 at rest; 29 objects, 531 pieces: 301 moving, 230 at rest.
    - The test level with rest poses behaves alike: 1,118 pieces by DES_BREAK_AT: 59 moving; 3,858: 257 moving (3,723 on the level without poses); nine explosions in one step, 1,649 pieces, count 1,409: 211 moving.
      So the worst a real hit leaves moving at once is a break of just under 1,000 pieces, all of them; a test with DES_BREAK_AT is gentler than that from 500 pieces on.
374. **Physics on the SPUs after many objects break: float mode and loop rewrite, both OFF until measured (branch opt-physics, 2026-12-22; compared in the game, speed not known).**
    - What it is for: with some 700 moving pieces the Havok SPU images 6, 7 and 8 take most of the step. Two things from the user's Dark Souls port, neither changes a bit of any result.
    - **Round toward zero (`runtime/spu/spu_x86_rz.h`)**: a lifted run has MXCSR at round toward zero + flush to zero + denormals are zero, so an SPU single precision op is one host op and one compare
      in place of two double precision halves with an error term. The odd lanes (extended range, saturation) go through a vector fix-up or the old exact form out of line. CMake `DS_SPU_RZ_ONLY` (to ship), `DS_SPU_RZ_SELECT`
      (both forms, `SPU_FLOAT_RZ=1` at run time; a branch at every op, not for timing), `DS_SPU_RZ_CHECK` (every 7th op also done the exact way, `[spu-rz-check]` lines); BUILD.bat: `DES_SPU_RZ=1|select|check`.
      Needs AVX2 + FMA3: boot_main.cpp asks at the start (`DS_REQUIRE_FMA`). It is for all SPU images, not only 6 to 8, because the mode belongs to the run.
    - Who else does float math in a run, and why it is right in the mode: the interpreter and spu_channels.c are built with the same forms (without them the exact fma's error term would be wrong); double precision
      puts the default mode back around itself; conversions, estimates and compares are integer or exact; image 10's ramp and resampler use the per-lane forms, which give the same bits in both modes (tested); timing
      doubles only go to logs. The mode is entered and left in spu_run_with_halt, which every way out passes, a halt too. An SPU task makes no guest PPU call. On native Linux a thread started from inside a run inherits the mode;
      those are SPU threads, which set it again anyway.
    - **Loops as C loops (`tools/spu_regions.py`)**: at configure time it writes `<build>/spu_opt/<image>/spu_recomp.c` with every loop of plain blocks as one function, SPU registers in locals, and only the first
      entry behind SPU_DIRECT's checks. `port/spu` stays as it is. CMake `DS_SPU_REGIONS=ON` (images 6, 7, 8) or a list; `DS_SPU_REGIONS_BLOCKS=N` also takes straight blocks of N or more statements; BUILD.bat: `DES_SPU_REGIONS=1`,
      `DES_SPU_REGIONS_BLOCKS=40`. 47 / 122 / 52 loops in images 6 / 7 / 8, and 69 / 87 / 81 blocks with N = 40. It takes only statements it knows: no channel, DMA, call, stop or fence is ever inside. Every backward
      edge has a compiler barrier, so a loop that waits for memory reads it again each round. The files it writes also use one pshufb per local-store access, a shufb without byte swaps, and no SPU_LS_WATCH probes.
    - Compare build: `DS_SPU_REGIONS_CHECK=ON` (`DES_SPU_REGIONS_CHECK=1`): every 251st entry of a thread (`SPU_RG_CHECK=N`, better a prime) runs the lifted blocks and the region on two copies of one snapshot, then compares registers, local store and exit; the real run comes after that, so a write by another thread is no false difference and is not undone. `[spu-rg-check]` lines every 10 s ("not compared" = ran too long).
      `SPU_RG_DUMP=<folder>` writes real entry states for `spu_regions_main.c replay` (game data, never commit them).
    - Tests: test_spu_float_rz_x86.c (three builds), test_spu_float_exact.c, test_spu_float_est.c, test_spu_shufb_direct.c, tools/tests/test_spu_regions.py (a made-up image; two spoilt rewrites are found), and
      spu_regions_main.c on all 12 images with random registers and local store: every region against its lifted blocks 0 different, and the lifted code of the exact and the round-toward-zero build gave the same hash
      for every region and every plain block. With all switches off the compile flags of all 332 files are the ones of before, and image 3, spu_channels.c and spu_interp.c compile to the same instructions.
    - Found in the review: with one operand known at compile time (ilhu / iohl constants near 2^-126) clang dropped the step that turns a flushed -0 into +0, because it does not know the mode (1036 wrong results in a table of edge values, 0 now;
      the result of every lean op now passes an empty asm too, test part 4). An SPU image nobody lifted runs in the interpreter without spu_run_with_halt (spu_run_interp_job; the game has none): it now enters the mode as well.
    - Not done: a compare of whole jobs from saved local store (a job of these images takes locks; the two compare builds replace it), the same for arm64, any timing. The rough times the random test prints say little;
      they show no large gain for the loops alone (guess: the gain, if any, comes from the checks between blocks and the float forms together).
    - Read only, the lock: images 6, 7 and 8 hold the same lock library: ticket lock take (image 6 0x178C8-0x17A0C, image 7 0x11CC8-0x11E0C, image 8 0x13FE8-0x1412C) and give back, a semaphore that waits for a lost reservation
      (0x177B8 / 0x11AF8 / 0x13E18), a routine with two atomic updates in a row (0x17C00 / 0x12000, a job queue by its shape: a guess); 7 and 8 also another set (0x0F040, 0x0F700 / 0x12018). In our runtime a GETLLAR of a line not yet held, a PUTLLC that changes the line, and adding or removing a sleeper
      take the program-wide lock; re-reading a held line and a PUTLLC of the same bytes do not. SPU_LOCK_SITES names the host caller only (all of these come out as the GETLLAR or PUTLLC entry), so it gives the share, not the SPU routine.
    - Read only, the PPU part: func_012905B8 (broad phase of a list of bodies, one island: a guess) has one loop per body (StGatherAabbs: 8 bytes unpacked and 6 words written, func_011AFAB8 only for a body whose stored box is empty), then one sweep call, then per pair work in
      func_015C1E98 / 015C1C10 / 015C1CD0. Before it adds or removes agents it spins on a byte (0x01290880) until the export of an SPU job is done, so part of its time is waiting and no PPU change helps that. func_011DE908 (after the jobs) works
      per pair between islands and not per body: duplicates, a quicksort with a called comparator (0x011DC480), one agent added per pair (func_011F3FF0, func_011E8B28, func_0122EFE8, func_0128FD68), one removed per pair (func_0122EE70, func_011E91C0); then the post-collide callback. The names of the parts are the game's own timer names.
    - **Compared in the game (break-all, 2026-12-22, test level and Stonefang):** the DS_SPU_RZ_CHECK build: 0 differences, and no float op outside the mode; at Stonefang alone 152 x 2^22 ops compared.
      The DS_SPU_REGIONS_CHECK build: 0 different, none left out, also with every single entry compared (10.3 M entries). 205 of the 459 rewritten pieces ran in those two places; the other 254 are proven by the random test only.
375. **The lock of Havok's job queue in turn, and waking its SPU threads at once: three switches, all OFF until measured (branch opt-lock, 2026-12-22; compared in the game, speed not known).**
    - Where it comes from: in the profile of a big break the Havok PPU thread works 14.9 ms a frame, polls the lock of the job queue for 13.7 ms and waits 15.1 ms for other things; the collide threads together calculate 65 ms and find the queue empty for 79 ms.
    - **The lock.** An hkCriticalSection: +0 CellSyncMutex (u16 freed, u16 order), +4 how often held, +8 owner thread, +0x10 an lwmutex. Enter takes the lwmutex, then loops cellSyncMutexTryLock / sys_timer_usleep(1). TryLock works only when nobody holds
      the lock and nobody waits; the SPU side (images 6, 7, 8) takes tickets, so with five SPU threads at the queue the PPU thread hardly gets in. The lwmutex means that at most one PPU thread waits at a ticket lock.
    - **`DES_LOCK_TICKET=1`** (project/ds_lock_native.cpp): the call takes a ticket and comes back when its number is served, like cellSyncMutexLock. It pauses for 50 us, then gives the core away between looks, after 2 ms it naps 0.2 ms (the runtime's precise timer). `=2` also checks at every turn that the owner field is
      empty ("WRONG TURN" lines). `DES_LOCK_LOG=1` prints counts and waits per caller every 10 s (mode 2 always does). It hangs on the import (ps3_hle_register_fast), so it needs no patch of lifted code and should work for every disc and on ARM (nothing has run in a game yet).
    - Which calls: only those whose guest code around the call is that endless loop, compared instruction by instruction at run time, the branch back included. In the US program 104 of 113 calls (the programs of the Asia and Japan discs have the same 104), the four of the job queue among them (return addresses 010D3B44, 010D0F8C, 010CF834, 010D000C). The other nine
      are loops too but branch first; they keep the old way. A try that may give up is never turned into a wait.
    - Why no deadlock is added: the only new waiting is that of threads with later tickets for the PPU thread W. W waits only for those before it, and the later ones waited for those anyway; W holds nothing that it did not hold in the try loop. So a circle through W was a circle before.
      Lost wake-up: semaphores and their waiting counts change only under the lock, by the same code as before.
    - An abandoned ticket would stop every later taker for ever. It cannot happen: the wait is native, runs no guest code and ends only with the turn or the program. If the mutex is made new (Initialize) during the wait, the number is outside [freed, order) and W takes a new one.
      More than 2 s of waiting prints one line with the numbers.
    - After a wait the call takes the lock-line lock once before it comes back (review, 2026-12-22). An SPU's release is a copy of 128 bytes under that lock, with the lock word at its front: the new number can be seen before the copy is over, and on ARM before what the SPU wrote
      earlier. TryLock changed the word under that lock and so could not come back too early. The first version of this fix could; a guess is that x64 would never have shown it.
    - What the SPUs see: the word changes once, order + 1 with freed untouched, under the lock-line lock and with the notice to reservations, as cellSync.c does it. That is their own take, bit for bit, so GETLLAR never reads anything else and PUTLLC fails if it was in between.
    - The price: if Windows takes the core from W just when its number comes up, the SPU threads behind it wait. Before, a try never held anyone up. This may show with few cores: measure with a small affinity mask too.
    - **`DES_JOBS_WAKE=1`**: a collide entry holds many parts and each taker cuts off its share (func_0121D0A0), but a new entry wakes one SPU thread, which wakes the next after it had the lock, and so on. Now the entry wakes as many sleeping threads as there are tasks in queue 4, less the wakes already
      on their way. Under the lock, through the game's own func_010D4808, and each wake is taken off the waiting count, so count and semaphore stay in step. A thread that comes too late goes back to sleep, as it can today. The price: the extra wakes are sent while the lock is held, up to four more, so it is held longer (not timed). `=2` only counts. Hooks in func_010CF7A8 and func_010CFEE0.
      Entries, their order and what a task calculates stay the same; which SPU thread does which part does not, and it depended on timing before.
    - **`DES_JOBS_ORDER=1`**: the PPU thread looks into the queues in the order own jobs, integrate, broadphase, collide (policy 0 of func_010CE738). Only it can do broadphase, and collide jobs come after that, but it may be busy with an integrate job that an SPU could do. The switch sets
      the program's own policy 1: broadphase before integrate. **This is another order of work, so no compare mode is possible.** With policy 0 a broadphase job already runs beside unfinished integrate jobs of other islands whenever that queue is empty for a moment, so no new pair of
      jobs overlaps (read from the code, not tested). The PPU thread also spins in func_011E49F8 and func_012905B8 until the solver's export is done; those spins may get longer and eat the gain. Try it last.
      Correction (459): in its steps the game sets policy 2, not 0. This switch replaces only policy 0, so it does nothing there; the PPU threads do no integrate or collide jobs.
    - Not done, and why: larger maxSectorsPerCollideTask (nobody has shown that it fits the local store, and it gives fewer tasks to share out); more Havok PPU threads, or broadphase on other threads (memory per thread, and the order of the results changes).
      45% of that thread's work is the broadphase update func_0123DB40: that is fix 373's part.
    - Unit test, tools/tests/test_lock_native.py (made-up data, a few seconds, two cores, lowest priority): the real cellSync.c against five threads that do the SPU's GETLLAR and PUTLLC on whole lines. Never two inside, no number lost, the 16-bit numbers run over, a holder of 6 ms, a mutex made new
      during a wait, calls it must leave alone, a made fault for mode 2. With a build folder (DES_TEST_PORT) also the game's own addJob and finishAddJobAndGetNextJob, as lifted and after lift_opt.py with the passes of Windows and of Android: 2,160 single calls leave the same queue bytes and no wake lost or made up; thousands of
      rounds with sleeping SPU threads do every part once and none stays behind. Ten faults made on purpose are all found, and five more in the review (back before the copy is over, a try that gives up taken for the loop in either form, no waiting, a lock made new while number 0 waits).
    - The unit test's picture of the old way: five threads queue without a break, and the PPU side did not get the lock until they were stopped after a second; with tickets it got it 4,000 times in 0.6 s. That is harsher than the game (no pauses, and the
      sleep of 1 us takes some 15 ms in the test program). It shows that the old way can starve, not what a frame gains.
    - Also checked: the syntax of the new file and of unit 093 with the hooks for Windows, arm64 and x64 Android, with the lifter's header and lift_opt.py's; the whole patch on a clean copy of all 137 files it touches, there and back. It uses no SIMD, so no AVX2 question. The two DES_JOBS switches need the hooks: US disc only.
    - Not checked: any build or run of the game, any timing. A guess: most of the 13.7 ms goes, but part of it comes back as waiting in turn, and the frame gains less than that.
    - To measure, with nb_results/break-objects/tools/break_ab.ps1: first one run with `DES_LOCK_TICKET=2;DES_JOBS_WAKE=2` (0 wrong turns, no "waiting for 2 s", read the counts), then each switch alone against none, three rounds in turn, also with `-Mask FF` (a line per switch in its $ArmTable: `-More` goes to all arms). In a PS3_FTRACE the sleeps from the four
      addresses above must be gone; what is left of the wait shows as import D06918C4 with the same addresses, and the collide threads' "job queue empty" should fall.
    - **Compared in the game (break-all, 2026-12-22): 0 wrong turns, no wait of 2 s.** A first run showed one wrong turn, on the first turn of a new lock: a false alarm of the check. The program sets a new lock's owner to -1 but
      never its count, and the check took the number that happened to lie there for a holder. It now asks whose number the first turn is.
376. **Havok's PPU thread with many loose pieces: the broadphase update and the sort of the pairs in native code (user's wish; branch opt-bp, 2026-12-22; both off, compared in the game, speed not known).**
    - Where the time goes: in a stack sample of the test level (1.5 s, 30 frames, 700 and more moving pieces) the Havok PPU thread used about 25 ms of CPU a frame, and 45% of it was func_0123DB40 itself: hkp3AxisSweep's update of the
      bodies that moved (vtable slot 12), called from func_012905B8. The rest is flat; the next one has 3%.
    - What it does: each body's six end points walk one place at a time to their new places in three sorted lists, x, y, z, and on each axis min down, max up, max down, min up. A min that passes a max begins an overlap on that
      axis (or ends one); when the two other axes overlap too, that is a new (or lost) pair. Each place passed moves the other end point, tells its node, and tests the two other axes.
    - **DES_PHYS_NATIVE=1 the native code, 2 compare, 0 the lifted code (default)**; each also alone: DES_PHYS_SWEEP (func_0123DB40), DES_PHYS_SORT (the two quicksorts of func_011DE908: new and lost pairs by the bodies' numbers,
      where the program calls func_011DC480 for each comparison). Code: project/ds_phys_native.cpp. Integers only; the overlap test is SSE2, NEON or plain C, so no AVX2 is needed.
    - The game's memory afterwards is the same byte for byte: end points, nodes, markers, pair lists and their order, and lists grow at the same moments through the program's own function. The sort takes the same steps as the
      program's, so equal pairs end up in the same order too. Left to the lifted code: more than 16,384 bodies or 32,768 end points, a body without a place, a box beyond the world's marks, memory an SPU has reserved.
    - "[phys] <what>: N calls left to the lifted code, N not" comes at the first such call and every 10 s after. Look for it before believing a time run: the runtime never clears the mark of a line an SPU has reserved, so when the lists
      come to lie on memory with such a line, every later call is left (safe, but no faster).
    - Compare: "[phys] compare <what>: N calls, N items, N calls differ, N left to the lifted code; native X ms, lifted Y ms" at the first call and every 10 s, and the first ten differences in words. The program's own code does the
      work, the native code works on copies. A marker that loses a body it never had on its list is reported too, though the native code does there what the program does. So one compare run also gives the times of both on real breaks (the copying is not in them).
    - Unit test, tools/tests/test_phys_native.py (made-up data, like test_break_native.py), against the lifter's text and against lift_opt.py's with the passes for Windows and for Android; the overlap test in all three forms, NEON
      through neon_shim: 867 calls with 120,267 bodies, 401,430 new and 632,514 lost pairs, 609 grown lists, one world of 16,300 bodies, markers, equal positions, far jumps, a body twice in a call; 3,480 calls with boxes the wrong way round; 400 lists with 190,556 pairs
      to sort: all the same. Once more through the patch's own hook lines in the lifted functions, with 1 and with 2: the same. The compare mode finds every fault made on purpose and no other; seven cases it has to leave are left untouched.
    - Time there, one thread on a PC in use, so only a rough idea, against lift_opt.py's text as in the Windows build: 700 bodies 112 to 193 us lifted, 48 to 67 us native a call for small moves, 415 to 583 and 130 to 169 us for larger ones; 3,800 bodies
      1.1 to 1.7 ms and 0.40 to 0.53 ms, 4.8 to 7.5 ms and 1.3 to 1.8 ms; a pair to sort 0.26 to 0.38 us and 0.05 to 0.06 us. That is 2 to 4 times as fast for the update. How far pieces move in a real break is not known.
    - Not written, the rest of the results part (func_011DE908, func_012991C0, func_012931F8): making and removing agents with memory and locks, callbacks and the solver's lists, many small calls whose order is fixed. func_012991C0 (one
      time of impact a call) has loops over its list of events, 0x01299AD4 for one; whether its own 2.6% are there needs a sample with addresses. func_011E1EE0 has the same two sorts in line; not in the sample, so no hook.
    - The patch applies to clean copies of units 103 and 105; both units, before and after lift_opt.py, pass a syntax check, and the native file compiles for x86-64 and arm64 (Windows targets). Not checked: any build or run of the game,
      the compare modes on real breaks, an arm64 device. US disc only: the other discs' patches have no hooks, so the switches do nothing there.
    - **Compared in the game (break-all, 2026-12-22, DES_PHYS_NATIVE=2): 0 differences, none left to the lifted code**: up to 1,422,784 moved bodies and 116,296 sorted pairs in a run. Time spent in the two forms in that run (compare mode, so
      only their ratio says something): broadphase update 147 ms native, 593 ms lifted; sort 5.0 and 37.3 ms.
377. **Particles: native loops for the four SPU particle images and for HighGraphics' own particle vertices (branch opt-fx, 2026-12-22; all switches off, compared in the game, speed not known).**
    - Why: rows of exploding barrels (DES_BOOM_AT on the test level, fix 366) are limited by particles. In that window HighGraphics works 5.7 ms a frame in func_01481D80 (clusters of particles; of it 3.8 ms in func_01458358 with
      its curve functions, 1.7 ms in func_01447CD8) and waits about 6 ms for SPU image 5, whose task takes 8 to 9 ms a frame on one thread. Images 3, 4 and 2 (new places and speeds, other clusters) cost 3.8, 2.4 and 1.7 ms more.
    - `DES_FX_SPU=0/1/2` (off, on, compare; off by default), project/ds_fx_spu.cpp: cluster = 0x08E48 of image 5 and 0x07DF8 of image 4 (the four corners of every particle: age, frame of the sheet, colour, size, turn; the
      second does not send the places through a matrix), move = 0x03328 of images 2 and 3 (one step of speed and place, brake, box). `DES_FX_SPU_PARTS`: the sum of 1 cluster and 2 move; 3 by default.
      Each function starts with one line in lifted images 0002 to 0005.
    - `DES_FX_NATIVE=0/1/2` (the same meaning), project/ds_fx_native.cpp: func_01458358, the same work done by HighGraphics itself for the emitters the SPU does not get, with the 12 kinds of curve the program has. A curve class it
      does not know is called in the guest as before. US disc only: TOC 0x019D3BAC, the second of the program's three.
    - The same bits: the SPU part works in groups of 32 with the host at round toward zero, flush to zero and denormals are zero (the reading of fix 374), the turns in double precision in the default mode. Where that mode is not the
      SPU's own arithmetic (exponent 255 anywhere, an overflow, an invalid operation) the group is undone and the lifted code does the job. The PPU part keeps round to nearest and fmadd as a double sum rounded once. Lists that lie over
      each other, sizes out of range and curves of more than 32 values go to the lifted code too. Needs FMA3 on x86, not AVX2; ARM has NEON forms. Without FMA3 the lifted code stays.
    - Compare mode: the lifted code runs as well and its result stays; local store (SPU) or memory and registers (PPU) are compared. A line every 10 s and the first 10 differences, all with "[fx]"; a difference says DIFFERENCE.
    - tools/tests/test_fx_native.py takes the lifted text from port/spu and port/recompiled (else it skips) and compares made-up emitters, 20,000 for each function and build, also with infinities, NaNs, denormals, equal times, both zeros
      and angles on the ends of the circle: 0 differences, for the plain text and after the lift passes, without AVX2, in the DS_SPU_RZ_ONLY build, and for the NEON forms on an x86 PC through tools/tests/neon_shim. Of 39 faults put in on
      purpose the direct compare found 35. The other four: two change nothing (`>=` for `>` where both give the same number), one is a check for NaN and infinity in the texture places where the lifted code gives the same
      bits on x86, and one is fmadd rounded once instead of twice, which made-up numbers practically never show.
      Compare mode misses a fault that only shows when a job is given back halfway, because the lifted result stays; the direct compare finds those.
    - Times of the unit test (one core, made-up data, the PC in use): image 5 1,155 -> 40 ns a particle, image 4 1,100 -> 38, images 2 and 3 332 -> 12, func_01458358 435 to 630 -> 45 ns. Guess for the game: the task of image 5 from 8 to
      about 2 ms a frame, HighGraphics' own particle vertices from 3.8 to under 1 ms.
    - Three mistakes the test found: with the TOC of fix 372 the PPU part would never have run; a call of an unknown curve changed the arguments the lifted code got afterwards; image 4 does not use the matrix.
    - Tried and dropped: wider regions in tools/spu_regions.py (fix 374), whole functions with their calls inside. Exact, but no faster (image 5 1,197 -> 1,178 ns with AVX2, 946 -> 1,025 in the round-toward-zero build), because the time goes into the
      work for each particle and not into the jumps.
    - Not done: func_01447CD8 (1.7 ms a frame, spread over many callees); 0x0BD98 of image 5, taken for emitters with a number >= 0 at +0xD0; an earlier start (HighGraphics makes the tasks at the start of its frame already, 2 then 5 and
      3 then 4); several tasks for image 5 (they would share one vertex buffer and its order: a risk for the picture).
    - How to measure: build, DES_FX_SPU=2 and DES_FX_NATIVE=2 over the barrel rows and an ordinary area with fires: "[fx]" lines must appear for each part, without DIFFERENCE. Then 0 against 1, each switch alone and both, three rounds in
      turn (`break_ab.ps1 -Spot testlevel`), HighGraphics' ms a frame and its wait in the barrel rows. No gain above the spread: they stay off or go.
    - Not checked: any build or run of the game, the picture, real ARM hardware (both files compile for arm64). The EU, Asian and Japanese patches have no hooks, so the switches do nothing there.
    - Second reading (2026-12-22): no wrong result found. The made-up emitters are harder now (any bits, the smallest and largest exponents, curve times equal, one bit apart or out of order, some hundred particles, other
      seeds through SEED0): still 0 differences. The numbers and the curve functions' TOC, which the PPU test makes up, are the ones in the US EBOOT. No caller of func_01458358 or of the four SPU functions reads a register that the lifted form leaves
      changed and the native form does not (followed by a script through the lifted text). The patch goes onto unpatched files and gives the tested ones, also after the merge with fixes 375 and 376. Corrected: compare mode without memory
      for its copies did no work at all for that call (now the lifted code does it), and its difference line showed r4 from after the call.
    - Known only from the game: how many real emitters stay with the lifted code ("left to the lifted code"). The checks refuse lists that touch each other, more than 32 curve values, places and speeds in one mixed list, and on the PPU a line of
      memory that an SPU holds a reservation on; if the real ones are often like that, there is no gain.
    - **Compared in the game (break-all, 2026-12-22, DES_FX_SPU=2, DES_FX_NATIVE=2): 0 differences.** Cluster and billboards: every call taken (up to 477,000 calls; 1.26 M particles). Move: 37 to 53% of the calls stay
      with the lifted code, all for one reason, a wind object of the emitter (word +0x30 of the emitter, a virtual call in the lifted loop). So this loop has only half its gain so far. The log now counts the reasons.
378. **Sound: a stall of 10 to 48 ms added silence as long as the stall (branch small-faults, 2026-12-22; tests with a made-up device and game, not built into the game yet).**
    - Older than 345. Seen in the game by stopping the whole process: 10 ms = 1 silent block of 5.33 ms, 20 ms = 3, 30 ms = 5 or 6, 48 ms = 8; over 50 ms none (the backlog is dropped there).
    - Cause (both loops in cellAudio.c): up to 50 ms behind, the missed blocks were mixed at once. The game writes one block for each wake, so only the first of them held sound. A model with
      that rule gives the same counts as the game.
    - Now (audio_next_mix in audio_hold.h, both loops): two blocks are never less than three quarters of a period (4 ms) apart. The missed blocks follow a third faster than normal, the game fills each one, and
      the schedule is back on real time after about three times the stall. The schedule (`due`) is kept apart from the time of the next block (`mark`), so nothing is lost to jitter. When the queue is a block over its
      level, the rest of the debt is dropped: that is the time the device played dry, and it would only make the sound later. Over 50 ms: as before.
    - Review, same day: counted from the moment the block is mixed, the 4 ms made a thread that is late by more than 1.3 ms on every block slower than real time (in the model: 1.6 ms late = 178 blocks a second instead of
      187.5 and 3 s of silence a minute, where the old loop had none). So a thread more than a period behind and less than half a period late counts them from the time the block was due, with at least 2.7 ms from now: clean up to
      2.6 ms late on every block. Late by more than that on every block, the sound still runs slow (a guess: no PC that plays the game does that).
    - Not `due = now` with the 1/16 steering, the first idea: the stall's time is then lost from the schedule, and lateness of 1 to 4 ms on one block in eight adds up to more than a second a minute.
    - `AUDIO_BURST=1` = the old way, to compare in the same program.
    - Tests: test_audio_hold.c (model, 6 to 48 ms at 25 moments each, jitter, late on every block), test_audio_wasapi_loop.c (the real Windows thread), test_audio_posix_loop.c (new: the text of the Linux / macOS / Android loop; run
      on Windows). Silence for a stall of 10 / 15 / 20 / 30 / 45 ms: Windows loop 6.7 / 14.1 / 20.2 / 37.2 / 57.5 ms before, 0 / 0 / 0 / 1.9 / 18.8 after; the other loop 6.7 / 14.7 / 18.7 / 29.7 / 49.3 before,
      0 / 0 / 0 / 1.7 / 4.0 after. What is left is the device running dry: the queue holds 15 ms (20 on the others, more after a dry-out), it cannot hide more. The queue's level after the stalls is as before.
    - Limits: a stall that begins in the millisecond between a wake and the game's write can still leave one empty block. If the game needs more than 4 ms from a wake to its block, blocks in the catch-up are empty (a guess
      from the counts above: it needs about 1 to 2 ms on this PC). The voices (synth2) must work a third faster for up to 0.15 s; at 62% of real time they can, on a CPU where they need over 75% they
      come late for a moment (voice= in the perf log).
    - **In the game (2026-12-25, build Y1 of android-next, Nexus, 60 fps, the whole process stopped 17 times for 10 to 80 ms; tools/s378.py there):** silent blocks in the final mix at the stalls: none. The same program with AUDIO_BURST=1:
      1 block at 10 ms, 3 at 20, 5 at 30, 6 at 35, 8 at 45 and 48. One lone silent block 4 s after a stall in the new run, none away from the stalls in the old one. The device itself still runs dry for a moment in stalls longer than its queue.

379. **Menu: a click right after leaving a tab was taken as a click on the tab (branch small-faults, 2026-12-22; run in the game 2026-12-25).**
    - Seen at 30 fps in the test of 362: the arrow went from a tab to a row, the click came in the same pad poll, nothing opened. The hit state is what the game found in its last step, for the arrow's last place; the click rule
      in cellPad.c (both copies) used it as it was. The other way round is worse: a click on a tab right after leaving the selected row opened that row's item.
    - Now each hit state carries the arrow position it was found for: the first one the game asked for in that step (ps3_host_pointer_pos), taken over when the state is published (ps3_host_point_hit). No change in the lifted code.
      A click whose own position is more than 2 menu units away from it waits for a state found after the click, as a click on "no item yet" already did: usually one report. After 12 reports without one it is dropped.
      A click with the arrow at rest is judged at once, as before.
    - Review, same day: the same holds for the state "no item". A quick click from beside the list to a row or a tab was dropped after 3 reports, before the game had looked there, when the pad is read twice in a step (a third of
      such clicks in the test, also before this fix). The 3 reports now have to be over with a state found for the click's place. A state found without a look at the arrow (a menu still opening) holds for any place, so a click then is
      dropped after 3 reports as before.
    - Fix 362 stands: while a clicked tab is on its way the rows are no items, and an item click then is dropped after 3 reports, also when it comes in the same poll as the move off the tab (before, that click was a second tab
      click with no tab under it, which stopped the switch half way: from the code).
    - Tests: libs/input/tests/test_menu_mouse.c plays the game's side one step late (moves and clicks 0 to 3 polls apart, held 1 to 5, one to three reports a step; tab to item, item to tab, tab to tab, item with the tab on its
      way, beside everything, a moving arrow; and 15,000 random clicks at any moment of a step). The old file fails it. The same scenes on the text of the macOS / Linux copy: passes (60,000 random clicks), the old one fails (run once, not kept).
    - DES_POINT_LOG=1: such a click is logged "hit=0 (the arrow has just moved: deciding)".
    - In the game (2026-12-25, t1 of testenv/nb_results/menu-tabs, the build with 475 to 481): the click 0.11 s after a tab opens the row at 30 fps (after "no item (yet): deciding") and at 60; check_tabs.py 6 of 6 on both. The e1b pair was not run again.
    - Launcher, same branch: "Antisserrilhamento" broke in the narrow Quality rows (now "Antisserrilhado" there); "Desligado" beside the Contrast, Vignette and Film grain sliders ran over the card's edge (the value keeps its
      room, the slider takes the rest); the tails of p and g in the Play page's labels were cut by a pixel. Seen on a plain page with the launcher's own style sheet, before and after; not in the launcher.

380. **Breaking objects, drawing: the box test of the view and the game's sine and cosine in native code (user's wish: explosions and broken things must not touch the frame rate; branch break-all, 2026-12-22; compared in the game: 0 differences).**
    - Part of DES_DRAW_NATIVE (fix 372): func_00A43718 (a box against the six planes), func_0094FB58 and func_0094FCA8. DES_DRAW_NATIVE_PARTS: 8 and 16.
381. **DES_DISPQ_FAST=1: the plain commands of the SPU command dispatcher in one run (branch break-all, 2026-12-22; off by default; compared in the game: 0 differences).**
    - Needs DES_DISPQ_BATCH=1 (fix 150). 2 = compare. Unit test tools/tests/test_dispq_fast.py.
382. **DES_PPU_DRAW_O2=1 (build option): the PPU units of particles and draw calls at -O2 (branch break-all, 2026-12-22).**
383. **DES_PHYS_THREADS=<n>: PPU threads for Havok's step; DES_BREAK_SPREAD counts by the length of a step (branch break-all, 2026-12-22; off by default).** DES_PHYS_THREADS is gone again since 468.
    - The game steps its physics on one PPU thread and its SPU threads. With 3 the parts Havok can split run on three.
    - DES_BREAK_SPREAD=400 is about 400 new pieces for every 1/60 s, so 200 in a step of 1/120 s. See fix 389 for what can be seen of it.
384. **A frame that is late no longer waits for the next vblank: GCM_DRAIN_TICKS=1, DES_LATE_FRAME=1 (branch break-all, 2026-12-23; off by default).**
    - 9 ms of work took 12.5 ms at 120 fps: the guest's vblank clock stood still while the FIFO was drained, and the game waited for two more vblanks. Now the clock keeps going, and a frame that is over its two vblanks gets the
      next one at once. Unit test tools/tests/test_late_frame.py.
385. **Render thread: a key table for the surfaces and SSE2 forms of the common vertex formats (branch break-all, 2026-12-23).**
386. **Render thread: a vertex block goes into the cache only when it was drawn in this frame or the last one (LD_VC_ONCE=0 = as before; branch break-all, 2026-12-23).**
    - Particles and ribbons make new vertices every frame. Each one was copied into the cache and pushed something else out. Now the first sight only leaves its key.
    - Render thread, mean of 3 s at 120 fps: barrel rows 4.98 -> 4.86 ms, nine explosions 5.35 -> 5.13, Stonefang 6.74 -> 6.20 and 6.35 -> 5.82.
387. **Render thread: what is the same as at the last draw is not worked out again (LD_DRAW_MEMO=0 = as before, LD_MEMO_CHECK=1 = compare; branch break-all, 2026-12-23).**
    - The table of textures, the hash of the vertex program, the state of a pipeline; 256 instead of 64 fragment programs remembered; the search for a surface four at a time; a viewport read in one piece.
    - 177 million comparisons in one run of the test level and Stonefang: 0 differences. Render thread in two alternating rounds: rows 4.46 -> 4.16 ms, nine explosions 4.89 -> 4.47, Stonefang 5.87 -> 5.41 and 5.52 -> 5.13.
388. **An import without a fast form was looked up in a list of some hundred entries on every call (PS3_HLE_FIND=0 = as before; branch break-all, 2026-12-23).**
    - Havok's memory functions do that with cellSyncMutexTryLock for every block. Now the last place found is remembered: 685 -> 16 ns for a late entry. Unit test runtime/ppu/tests/test_hle_seen.cpp: 230,308 calls, 0 wrong.
389. **DES_BREAK_TRACE=<file> (with DES_PERF=1) and tools/break_trace.py: the way of every piece of broken objects, to compare two runs piece by piece (branch break-all, 2026-12-23; test tool).**
    - For five seconds after a break: in the world or not, still in the queue or not, place and speed, in every physics step. The tool finds the same piece in every run by the place it starts from.
    - Used on DES_BREAK_SPREAD=400, 60 and 120 fps, test level with rest poses and Stonefang. Breaks up to 200 (120 fps) or 400 pieces (60 fps) are not touched. Above, some pieces join the physics a few steps later: Stonefang's 26 barrels (553
      pieces) at 120 fps the middle one after 24 instead of 14 ms and the last after 35 instead of 14, at 60 fps no change; 20 barrels, crates and bushes at 120 fps the last after 59 instead of 26 ms. A piece stands still at most 33 ms longer. Its place
      is then 0.02 to 0.035 m off in the first half second (0.10 m for the worst tenth), and the pieces that go to their rest pose lie in exactly the same places. Side by side in 15 frames of video nothing is missing, doubled or stands still visibly.
390. **Lifted PPU code, new pass `vsse` in tools/lift_opt.py: vector moves and 16-byte loads and stores in one piece (branch break-all, 2026-12-23; only where the pass is named, DES_LIFT_OPT_PASSES).**
    - The lifter writes lvx and stvx as two 8-byte halves and moves like vspltw, vsldoi, vperm, vsel, vxor or vmrghw word by word or byte by byte (some 60,000 places). The next operation reads 16 bytes, so the CPU has to wait until
      all pieces are written (no store forwarding). Loop of 4 loads and 3 operations: 24.3 -> 10.5 ns for a point, only from the loads and stores in one piece.
    - The pass writes the moves as SSE2 / SSSE3 and the loads and stores as one access (PPU_VSSE in ppu_recomp.h). ARM keeps its own forms (pass `vbyte`).
    - In ppu_vmx.h: vmaxfp, vminfp, vrefp, vrsqrtefp, vcmpequw and vslw have a fast form too.
    - Tests: tools/tests/test_lift_vsse.py, 182 forms and the six operations, random and special values, -O1 and -O2, with AVX2 and without SSSE3: 0 differences; none of the common forms is left in our lifted code.
    - Passes used: drain,mem,so,cs,cr,vscr,vsse,nan (Windows had the first five; vscr and nan are the ones of fix 260 and later, used on Android and Mac). In the game: longest frame when 150 objects break 26.2 -> 22.1 ms, Stonefang 26 barrels 115.7 -> 117.2 fps.
391. **Render thread: a run of render commands that only sets registers is stored at once (RSX_RUN_BULK=0 = one by one; branch break-all, 2026-12-23).**
    - Runs of four words and more that no handler looks at go into the register file as one block. Test tools/tests/test_rsx_runs.py plays random streams through both ways and compares every register and every call.
392. **Render thread: the 8 KB of vertex constants are written part by part (libs/video/rsx_const_ring.h; LD_CB_PARTS=0 = all 8 KB for every draw; branch break-all, 2026-12-23).**
    - The upload memory is written once and never read, and what each of its places holds is remembered; only constants that changed since that place was last written go out. test_const_ring.c: 300,000 draws, 0 differences.
    - With 391: render thread, three runs each: barrel rows 4.23 -> 3.98 ms, nine explosions 4.59 -> 4.23, Stonefang 5.48 -> 5.12 and 5.27 -> 5.11.
393. **Render thread: the vertices of a draw in runs (RSX_VERTEX_RUNS=0 = one by one; branch break-all, 2026-12-23).**
    - Indices that count up are found once, and the table from index to vertex is kept for the last four lists. test_vertex_runs.c: 60 particles 1.0 -> 0.23 us for the table, 1.6 -> 0.8 us for the vertices, 40,000 random draws the same.
394. **Lifted PPU code: why `noalias` made the Windows build stand still at the start (fix 324), and the pass without that (tools/lift_opt.py; branch break-all, 2026-12-23).**
    - lwarx writes `ctx->reserve_addr = ea`, and ppu_stwcx32 looks for it through the thread's g_active_ctx, not through an argument. With `__restrict ctx` the compiler may take that store for dead, and it did: in func_00A43468 of the build that stands
      still the write to +0x438 before the call is missing. Every stwcx. then says "lost" and the first lock turns for ever.
    - Now a function gets `__restrict` only when everything it calls is a helper that never looks at the context, or gets the context as an argument. 83 of 94,017 functions stay out: 29 with a reservation, 13 with setjmp, the rest are hooks of project/.
    - Linux and Android have had the pass in their set all along; the rule holds for them too. Not tested there.
    - The Windows default (setup/build.py) stays without it until it has been played more; DES_LIFT_OPT_PASSES turns it on. All of the tree built with it starts and runs the test scenes, and every comparison of the native parts gives 0 differences.
    - In the game it gains nothing that is above the noise (three rounds: Stonefang's 26 barrels 119.8 against 120.0 fps, longest frame for 150 objects 19.8 against 20.5 ms, render thread the same), so the measured builds do without it.
395. **DES_FX_NATIVE: the particles of an emitter with a matrix of its own (func_014553A8), native too (DES_FX_OWN=0 = lifted; branch break-all, 2026-12-23).**
    - It is func_01458358 (fix 377) with the place of every particle put through the emitter's matrix first, and at Stonefang's explosion it was 15% of what HighGraphics does. A particle takes 0.05 us instead of 0.5 to 0.7.
    - tools/tests/test_fx_native.py runs both on 20,000 made-up emitters in four builds: 0 differences. In the game with DES_FX_NATIVE=2: 497,000 emitters with 4.0 million particles, 2.3 million of them with a matrix, 0 differences.
396. **DES_DRAW_NATIVE: the game's memcpy (func_01666594) from 48 bytes on (part 32 of DES_DRAW_NATIVE_PARTS; branch break-all, 2026-12-23).**
    - 4 KB: 490 -> 54 ns, 64 bytes: no gain. Areas that overlap and lines an SPU has reserved stay with the lifted code. In the game with DES_DRAW_NATIVE=2: 2.4 million copies, 1.1 GB, 0 differences.
397. **DES_DISPQ_FAST: two loops of the SPU command dispatcher that mostly find nothing new (DES_DISPQ_LOOPS=0 = lifted; branch break-all, 2026-12-23).**
    - 8E18 compares the 512 vertex constants of every draw with the last ones: 4,500 -> 710 clocks. 7348 looks at the 16 texture units: those with nothing new are passed over.
    - Both only do rounds that are not the last, so the lifted loop ends as always and leaves every register as before. tools/tests/test_dispq_fast.py: 18,000 cases, every register and the whole local store the same.
      In the game with DES_DISPQ_FAST=2: 1.6 million runs of the first loop, 0.5 million of the second, 0 differences.
    - 393, 395, 396 and 397 together, on and off by their switches in the same build (three runs off, four on): Stonefang's 26 barrels 115.9 -> 119.5 fps (worst half second 104 -> 114), 20 barrels, crates and bushes 119.2 -> 120.0, nine explosions
      118.8 -> 119.8, five 118.7 -> 119.9. Render thread at Stonefang 5.14 -> 4.82 and 4.84 -> 4.52 ms.

420. **Android: an SPU's first transfer to a 64 KB page no longer reads /proc/self/maps (branch android-next, 2026-12-23).**
    - Cause: every SPU transfer asks mfc_ea_range_committed (runtime/spu/spu_dma.h) whether its guest memory is there. g_vm_page_bitmap remembers the answer per 64 KB page; the first time it asks VirtualQuery.
      On Windows that is a short system call and needed, because pages are committed on first touch there. The Linux and Android stand-in (runtime/platform/win32_compat.c, os_region) opens /proc/self/maps and
      takes it apart with sscanf, line by line. When objects break, many new pages come at once: 16.5 ms (28 objects) and 24.5 ms (200 objects) of SPU thread time in the frame of the break on the AYN Thor,
      and that sampling counted only user time, not the kernel's part. The Mac asks mach_vm_region instead, a system call without text.
    - Not needed at all on these systems: boot_main.cpp maps the whole guest memory (0 to 0xE0000000) readable and writable at the start, and nothing unmaps it. Later changes come only through vm.h: a page without
      access below each PPU thread's stack (vm_stack_allocate), and vm_commit on memory that is open already.
    - Now (runtime/memory/vm_pagemap.h, new): boot_main.cpp reports the mapping, which sets all its bits before the first transfer. vm__mprotect_pages in vm.h reports each change. A 64 KB page with a closed part keeps
      its bit clear and is looked up in a table of 4 KB pages. SPU threads only read; threads that change protections take a small lock, because two of them can touch the same byte of the bitmap.
      No system call is left on that way. For Linux, Android and the Mac alike; a program that does not report its mapping keeps the old way.
    - Two answers are different now, both nearer to the truth. The old check looked only at the first 4 KB of a page: a stack page that began with the guard page was refused as a whole, and a guard page further
      on was taken for usable (the transfer would have crashed). And an address past 0xE0000000 is always refused; before, it was let through if something of the host happened to lie there.
    - Windows: every change is inside `#ifndef _WIN32`. The machine code of spu_channels.c and sys_ppu_thread.c, compiled with clang-cl before and after, is the same.
    - Test: runtime/spu/tests/test_vm_pagemap.c, on the real vm.h and mfc_do_transfer with a VirtualQuery that only counts: the old way, the arena's ends, 40 stacks with their guards, parts of pages closed and opened,
      then 3 threads that close and open single host pages while 4 transfer in the same 64 KB pages; at the end every bit is right and nothing was asked. Passed on the Thor (5 s: 866,000 closings against 614 million
      transfers), and with clang's undefined-behaviour checks. With its address checks only the part before the threads ran: there a program of ten lines with one thread dies on this device too.
    - Looked for the same elsewhere: nothing else reads /proc/self/maps while playing (gpu_driver.cpp does once at the start; the other VirtualQuery calls are switches for diagnosis or Windows code).
      /proc/self/task is read once for the timer slack check and to find the sound thread, and at intervals of a second or more by DES_PIN, the performance hints and the recorder: never per frame. In the stored profiles the next ones are getenv in the SPU worker and system call paths (about 0.15 ms of all threads
      together a frame) and sscanf in des_pt_rect (0.02 ms): small, left alone.
    - Results on the Thor, against the build before, alternating: the longest frame when 200 objects break (3,299 pieces, Stonefang) went from 111.7 ms (109 to 115) to 102.3 (98 to 107) at 60 fps, 4 pairs, and from
      123.5 (113 to 131) to 106.3 (97 to 113) at 30, 5 pairs. The frame rate over the seconds after a break, 28 objects at once, and standing in 1-1 (57.2 and 57.1 fps, one pair) did not change beyond the spread.
      With 28 objects at 30 the mean of the longest frame was higher after (92 against 106 ms); four runs of the night
      before without the fix had 109 to 125 there, so this looks like spread, but these runs do not prove it. In a profile VirtualQuery has no sample any more (25.5 and 31.5 ms of user time in the 5 s around the breaks before). Leaving the app and coming back, and a second start: fine.
      Not measured: Linux, the Mac, other devices.
    - Checked again on the Thor by a second program, not kept: 4,000 random changes of protection (sizes from 1 byte to 384 KB, at the start and the end of guest memory and in the stacks), and after each 60 random ranges of
      up to 16 KB compared with what the kernel lets be read. 240,000 ranges, 104,000 of them closed, no difference.

421. **The launcher in the real program: an unfinished join code is refused, cut and broken words on the Play page (2026-12-23):**
    - next-batch built with cargo and npm offline, looked at with a test profile and a small test install, English and Portuguese, at 100, 125 and 150 % (the page's own scale, not Windows'; at 125 % in English
      only the Play page was looked at).
    - Join took a code with words missing or too many ("acorn-actor-adult", "acorn actor adult") for a PC's name and started the game, which then could not find it. coop.rs join_problem has a
      new word for it, `words` ("A join code has four words: ..."): letters with spaces are never an address, and two or more words joined by hyphens are refused when all of them are code words;
      from three words on also with shortened words ("amb-tig-lak", the short form of docs/COOP.md). Four words with spaces of which two or more are wrong: misspelt. Still taken as a PC's name:
      one code word alone ("tiger"), two shortened ones ("fox-den") and "big-red-gaming-pc". The Linux launcher (linux/native/launcher.py coop_problem) has the same rule, with
      linux/native/tests/test_coop_join.py; the old Mac launcher (mac/launcher_native) only refuses a misspelt word.
    - Play page: the ends of g and p were cut off in the names; "Antisserrilhamento" broke before its last letter; the numbers beside the sliders of More picture options stood outside their row, and
      "Desligado" outside the card; "recomp . Windows" broke after the dot; two cards in Troubleshooting touched; the mods buttons were indented; the
      arrow of the lists, made of two halves, had a line down its middle at 150 %.
    - The start: dark window, then the finished page, 0.8 to 1.7 s after the window (the longer times with a new WebView2 folder). No white picture, no Mac page.
    - WebView2 gone, half there (its loader without the browser program) or not installed, for our own process only: one box each time, and the program ends.
    - For tests: Tauri's window library (tao force_window_active) sends one made-up Alt key when Windows does not let the new window come to the front. It counts as input: a script that waits for
      "no input" sees it as the user. Neither happens on a desktop of its own that is never shown (CreateDesktop, then the test script and the launcher started with STARTUPINFO.lpDesktop):
      pictures (PrintWindow) and UI Automation work there as usual. The Join answers of the final code, short codes and a PC's name included, were tried that way.
430. **Android: first runs of this version on the AYN Thor, and what they showed (branch android-next, 2026-12-23, test app beside the usual one, USA disc, built without a profile).**
    - This was fix 380 on the branch android-next (its commits still say so); renumbered when break-all, which has a fix 380 of its own, was merged.
    - It runs: title, a test save, Boletaria 1-1 (980 draws) and the Nexus at 30.0 fps, 40 from the first screen at 40.0. At 60 the archstone of 1-1 gave 56 to 58.6 fps for the 30 s that were
      measured. The process uses 2.67 cores at 30 fps there, main (ba4d4fc) 2.65 to 2.68: no difference.
    - Fixed: **after a trip to the home screen the picture was smaller and stretched by 11%**, until the next start; main has this too. Android lays the window out twice on the way back, 1920x970 beside its
      bars and 80 ms later 1920x1080, and the swapchain was made in between. A present only answers VK_SUBOPTIMAL_KHR, which is normal here. Now every present compares the window's size (SDL's)
      with the one its swapchain was made for (vk_android_resized). The surface itself still answers 1920x970 then, so the swapchain takes SDL's size. Away for 1, 3, 10 and 60 s and with the screen off: right each time.
    - Fixed: the mod menu's Items page was empty, because only the desktop setup makes items.tsv. push_game.sh makes it now (2,066 items). The build in Termux does not yet.
    - Fixed: push_game.sh a second time ended with an error after the copy: chmod on files the game had written itself (*.sdat.dec).
    - Fixed: two log lines that reported a fault where there was none: "the foreground event never came" on every normal return (the event comes just after the focus), and "FAILED" of the
      timer slack check for the app's Java threads. The check now knows the game's threads by name (ts_game_thread) and fails only for those; test_timer_slack.c has both cases (passed on the Thor).
    - First seen on a device, and right: the recorder (files, MARK, stop, SHARE RECORDING, pull_perf.sh, report), the mod menu's size and all five pages, a teleport from it, the Graphics driver row with System
      (no driver was loaded: that part of fix 365 is still untested), the test level and its save folder rule.
    - Breaks at 30 fps: 200 objects at once in Stonefang (3,047 pieces) 29.6 fps over 5 s, worst frame 109 ms; the test level, 150 objects (3,858 pieces) 25.9, its small row of barrels exploding 17.8 (worst frame 121 ms).
    - The randomiser has no row on the first screen. Its changed files (25, 7.5 MB) work through PS3_GAME_OVERLAY / PS3_GAME_OVERLAY_FROM and a PS3_GAMEDATA_ROOT of their own in des.ini: 1-1 had Assassins and Gargoyles.
      The test level does not work that way: the mod menu looks for it in the game folder itself.
    - Open: some seconds after a return the sound runs up to 0.35 s late and catches up within about 10 s; the version before does the same. First visits to a place stall for 130 to 490 ms while pipelines are built.
    - Speed against main (ba4d4fc), alternating runs of the same save, frame times of every frame: no scene is slower. Standing in 1-1 at 60: 57.6 fps both (5 runs each, 10 s). Walking there at 60: 55.8 and 55.9
      (3 each, but the heat limit cut half of the runs to 3 to 7 s). 28 and then 200 objects (3,299 pieces) broken in Stonefang at 60: 48.7 and 49.4 (7 each, 10 to 13 s), longest frame about 118 ms in both. At 30: 30.00
      standing, 29.8 to 29.9 walking, 29.3 to 29.5 with the breaks (2 each). A long session at 60 was not measured.
    - For later: in the frame of a break 16 to 25 ms of SPU thread time (all threads together) go to VirtualQuery, which reads /proc/self/maps here: the first DMA to each new 64 KB page asks it (mfc_ea_commit_page_slow).
    - Heat: at 60 fps the CPU as a whole (cpuss sensors) reached 80 C after about a minute in 1-1, single cores 95. At 30 it stayed at about 65 to 70 there. So no long run at 60 was made.
    - Not tested: touch controls (the Thor's own pad hides them), a custom driver, boss rush, the European, Asian and Japanese discs, other devices.
431. **Android: the PC speed work (fixes 371 to 397) merged in, and the order of an SPU's own transfers on arm64 (branch android-next, 2026-12-23).**
    - Every switch of 371 to 397 has the same default here as on the PC: off. What is always on is the same code: 378, 379, 388, 391, 393 and the vector compares of 372 (NEON forms). x86 only, and not built here: 374, 390.
      394 (which functions may take `__restrict ctx`) changes the lifted code of this build, because it has the noalias pass on.
    - An SPU's transfer is waited for before the next one starts, so on the console the transfers of one SPU happen in their order. Here a transfer is ordinary loads and stores. x86 keeps loads in order among themselves
      and stores too; arm64 keeps neither, and taking or giving back a lock orders only one side. Three gaps, all older than this merge, the first two in the path that 381 and 397 build on:
      GETLLAR sees the producer's new position, and the GET of the entries reads them from before it (the lines are different, and nothing but a branch lies between the two);
      the PUT of the dispatcher's cursor, which gives the entries back, is seen before they have been read;
      a job's results, stored with PUT, are seen after the PUT or PUTLLC that says they are there.
      Now one `dmb ishld` after what a GET or GETLLAR read, and one `dmb ishst` before a PUT, a PUTLLC that writes, PUTLLUC and SDCRZ (MFC_LD_DONE and MFC_ST_ORDER in runtime/spu/spu_dma.h). Nothing on x86.
    - Test: runtime/spu/tests/test_mfc_order.c, the real mfc_do_transfer against a thread that plays the PPU, 2 s on each of six pairs of cores of the Thor. Without the barriers 5,358 of 88 million results were not there yet
      when the SPU's position said so (4,873 of them with the PPU on core 7 and the SPU on core 3); with them none of 77 million. The other two orders are allowed by the architecture but did not show in this test.
    - PS3_FTRACE_DETAIL's note of who woke an SPU: its time is now stored last and read first (release, acquire); it only feeds the timeline.
    - Read and left as they are: ds_lock_native.cpp (the ticket is taken with a compare and swap under the lock-line lock, the turn read with acquire), ds_phys_native.cpp and DES_PHYS_THREADS (integers; the threads meet
      through the guest's own lwarx, stwcx. and sync, which are real fences here), ds_const_upload (a full fence before the ring's one position store), des_shadow_run and des_units_skip (an SPU's own local store only).
432. **Android: the merged build on the Thor, a crash while recording, and a test of evenness (branch android-next, 2026-12-23).**
    - Fixed: with DES_PERF=1 (the "Performance recording" row here, PLAY_DEMONS_SOULS_RECORD.bat on the PC) the game could end with a memory fault in ds_break_count_queue (fix 373). Seen once in eight recorded runs, 119 s
      after the start, in Latria. The physics queue that function counts can hold entries of other classes (it calls each one through its class); the count read every entry as the pieces of a broken object, and that one
      had a number of "bodies" of 4,096 or more and addresses outside the memory. Now only the class
      whose function the queue would call is Class01859D90's (0x001DFD58) is counted. The same check in DES_BREAK_TRACE, and in DES_BREAK_SPREAD (ds_break_native.cpp), which read the same fields: there such an entry is
      never kept back (a case in test_break_native.cpp). That no other entry has this fault is not proven: the class of the one that crashed is not known.
    - All switches of 372 to 397 in their compare modes at Stonefang (28 and 200 objects): 0 differences on arm64.
    - Evenness at 30 fps, from the panel's own present times (SurfaceFlinger --latency), a route of 4.5 minutes, two runs each: 80% of the frames are held exactly 33.3 ms, before the merge, after it and with its switches on.
      With DES_PHYS_THREADS=3, DES_DISPQ_FAST, DES_LOCK_TICKET, DES_JOBS_WAKE, GCM_DRAIN_TICKS, DES_LATE_FRAME, DES_DRAW_NATIVE, DES_FX_SPU, DES_FX_NATIVE, DES_BREAK_NATIVE and DES_PHYS_NATIVE: CPU 85.6 -> 79.1 ms a frame,
      frames over 50 ms 88 -> 63. With DES_FRAME_SKIP=0 (fix 72) too: 44, and none without the 3D scene (before 2 to 4%). They are still off by default.
    - Why the rest is uneven: the hand-over scatters over 9 ms with nothing that ties it to the panel (329 of 434 late frames). A pipeline that is in no cache costs 25 to 50 ms on the render thread.
433. **Android at 30: no frame without its scene, and a late frame is 34 ms long, not 50 (branch thor30, 2026-12-23).**
    - The frame skip of fix 72 fires when a frame took over 36.3 ms, 3 ms more than normal. Here the skipped frame takes a whole slot all the same, so a picture was lost and nothing won. DES_FRAME_SKIP=0 at 30.
      The step at 30 is a fixed 1/30 s with and without the skip, so the game's speed does not depend on it: a lost slot is lost either way, as on the console. (Fix 72's longer step is only for more than 30 fps.)
    - GCM_DRAIN_TICKS=1 and DES_LATE_FRAME=1 (fix 384) at 30: a frame that needs 34 ms used to wait for the 60 Hz point at 50. Up to 6.7 ms late are caught up within the next frame.
    - GCM_PUMP_THREAD=1 (deliver the vblank handler at once, on a thread of its own) works on Linux, Mac and Android too now. Off: not measured.
434. **Android: every frame stays on the screen for the same time (branch thor30, 2026-12-23; DES_PACE=0 = as before).**
    - At 30 fps the game made its frames evenly, but nothing tied them to the panel: they were shown at the first refresh after they were done, and the hand-over scatters over 9 to 11 ms, more than one refresh of 8.3 ms.
      In a model on recorded times only 73 % of the frames stood for exactly 33.3 ms, standing still.
    - Now (rsx_vsync_pace.h, rsx_vulkan_pace.h): a frame is meant for the refresh K after the last one (4 at 120 Hz, 2 at 60, 3 at 90); one that cannot make it is shown as soon as it can, and the next ones are K apart from there.
      The time goes with the present (VK_GOOGLE_display_timing); half a refresh before the one meant, so the system takes that one.
    - The game's 60 Hz clock takes the panel's refreshes (the lock of fixes 53 and 102, which had no refreshes on Android). They come from the times the system gives back for frames that were shown, five frames later.
    - The smallest spare time of the last 180 frames is steered to 4 ms by moving that clock a little against the panel, normally at most 0.5 %. After a stall, with more than half a frame of extra delay, up to 2 % for a second or two.
      So the delay a stall leaves goes away without a short frame. At most one and a half frames wait; beyond that one is shown short. While more than a fifth of the frames are late the clock is left alone.
    - Without display timing: the refreshes come from AChoreographer (four looks, five times a second), and a second small thread presents late. The thread that drains the commands and gives the vblanks never waits for a refresh, only if two
      frames are waiting already.
    - Log, every 5 s: "[pace] on, 150 frames in 5.0 s, on the screen: 99.33 % exactly 33.3 ms ...". It measures with DES_PACE=0 too, so both can be compared. Scenes with fewer than 300 draws are counted as "without a scene".
    - The panel is also asked for 120 Hz with ANativeWindow_setFrameRate: the activity's display mode alone may not keep the system from going to 60. Not proven to be needed.
    - Tests: test_vsync_pace.c (PC; 30, 40, 60, 120 fps, panels of 60, 90, 120, 144 Hz, a mode change, stalls, a game that is too slow, recorded times), test_vulkan_pace.c (arm64, run on the Thor: both ways, flush, lost swapchain, the real choreographer).
435. **Android: the speed switches of fixes 372 to 397 are on (branch thor30, 2026-12-23).**
    - DES_PHYS_THREADS=3, DES_DISPQ_FAST, DES_LOCK_TICKET, DES_JOBS_WAKE, DES_DRAW_NATIVE, DES_FX_SPU, DES_FX_NATIVE, DES_BREAK_NATIVE and DES_PHYS_NATIVE = 1 at every frame rate (android_main.cpp); each =0 in des.ini turns its own back.
      Their compare modes showed no difference on the Thor (fix 432).
436. **Android: no frame waits for a pipeline (branch thor30, 2026-12-23; RSX_VK_ASYNC_PIPELINES=0 = as before).**
    - The Adreno driver compiles per pair of vertex and fragment program: 28 to 41 ms for a new pair on a big core (up to 79), 0.3 ms for one its cache holds; render state, stride and target format are free. The render thread asked at the draw:
      up to 487 ms in one frame of a first visit, 14 to 16 ms in the frame of the first break of every session.
    - Now the workers of RSX_VK_ASYNC_SHADERS build the whole pipeline. Until it is there an ordinary draw is left out (after 3 ms of waiting a frame at most), as on the PC (fix 62). Draws into the picture itself, full-screen passes (menus, filters) and
      one-shot targets still wait, whatever it takes. Shadow and depth passes and draws inside an occlusion count wait 6 ms a frame at most, then one object's shadow is a frame or two late.
    - Every pipeline this install has used (pipelines.bin) is built at each start and kept, so the engine finds it finished. pipekeys.bin says which shaders a key of the engine led to: nothing is translated either. It holds for one build (its build id)
      and one set of RSX_*, DES_RES_* and LD_RES_* switches; anything else starts it anew. RSX_VK_PIPE_KEYS=2 compares.
    - The pairs this install has not used yet come from the player's own files (PS3_GAME/USRDIR/SHADER/*.shaderbnd, or .dcx in the PS3's EDGE form): 161 vertex and 1,260 fragment programs, 4,970 pairs by the rules of their names and by what one
      writes and the other reads. 216 of the 216 pairs of disc programs that a Thor had recorded in play are among them, with the same text. They are compiled once per driver version and build, for the driver's cache; an interrupted run goes on at the next start.
    - The list's threads: three at nice 10 while no scene is drawn; with 150 draws a frame or more two, at nice 19, on the slowest class of cores only. The workers for what the game is waiting for go first.
    - A cube map bound to a unit the program does not sample is no longer part of the key: 304 recorded pairs were 223. RSX_ENGINE_CUBE_BOUND=1 = as before.
    - Translating new programs costs the render thread 0.2 to 0.4 ms each and an arrival brings 25 at once: 4 ms a frame at most, the rest of the ordinary draws a frame later.
    - The recorded lists are written by the cache's thread, not by the render thread.
440. **Android: the audio mix thread sleeps until its block is due (branch thor30, 2026-12-23; AUDIO_SLEEP=0 = as before).**
    - Before every 5.33 ms block it slept in 1 ms steps and then read the clock over and over for the last 1.5 ms. Now one clock_nanosleep to an absolute time. The AUDIO_RATE line also says how late it woke ("late N mean N max ms"). The thread is called "audio mix".
    - Expected from the profile of study_spu.md: about 5 ms of CPU a frame at 30 fps. Not measured in the game yet.
441. **SPU jobs start without copying the local store twice (SPU_JOB_DIRECT, 1 = default, 0 = as before, 2 = both and compared).**
    - A task's program went into a scratch store and from there into the SPU's. Now it is loaded straight into the SPU's. Expected 1.0 to 1.2 ms a frame on the job threads.
442. **Lifted SPU code on arm64: shuffle without byte swaps, and no debug probes in local store accesses (DS_SPU_LS_NODIAG, on for Android; DES_SPU_DIAG=1 keeps them).**
    - Image 6: 338,850 lines of assembly before, 334,199 with the shuffle, 271,321 without the probes, 207,014 with 443 as well.
    - A build without the probes says so at the start if one is asked for in the environment.
443. **SPU single floats on arm64: the CPU rounds toward zero, only that form in the build (DS_SPU_RZ_ONLY; DES_SPU_RZ=0 = both forms, SPU_FLOAT_RZ=1 picks it, as before).**
    - The branch at every operation is gone. One operand goes through an empty asm, so the compiler does not work out constants with the wrong rounding.
    - On the Thor: 190.8 million lanes (class pairs, exponent triples) against the exact reference, 0 differ; constants and double precision 0 differ. DES_SPU_RZ=check compares while playing.
    - With the branch it had saved about 2.4 to 3.3 of 25 ms of SPU job time in breaks. Without the branch: not measured.
444. **Android: an SPU thread that waits stops in WFE instead of reading the clock (SPU_WFE=0 = as before).**
    - The wait for a lost reservation, the dispatcher's wait for a queue and the wait at the ticket lock. A write to the watched line wakes it; the kernel's timer events wake it after 100 us at the latest, so the spin times are 50 us shorter.
      Off by itself on a kernel without those events.
    - On the Thor: a store is seen after 297 ns on average, 7.9 us at most (before 383 ns and 301 us). A 50 us wait without a store takes 105 us on average, 156 at most.
445. **Imports, system calls and indirect calls without a search.** The search over all lifted functions for the name of the caller ran at every import; now the raw return address is kept and the reader (hang report, sampler) searches.
    The table of recent indirect calls uses its odd places too. Two environment reads per call are gone. Expected 0.2 to 0.4 ms a frame, most of it Havok.
446. **The vsse pass has NEON forms (Android; before, x86 only).** On the Thor every one of the 182 forms is equal to the lifted code; common ones take about 1.8 ns instead of 9.
447. **PPU vector floats on arm64: NaN rule in 2 instructions instead of 10, NEON forms of vmaxfp, vminfp, vrefp, vrsqrtefp, vcmpequw, vslw, no run-time switch per operation.**
    - 56 million vectors on the Thor against the scalar reference, 0 differ (both settings of VSCR[NJ], every pair of special values). tools/tests/neon_shim knows the new operations and gives Arm's NaN.
    - Instructions in Havok's contact functions, with 446: 0124A108 18,800 to 12,089; 0124C948 22,261 to 14,171; 012550A8 25,090 to 19,975; 01260F38 15,344 to 11,737; 01258160 9,660 to 5,299. Time in the game: not measured.
448. **Android: DES_PERF_HINT=2 reports the work of the busiest thread, not the frame time.** At a held 30 the frame time says "just on time" for ever, so the system never learns there is room (or none). Default stays 1 until an A/B shows a gain.
449. **Android: two faults from reading 434 and 436 again (branch android-next, 2026-12-23).** Found by reading, not seen in the game.
    - Without display timing (DES_PACE_TIMES=0, or a driver that has none) the render thread could ask for the next image while two frames were not presented yet: one in the queue, one just taken out of it by the present thread.
      With one spare image Vulkan does not promise a third, and the wait held the lock the present needed: a hang. The frame taken out counts now. A search over every order of the two threads' steps finds the hang with
      the old rule (3, 4 and 5 images) and none with the new one; test_vulkan_pace.c checks the number of images that are out. The Thor has display timing and does not come here.
    - The disc's list was marked as done although the driver's cache could not be written (full storage): it was never built again, and the hitches of 436 stayed. Now only a written file ends it.
450. **Android: the frame pacing of 434 did not hold on a panel that is not quite 120 Hz (2026-12-23).** Seen in its first run on the AYN Thor.
    - The Thor's "120 Hz" panel runs at 117.9 to 118.0 Hz (screen times of ten recordings, SurfaceFlinger's and Vulkan's; a little faster as it warms up). vkGetRefreshCycleDurationGOOGLE says 8.3333 and 8.4837 ms in turn.
      The first was taken as the truth and the second as another display mode. So the grid was off by 1.8 %, one frame in seven shown a refresh early and the next one long, or it was let go ("[vblank-lock] not locking ... 117.8 Hz").
      At the title screen 60 to 83 % of the frames stood for exactly four refreshes; 98 to 99 % in the few stretches with the right period.
    - Now the period is measured from the refreshes themselves; the system's word only tells another display mode (more than 5 % away). A panel may be 3 % off the rate wanted, on Android also for the game's 60 Hz clock.
      At 30 the game then makes 29.5 frames a second there and runs 1.8 % slow: the step stays 1/30 s. At 60 the step follows the real time.
    - test_vsync_pace.c has this panel: 60 % and 33 % with the two old ways, 100 % now. (Commit 240a450 rounded the period to 120 Hz instead, which is wrong.)
451. **Android: the pacing finds out which refresh the system takes a frame for (2026-12-23).** From the first two runs with 450 on the AYN Thor (thor/smooth/runs/now1, now2).
    - With 450, 98.1 % of 10,027 frames stood for exactly four refreshes (79 to 81 % before), none over 50 ms outside of breaks and explosions, first visits included. The rest were mostly pairs: one frame a refresh late, the next one short.
    - 6,586 of 6,679 frames were shown one refresh before their plan: 4.2 ms before the time asked for. The system compares that time with its own idea of the refresh, which lies later than the screen time it reports. So the reserve of 4 ms was gone and
      a frame that took a little longer missed its refresh.
    - Now that offset (the "edge") is measured: while no scene is drawn, single frames are asked for at the middle of the range it can be in, five of them until it is known to 0.6 ms. Frames are then asked for half a refresh from either side of it.
      Twelve frames in a row shown before their plan start the search again. The [pace] line says "edge n ms".
    - test_vsync_pace.c has six edges from -3.5 to 11.5 ms: 100 % each; 53 % without the search from 4.3 ms up. On the device it costs up to a refresh (8.5 ms) more delay than with 450, as frames now really come when planned.
452. **The walker stops at every flip marker (GCM_FLIP_CATCHUP=1 = as before; 2026-12-23).**
    - The walker that reads the command stream ran on past a flip marker when 64 KB or more were waiting behind it. The rule is from titles that would hang otherwise. Right after the ring wraps, the amount waiting looks large although little is,
      so a frame was joined with the next one: 3 times in 15 minutes on the AYN Thor (e.g. 1,663 draws in one frame and 27 in the next). The player sees one frame twice as long.
    - With GCM_NO_TITLE_RECYCLE (Demon's Souls sets it everywhere) that hang cannot happen, so the walker now always stops there.
453. **A whole scene was missing for one frame: the game's own fault, only seen when the graphics side is slow (2026-12-23).**
    - On the AYN Thor two to three frames in five minutes had only a third of their draws. The render thread hands its commands to an SPU task through a ring of 1 MB (0x1054B280). When the SPU has to wait for the graphics side, the ring
      runs full, and every writer waits for room: usleep(30), look again. One does not: func_00D22670 (viewport, the only entry of 0x20 bytes) sleeps once and writes without a second look (0x00D229A4: bl usleep; nop; b 0x00D22704).
      On a PS3 the SPU had always gone on by then. Here it sometimes had not, the writer passed the reader, the ring looked empty, and a whole lap of it, some 700 draws, was dropped.
    - Now it looks again, as the others do. Shown with GCM_LOST_FRAME=<n>, which records every wait on that ring with its caller, the writer's and the reader's position: in all losses this writer slept once with the reader exactly 0x20 bytes ahead.
    - The same code runs on every platform. In the patches of Asia, Japan, their 1.04 updates and Europe since 2026-12-24 (checked against each EBOOT word by word and applied to fresh lifts; not built or played).
454. **Android: three faults in the pacing of 450 and 451 (2026-12-23).** Found by reading the code and the logs of nine runs with 451; run on the AYN Thor together with 455 to 457, see the end.
    - The edge was thrown away when the system named another refresh rate for a moment (the AYN Thor names 60 Hz for a while after the app takes the screen) and was searched again only in frames
      without a scene. Now it is kept for up to three rates and used again; while a search runs, the old value stays in use.
    - An edge that is too high was never corrected: the plan moved a refresh later every 18 frames, without end. When it moves for the third time within 100 frames each, the edge goes down by half a
      refresh and is searched again. Not seen on a device: the edge was constant in every run.
    - A frame counted as late when its hand-over plus the usual way to the screen (about the 90 % value) passed its refresh. Some still came on time, and only the frames after them had moved: the fault
      made the long frame. Now it counts as late when short by more than 2 ms. In the full route (route1, 7,444 frames, replayed) 6 such false alarms become 3, for one more real miss; in the six walks before it
      all 8 false alarms were short by 0.3 to 1.9 ms.
    - The draw count given to the pacing was the one of the frame before; the [pace-f] lines were off by one frame.
    - test_vsync_pace.c: away for 20 s with 60 Hz named on return, the edge falling in play, frames a little short once in 800. With 451's rules a model of the first gave 49 to 63 %, of the second 94 %.
    - Left: most uneven frames in the walks (42 of 50) were finished 10 to 18 ms before their refresh, asked for in time, and still shown one refresh late. That is on the system's side; the cause is not known.
    - On the Thor with 454 to 457: walk 99.84 % (13 of 7,989 frames off; the two before: 5 and 13), route without the breaking and explosions 6 of 4,308 off (was 7 of 4,301), explosions 93.0 % (88.9). Home and back, and the screen off and on, work and the picture is right.
      The edge was kept. But for half a minute afterwards 90 to 99 % instead of 100: frames finished in time and shown a refresh late.
    - Why is not known. It looked as if frames handed over early slip more often, but see 458.
    - The Thor's display hardware turns the picture itself (composition DEVICE with ROT_90), so 455 changes nothing there.
455. **Android: the picture is drawn turned, as the panel is built (DES_PRETURN=0 = the system turns it; 2026-12-23).**
    - A phone's panel is upright and the game is held sideways. The swapchain was made upright for the game (preTransform IDENTITY), so the system turned every frame. On the Pixel 10 Pro XL the display hardware cannot do that
      for RGB pictures (dumpsys SurfaceFlinger: composition CLIENT, kRgbTransformNotSupported), so it was done on the GPU, 30 times a second. A frame took about 31 ms from the hand-over to the first refresh that could show it.
    - Now the swapchain has the panel's own transform and its images have the sides swapped. One render pass clears the image (the bars) and draws the picture turned, in place of the clear and the blit; the overlays are turned the same way.
      When the device is turned over, presents answer VK_SUBOPTIMAL_KHR and the swapchain is made again (looked at twice a second at most). The log says "the panel turns the picture by n degrees: drawn turned".
    - Only with the direct present. The old present (VK_PRESENT_DIRECT=0), the window dump and any failure leave the turning to the system, as before.
    - The overlays' vertex shader takes a corner and two sides now, on Linux too; without turning the coordinates are the same as before.
    - Measured on the Pixel 10 Pro XL (30 fps at 120 Hz, 455 to 457 together against 454): the game's layer is composed DEVICE instead of CLIENT; hand-over to screen 36 instead of 43 ms standing, 41 instead of 47 ms walking; a frame needs about 30 instead of 35 ms.
      Walk of 5.5 minutes: 99.92 % exactly 33.3 ms (was 99.81), frames a refresh short 0 (was 8), one of 67 ms from the game's own threads. Route without the breaking and explosions: 7 of 4,351 frames off (was 24 of 4,313). Power: see 457; the turning by the system costs 0.1 W at most, about what the measurement scatters.
456. **Android: the pacing's reserve learns how much a phone needs (2026-12-23).** From the first runs on a Pixel 10 Pro XL.
    - Almost all uneven frames in normal play there were handed over in time and planned right, but the phone needed 0 to 7 ms longer to the screen than was left. They came one refresh late and the next one was short. The reserve was a fixed 4 ms.
    - Now such a frame raises the reserve by what it was short by plus 1 ms: at most 2 ms a time, at most 4 ms in all (a quarter of a frame at high rates). 1 ms is given back after five minutes of play in which no frame needed it.
      Frames the system shows late with time left (AYN Thor), stalls, late frames, probes, scenes without draws and frames on their way during a change of the display mode do not count, nor does the first 5 s after them.
    - Recorded frames replayed through the old and the new rule: Pixel walk1 28 -> 24 uneven gaps in 5.4 minutes, 2.9 ms more delay; route1 79 -> 78, 2.0 ms more. Looped nine times: 243 -> 155 and 711 -> 678, 3 to 4 ms more. Thor route1: nothing changes.
      8 ms at most instead of 4 costs 2 ms more delay and saves hardly anything. The replay cannot show how the game reacts to its moved clock, and the logs are from before 455, which changes how long a frame needs.
    - On the Pixel with 455 it never had to raise the reserve (walk and route, 10 minutes): the frames that were short before no longer are.
    - Left: the frames that teach it, and bursts (a raise takes 1 to 2 s to take effect). DES_PACE_RESERVE_MS sets the part without the learned one; DES_PACE_LEARN=0 turns the learning off.
    - test_vsync_pace.c: one frame in 800 that needs 5.5 to 8.5 ms more: 42 to 149 uneven before, 4 to 6 now; giving back; and the cases that must not count, a mode change among them.
457. **Android: the performance hint judges real frames; five pieces of pull request 79 (2026-12-23).**
    - The hint thread counted the frames in windows of just over 100 ms. At a held 30 some windows hold two frames, and it reported those as 50 ms: in the recorded 16 minutes on the Thor 469 of 9616 reports were too long, now 25, all behind a real delay (replay).
    - It now takes the times of the game's own flips (`cellGcm_last_flip`, cellGcmSys.c) and adds up how far the frames are behind, with 4 % allowed; late is 40 % of a frame or more. Held 30, 29.5 and 60 are never late. One frame of 50 ms alone counts only sometimes, one of 52 ms or more always.
    - In time the report is exactly the target. A mean below it is only scatter at a held rate; reported as it is, it would ask for less speed all the time.
    - The session holds the threads that take 2 % of the time and is made anew only when a busy one (10 %) is missing or gone, in both modes: 2 to 4 sessions instead of 42 in that run by replay, but no fewer in the 60 fps run.
    - `DES_PERF_HINT=2` measured the busiest thread, mostly the sound synthesiser. It now takes the frame's way: main, ChrInsMan, ChrProxy and the longest Havok thread in turn, or the longest of HighGraphics, the SPU dispatcher and the render thread, plus a quarter. The default stays 1, which never asks for less speed.
    - From pull request 79: `sys_lwmutex_trylock` gives EBUSY (0x8001000A) for a lock another thread holds; it gave ETIMEDOUT, which the game's own wrapper (0x00A663A0) takes for success. SPURS jobs are laid out in their context's own store, without a calloc, a 256 KB copy and a free per job (`SPURS_JOB_LS_KEEP=0` also leaves out the copy afterwards). An NV308A inline transfer writes all of its up to 1792 words (words from 256 on were dropped). The reservation list has one entry per context instead of one per thread start. lift_opt.py takes `__attribute__((weak))` on either side of `void`.
    - Tests: tools/tests/test_perf_hint.py, test_lwmutex_resv.py (Windows only), test_lift_opt.py, libs/video/tests/test_nv308a_inline.c. The pull request's parts are not yet played with on PC, Mac or Linux.
    - Power on the Pixel 10 Pro XL, read from its supply rails with perfetto (android.power), 108 s of walking in 1-1, each setting twice in mirrored order, at 37 C skin: hints 1 3.84 W, off 3.92, 2 3.90, 1 with DES_PRETURN=0 3.97, each +- 0.09: no difference that can be told apart.
      The clocks are the same too (2.7 GHz on the middle cores in every mode). Uneven frames of 7,200: 21 with the hints off, 3 with 1, 0 with 2. So the hints are worth having for smoothness, not for heat. About 2.3 cores are busy at 30 fps, 1.7 W of the 3.9; only less work makes the phone cooler.
458. **Android: leaving the app adds nothing to the pacing's reserve (DES_PACE_BACK=0 = as before; 2026-12-23).** From home1 on the AYN Thor. Run on the AYN Thor, see below.
    - In the last second before the app was left the system took longer with the frames. One of them (1781, short by 3.9 ms) raised the reserve of 456 by 2 ms, and it stayed raised after the return.
    - It is not known beforehand that the app will be left. So a raise still counts at once, what is added to the reserve is noted every 3 s, and a new swapchain (or another number of refreshes a frame) goes back to the note that is 3 to 6 s old. It never goes up this way. The log says "pacing: reserve as before the last seconds".
    - What was counted in a row (late frames, frames off their plan, plan moves, a probe on its way) starts again too. The grid, the edge, the game's clock and the lead stay.
    - The lead, the usual time to the screen, had gone from 9.9 to 17.8 ms as well. It is left alone on purpose: with a lead that is too low the new cadence is too tight, and the steering needs seconds to make up for it.
      Made-up returns in recorded frames (replay): taking the lead back too gave 5 or more extra uneven gaps in 4 of 55 to 6 of 55 returns on the Pixel's routes and in 2 of 55 on the Thor's; the reserve alone in none, but for one on a Pixel route from before 455.
    - Replay of home1 (a Python copy of the rule, which gives the logged plan for 2,221 of 2,271 frames): 26.2 -> 22.3 ms from hand-over to screen after the first return, 30.1 -> 25.3 after the second. The old rule adds 4 ms there and added 2 on the device, so about half of that is to be expected.
    - Correction to 454: that a frame slips because it is handed over early is neither shown nor excluded. Late frames in a row were counted singly, and most slips were after a return. Equally early (21 to 27 ms), 1.7 % slip after a return and 0.14 % otherwise.
      Earliness alone gives only a weak hint (mean rank of the slipped frames 0.58, chance 0.50, z 1.7, 33 slips). A slipped frame's "need" is mostly the usual one plus a refresh. Why this happens more often after a return is not known.
    - So no thread holds finished frames back with display timing. To settle it: the same walk on the Thor with DES_PACE_LEARN=0 and DES_PACE_RESERVE_MS=4 against 12.
    - test_vsync_pace.c: leaving after odd frames, old and new way; what was learned 10 s before stays; leaving again after 1, 3 and 6 s; two new swapchains in a row; a new start after some was given back.
    - **AYN Thor, 9f206fa, 2026-12-23** (Boletaria standing, home key / screen off / home key, order on, off, on, off; six returns each way). The reserve was taken back in 4 of the 6 returns (raised to 6.0 to 8.0 ms before).
      | after a return | uneven, on | uneven, off | hand-over to screen, on | off |
      |---|---|---|---|---|
      | 0-5 s | 37 of 893 (4.1 %) | 51 of 895 (5.7 %) | 24.1 ms | 28.4 |
      | 5-15 s | 4 of 1,762 | 4 of 1,761 | 21.2 | 24.1 |
      | 15 s on | 11 of 1,996 | 8 of 2,142 | 20.7 | 22.5 |
      So 2 to 4 ms less delay; evenness is not clearly different (0-5 s: z 1.5). From 5 s on both ways are at 99.6 to 99.7 %. The half minute of 90 to 99 % in home1 (fd99c8a, the same rule as "off") did not come back in 12 returns; its cause stays unknown.
      The trace of the system's frame timeline holds no entries for the game's own layer, so it cannot name the reason of a slip.
    - **60 fps on the Thor, same build** (DES_FPS=60, 118 Hz panel, so 59; Boletaria stand, walk, turn, 220 s): 95.4 % of 12,933 frames exactly 2 refreshes, 3 over 50 ms, 1 over 67; the 5 s windows from 83 to 99.7 %. Hand-over to screen 13 ms.
      Processor 84 C in the middle, 86 at most (30 fps walk: 61 and 66), battery 26 C. No long run and no other world measured.
    - **The explosion of 26 barrels again, with call stacks** (simpleperf 2 kHz, smooth/boom.sh and crit.py; the recording itself costs something): 18 frames over 45 ms, 14 longest 832 ms in all. In 588 of them a Havok thread ran; func_011BF690 (new pairs, one thread only) CPU 149 ms, 10 to 37 ms of every one of these frames.
      Longest frame 110 ms: Havok 78, of it 30 the new pairs. Break of 200: 115 ms, Havok 81, of it 35. So sharing out the new pairs over the three threads can take 7 to 24 ms off a slow frame, more than was thought from the old samples. Wrong, see 459: they are shared out already.
459. **Android/Havok: the time of impact step: scratch memory that fits, no other PPU thread for a few pairs, a short look before a thread sleeps (DES_PHYS_SCRATCH, on for Android; DES_PHYS_QUIET, DES_PHYS_SPIN, off; 2026-12-24).** Measured on the AYN Thor, see below.
    - Correction to 458: func_011BF690 is not "new pairs". It is the time of impact step, one event after the other, and each event depends on the one before. Its tasks (type 0xF, made in func_011DD538) already go through the job queue to the other Havok threads (queue 0) and the SPUs (queue 4). So there is nothing left to share out, and the 7 to 24 ms named there cannot come from sharing.
    - What the recordings of 458 show instead: during func_011BF690 the first thread runs only about half of the time (307 of 596 ms in the explosion, 207.5 of 400 ms in the break of 200). In most of the longer gaps nobody does a task: probably wakes that come late, or threads without a core.
    - The queue's policy: in every update the game sets policy 2 (func_001D1E30, func_011DDB00, func_010CE738). The PPU threads then look into queues 0 and 1 only; integrate and collide jobs in queues 3 and 4 are done by SPUs alone.
    - `DES_PHYS_SPIN=<us>` (up to 2000): func_010D43E8, the wait of the queue's semaphores, counts its thread asleep and goes into the kernel at once. With the switch it first looks for a wake for that long (on ARM in WFE, so up to 100 us longer). It only reads; the program's own loop takes the wake afterwards.
      A wake that comes meanwhile costs no system call on either side. Only for calls from the queue's own functions. The SPU threads' side has had such a time since 144: SPU_LR_WAIT_SPIN_US, 50. The price is cores that wait instead of sleeping.
    - `DES_PHYS_SCRATCH=1`: for every event the program takes a block of 128 KB and 16 bytes from the first Havok thread's scratch memory, which is 128 KB. It never fits, so that block and the small ones after it come from the game's heap under locks. With 256 KB they fit (128 to 1024 = another size in KB). The two functions are 73.5 of 514.5 ms of the first thread's time there, about 1.4 ms in a slow explosion frame: the most this can give.
    - `DES_PHYS_QUIET=<n>`: for n tasks or less in queue 0 no other PPU thread is woken, and in a larger round not for the last n; the first thread does them itself. The tasks, their result buffers and the order in which they are put together stay. It can cost time (the helpers do about 44 % of the pair work), so n has to be measured.
    - The first version also left out the wake of an SPU thread for queue 4. With policy 2 nobody else takes from there, and the first thread slept for ever. Both reviews found it; the unit test had only used policy 0.
    - `DES_PHYS_PAIRS_LOG=1`: every 5 s how many rounds there were, by the number of PPU tasks, how long they took, how many tasks went to the SPUs, and how many waits DES_PHYS_SPIN ended in time.
    - No compare mode: nothing is calculated in a new way. Which PPU thread does a pair was open before too.
    - Hooks in func_010CF7A8, 010D0EB8, 010D3A78, 010D43E8 (unit 093), 011DD538 (103) and 01328E80 (110), US disc only; native part in project/ds_phys_native.cpp.
    - test_phys_rounds.py: the program's own queue code with up to 3 PPU and 3 SPU threads (these a model), 4 at once, policies 2 and 0, 4,000 rounds each, seven settings of QUIET and SPIN: every task once, no wake left over; the lifter's text and lift_opt's for Windows and Android, on a PC. With 2 + 2 threads and policy 2 the sleeps fall from 4,845 to 292 with 300 us. The first version's fault is found.
      The scratch memory: 10 events, 10 times to the heap before, never after.
    - **AYN Thor, 3a4275d, 2026-12-24** (Stonefang: break of 28, break of 200, 26 barrels; 30 fps; 10 runs, a warm-up and nine in mirrored order; two-sided permutation test, 5 runs without against 4 with, over the other switch).
      | | without | with SCRATCH=1 | p | without | with SPIN=200 | p |
      |---|---|---|---|---|---|---|
      | mean time of a round | 144 us | 135 | 0.008 | 140 | 140 | 0.91 |
      | time over 33.4 ms in frames over 40 ms, a run | 488 ms | 411 | 0.04 | 469 | 435 | 0.41 |
      | longest frame | 103 ms | 91 | 0.016 | 96 | 100 | 0.71 |
      | frames over 45 ms | 14.2 | 12.0 | 0.25 | 14.2 | 12.0 | 0.25 |
      Several values were tested, so only the round's time counts as shown by itself; the others point the same way.
      SPIN ends 85 to 95 % of the waits without the kernel, and yet a round takes as long as before: late wakes are not what the time goes to. It stays off. QUIET=2 had one run (134 us, 407 ms): open.
      A round is 3 to 6 PPU tasks and takes 100 to 200 us; an explosion has about 7,000 of them in 10 s. The longest frames are still 75 to 100 ms.
    - Not yet checked with SCRATCH=1: an ordinary route through several worlds (128 KB more of the game's memory).
460. **Havok: the pairs of a time of impact round without the job queue (DES_PHYS_DIRECT=<n>, 1000 = always on Android, off elsewhere; 2026-12-24).** Measured with 461 and 462, see 465.
    - In the explosion there are about 5,000 rounds of 4 to 6 PPU tasks, about 100 us each. A good part of that is thought to be handing out: lock, wake, sleep.
    - With the switch the first Havok thread does the PPU tasks of a round itself when there are n or less (0 = never, 1000 = always; 1 is not "on", it means only rounds of one task). What an SPU can do goes to queue 4 first, as before, and the first thread waits for it afterwards.
    - The tasks are those the queue would hand out (func_0121D0A0: number, pairs, + 4), done by the program's own func_011E3DE8 on the same place of the stack, with a context made as func_011DD1D8 makes it. func_011E7EC0 puts the results together in the old order. No calculation is new, so there is no compare mode.
    - func_011E3DE8 ends by reporting its task to the queue as finished. For these tasks that call is left out: the queue never gave them out, and its count of work would fall below zero.
    - Without SPU pairs func_011DD1D8 is left out too, but only if nothing is in work and nothing is in a queue.
    - The new times of impact now always go on their list in the order of the tasks; with several threads that order was open.
    - The price: the other PPU threads no longer help with the pairs (they did about 44 %). Large rounds may get slower, hence the limit n.
    - If the program's memory gives no block for the thread context, the round goes through the queue as before. The first version lost r0 and r4 on that way and would have crashed; the review found it.
    - DES_PHYS_PAIRS_LOG also says how many rounds went without the queue and how long they took.
    - Hooks in func_011DD538 and 011E3DE8 (unit 103), US disc only; native part in project/ds_phys_native.cpp.
    - test_phys_direct.py: the program's own round, task, results and queue with and without the switch, made-up pairs, 0 to 20 a round, 1 and 4 a task, 1 and 3 PPU threads, with and without SPU threads (a model). Job fields, context, results, order and counters are the same, the stack is used less deep. 19 faults made on purpose are found.
      Its first version compared two heap addresses as well, which depend on how quick the helpers are, and failed at random; now these count only with one PPU thread. 1,709 runs in a row without a difference.
    - test_phys_native.py counted every ds_phys_ hook of the patch and had failed since 459; it now takes only those of the sort and the sweep.
461. **DES_WAKE_FAST=1: cheaper wakes between PPU and SPU threads on Linux and Android (on for Android, off on Linux; 2026-12-24).** Measured with 460 and 462, see 465.
    - WaitOnAddress was 64 mutexes with condition variables, and the wake of an SPU thread that lost its reservation was made while the program-wide lock-line lock was held: everybody else waited for the length of a system call.
    - With the switch WaitOnAddress is a private futex (8 byte values: the first half, all 8 bytes compared before each sleep and once a second). Under the lock the sequence number is raised and the address noted (up to 15; more are woken at once, as before); the unlock makes the calls. Only the address is used then, so the SPU context may be gone.
    - ppu_stwcx32 and ppu_stdcx64 also held their reservation spin lock during that wake, and Havok's queue posts through them (func_010D4808). With the switch the reservation lock is given back first. On the model, 3 PPU threads posting to one word: without this order 28 % fewer hand-offs than with the switch off and four times the failed commits, with it 7 % fewer and a sixth of them.
    - Event queues and semaphores signal after the unlock. A counter raised under the mutex keeps destroy waiting until the signal is over. No condition variable is made for an SPU context where nobody ever slept on one.
    - Without the switch: sys_event_queue_receive asked the environment for PS3_EVT_RECV_TRACE at every call, and for YDKJ_Q23STACK on queues 2 and 3; now once.
    - Unchanged: Windows and macOS apart from that, event flags, the timer's events, the taskset callback.
    - test_wake_fast.py: the runtime's own text, on Windows over a model of futex and pthread, 4 cores, a poll of 1 s so that a lost wake shows. None lost either way, also with random delays between unlock and wake and 21 sleepers; three faults made on purpose are found. The test's first version had two faults of its own at the end of a run, a token or a sleeper left behind, with the switch off too.
    - The number of kernel calls does not fall (ticket lock 3.8 and 3.8) and rises with posts close together (2.5 to 4.2 a hand-off), probably because more threads are asleep again at each post.
    - Several functions lose their PGO profile, also with the switch off: compare 0 and 1 on one build. Open: the real kernel, the Thor, a new profile.
462. **Havok: which triangles of a map mesh does a box touch, natively (DES_PHYS_MOPP, on for Android, off elsewhere; 2026-12-24).** Measured with 460 and 461, see 465.
    - Every loose piece asks each map mesh whose box it touches for its triangles, in every step and every event of the time of impact step. The mesh holds a tree of byte commands (Havok's MOPP); func_01286120 and func_01285458 walk through it, one guest byte at a time. In the explosion of 26 barrels that was 57.5 ms of processor time in the 14 longest frames, 40 of it on the helper threads.
    - `DES_PHYS_MOPP=1`: project/ds_mopp_native.cpp does the walk. It loads a command with its numbers at once, and keeps the other half of a split on its own stack instead of calling itself. The walk only reads; the keys go on the program's list at the end, in the same order, and the list grows through the program's own function at the same moments.
      What it does not know goes to the lifted code from the start: a command without a meaning, a jump out of the tree, more than 255 open splits or 23 scales, the fourth property command. A script walked all 963 trees of the maps completely and found none of the unknown commands or jumps, and at most 9 scales.
    - `DES_PHYS_MOPP=2` compares: the program's own code does the work, and every 5 s a line gives the differences, the share of queries without a hit and both times. The two take turns going first, because the second finds the tree in the cache. The native time is without the writing of the keys, which this mode does not run, and the factor it shows is a little too good (3.2 instead of 2.6 times for queries without a hit, on a PC).
    - One hook in func_01286120 (unit 106), US disc only. It changes that function's shape, so the recorded Android profile no longer counts for it until the next recording.
    - test_mopp_native.py: made-up trees of every command, 2.3 million queries in each of three forms (the lifter's text, lift_opt's for Windows and Android), no difference; with `--maps` also the 963 trees of the player's own maps. The list grows with the program's own func_01099730. The review's faults showed that the first version of the test missed large numbers in the commands (chunks over 255, jumps over 32 and 64 KB); these are in now. Of 43 faults made on purpose 40 are found, the other three cannot change a result on a PC.
      A second test with an interpreter written separately (raw bytes, large numbers, trees at the end of memory; about 42 million queries) found no difference; it is not in tools/tests.
    - A larger box always found at least the keys of a smaller one inside it, so remembering empty places would be exact; not built.
    - On a PC (x86) a query of a map is 2 to 3 times as fast: about 590 instead of 1,580 ns with a hit, 80 instead of 205 ns without. Tried and left out: a form without branches for the nine commonest commands, slower.
    - For the Thor 0.3 to 0.7 ms of a slow explosion frame are expected (a guess).
463. **A record of a freeze: who waits for what when the game stands still (DES_FREEZE_LOG, on for Android; 2026-12-24).**
    - The reason: one run on the AYN Thor (uA1, build 3a4275d, Stonefang, 4.7 s after a break of 28 objects) stopped for good. No game step any more, every thread of the game asleep, the sound went on. One of 173 logs. The cause is not known.
    - What the recording shows: in the last window main used 0.75 ms, ChrIns and ChrProxy nothing, and the physics of that step never began. main then waits either for its batch of animation tasks (func_003CA678; SPU program folder 0009; no time limit) or for ChrIns' answer.
      A task that ended at a stop before its post, or that was never started, would look like that, and neither said a word in the log. The switches of 459 are not on that path. The release v2026.12.17 has the same silent places.
    - project/ds_freeze.cpp looks once a second. No game step for 3 s after at least 20 s of play, not while a movie or a cutscene plays, the app is away or a thread is busy (up to 30 s): it writes files/logs/freeze_<time>.txt and the log, and once more 5 s later.
      In it: what each PPU thread sleeps on, with its call chain; the running SPU tasks with their reserved line, then and now; the last 64 tasks that ended and with which stop code; Havok's job queue; the ticket locks; what stands out (a lost wake, a ring of waits).
    - DES_FREEZE_KICK=1 (off) wakes every sleeper after the second report and says whether the game went on: a lost wake or a real ring. DES_FREEZE_TEST=<s> makes a report without a freeze. DES_FREEZE_LOG=0 turns it off.
    - New log lines: "[spu-stop]" for a task that ends at another stop than its exit; "[spu_workload] no thread for a task" when the system gives no thread. That start was given up without a word, and the game waited for the task for good. It is tried again for 2 s now (Linux, Android, macOS).
    - The slot of an lwmutex was published with a plain store. ARM may show the address before the semaphore behind it, and a wake in that moment would be lost. Release and acquire now. Only at the first use of a lock, so hardly the freeze above.
    - test_freeze.py: made-up threads with a lost semaphore wake, a missed line change and rings of two and three lwmutexes; loading, sound threads and slow steps give no alarm.
464. **Android: Havok's step on one PPU thread again (DES_PHYS_THREADS, 3 -> 1; 2026-12-24).** 383 brought more threads and Android had 3 since then. On the AYN Thor that was the main reason for the slow explosions.
    - AYN Thor, tuned build of 1eb4e61, 30 fps, Stonefang (break of 28, break of 200, 26 barrels), settings only, mixed order:
      | | 3 threads (2 runs) | 2 (2) | 1 (3) | 3 with DES_PHYS_QUIET=6 (2) |
      |---|---|---|---|---|
      | a round after the explosion, about 5,000 of them | 106-114 us | 67-69 | 40-41 | 50-51 |
      | time over the frame in the last 42 s | 517-620 ms | 260-323 | 165-191 | 147-177 |
      | frames over 50 ms | 10, 10 | 7, 5 | 2, 2, 1 | 4, 4 |
      | longest frame | 102, 96 ms | 79, 84 | 80, 67, 75 | 77, 77 |
      | Havok's processor time, busiest 4 s | 3370 ms | 2690 | 1820 | 2680 |
      Four more runs with 3 threads from the hour before (uB1 to uB4): 97-109 us, 384-571 ms, 8 to 13 frames over 50 ms.
    - A task of a round takes 10 to 20 us. Handing it to another thread costs about as much, for the one who gives and the one who takes, and the rounds come one after the other.
    - The measurements of 383 were made on a PC, those of 433 to 447 on the Thor always with other switches changed at the same time. PC, Mac and Linux keep their setting; not measured there again.
465. **460 to 462 on the AYN Thor (build dc0a73d, tuned; 2026-12-24).** Stonefang, break of 28, break of 200, 26 barrels, 30 fps, one Havok thread unless said; 5 settings, 3 runs each, mixed order. The ranges are the runs.
    | | base | DIRECT=1000 | DIRECT + MOPP | DIRECT + MOPP + WAKE_FAST | DIRECT, 3 threads |
    |---|---|---|---|---|---|
    | a round after the explosion, about 5,000 of them | 40.0-43.7 us | 37.4-38.7 | 37.5-38.8 | 33.8-35.3 | 42.6-44.4 |
    | all rounds, about 11,900 | 70.3-73.4 us | 64.1-65.8 | 64.4-64.8 | 60.9-62.3 | 69.7-71.8 |
    | time over the frame, last 42 s | 189-302 ms | 145-267 | 136-188 | 70-139 | 134-212 |
    | longest frame | 67-72 ms | 72-83 | 67-73 | 58-62 | 66-81 |
    | Havok's processor time, busiest 4 s | 1816-1965 ms | 1765-1844 | 1665-1735 | 1640-1698 | 2598-2689 |
    - Together with 464: time over the frame about 570 -> 105 ms, longest frame about 100 -> 60 ms, against the three threads of the evening before.
    - DIRECT alone saves 3 to 4 us a round. The hoped for 5 to 9 ms a frame were counted against three threads; most of that is 464.
    - Three threads for the ordinary step with DIRECT are no better than one and cost 800 ms more processor time.
    - WAKE_FAST is the only one that shortens the longest frame. It changes how every SPU thread is woken, so it stayed off until a long run: three runs of 20 minutes at 60 fps through Boletaria, Shrine, Latria and Stonefang with it, two without, none stood still, no line about a refused event or a lost task; on the PC 2.3 million batches of the animation tasks with it (466). On for Android since then. Not proof against the freeze of 463 (1 in 173 logs).
    - DES_PHYS_MOPP=2: 0 differences; 80 to 83 % of the queries find nothing; the native walk is 3 to 5 times as fast (the compare mode shows a little too much); one query was left to the lifted code.
    - The recorder of 463 works on the device (DES_FREEZE_TEST=60 with KICK=1): report 1 took 220 ms, report 2 21 ms, all six kinds of kick were made and the game ran on.
466. **Main and ChrIns could miss each other at the hand-over of a step: the game stands still for good (the game's own fault, all platforms; 2026-12-24).** func_002A6E28 gives ChrInsMan a step (writes 0 to its byte +1C, posts), func_002A6660 waits for the answer without a time limit. The other side, func_002A6AA8, set main's event first and wrote +1C = 1 after it. When main came back with the next step between the two, ChrIns found "done" in the byte, dropped the step, and main slept for ever (lr 002A668C).
    - The byte is now written before the event is set (ppu_recomp_024, loc_002A6BC0).
    - Measured on the PC with the program's own three functions on the runtime's sys_mutex.c and sys_cond.c, the step's work left out: before, it hangs in all three tests (after 1000 jobs with a pause of 100 ms put there, after 3 with random delays, after 455,767 without anything); now 4.1 million, 7,969 and 6.0 million jobs without a hang.
    - In the game main posts again a step later, so ChrIns must be held up for most of a step at that very place: rare, but possible on a busy or hot device.
    - NOT proven to be the freeze of run uA1 (463): there main had used 0.75 ms and ChrIns nothing, which speaks against it. A new freeze file tells: main at 002A668C and "the step is done".
    - The animation batch (func_003CA678, SPU program 0009) was followed from end to end and run on the PC (9.0 million batches, 2.8 million of them with random delays): no fault found. A task whose thread cannot be started, a refused event or a damaged count do hang it. arm64 was only read, not run. In a freeze file the sleeper byte tells: 1 = the post never came, 0 = it came and the wake was lost.
    - Recorder and log: the count of sleepers in Havok's semaphores was read together with the SPU port (a false "LOST WAKE?" was possible); r20 to r31 of every thread, the words of the animation batch and of ChrInsMan are in the report; new lines when a SPURS task is not started, when an SPU event is refused, and when a task other than image 1 ends because its taskset was shut down.
    - Regions: in the patches of Asia, Japan, their 1.04 updates and Europe too (checked against each EBOOT and applied to fresh lifts; not built or played).
467. **Android: the pacing finds the system's edge at 60 fps too, checks it, and throws a wrong one away (DES_PACE_EDGE60=0 = as before, for all frame rates; 2026-12-24).** From the 60 fps runs on the AYN Thor (soak1 to soak3, build dc0a73d). Run on the AYN Thor; not on another device.
    - The reason: at 60 fps (2 refreshes a frame) the edge of 451 was never found, "edge 0.0 ms (not known yet)" in every line. The probe is shown a refresh later than planned, the next frame then lies one refresh behind it, both fall on the same refresh, the system drops the probe, and its time never comes back. The search began again for ever. Most frames were shown a refresh before their plan, and about 1.6 % came uneven.
    - The second reason: one of 59 runs at 30 fps (n3t3d) settled on a wrong edge, 4.0 instead of 7.2 to 8.8 ms, and 65 % of its frames were uneven to the end. The rule "12 early frames in a row" never fired, because early frames and frames on time came in turn.
    - Measured in the logs of 58 runs at 30 fps: with a right edge 0 of about 187,000 frames came before their plan. Of 460 probes asked past the edge 307 came two refreshes late, which the old search ignored. A frame a refresh late with time left happens with a right edge too, up to 15 of 200.
    - The search now: at least 4 refreshes between a probe and the next frame (3 when the edge is known to be low); two refreshes late counts as an answer; a dropped probe is noticed after three later answers; 4 frames between probes instead of 8; at most 40 probes in one loading screen; an edge above or below the range looked at first is found too. Three more probes, a quarter of a refresh above, below and above the result, before it is used.
    - The guard, in play, without probes, over the last 200 frames: more than 5 before their plan, or more than 25 a refresh late with time left, and the edge is thrown away, also the remembered one. The next value is half a refresh away. Early frames mean a higher edge for sure, so it goes on upwards when that was not enough.
      Late frames can also come from a busy system: then the lower value gives early frames, the old edge comes back and is safe from late frames for 3,600 frames.
      Not counted: a frame whose own GPU work was long, and frames planned before the refreshes moved (another rate, the panel started again). A probe on its way in such a moment is asked again.
    - Two independent reviews found those last three cases: the first form threw a right edge away after a few seconds of missed refreshes, after long GPU frames and after a jump of the refreshes, and play was then uneven until the next loading screen. At 60 fps there is none in 20 minutes with warps (longest stretch without a scene after the title: 7 frames).
    - Model with the recorded frames of the Thor, its edges of 7.2 to 8.8 ms and missed refreshes as in the logs (uneven frames in play, before / now):
      | | 30 fps | 60 fps |
      |---|---|---|
      | all recorded frames, mean | 1.66 / 1.46 % | 1.74 / 1.12 % |
      | the worst run of those | 43.1 / 2.4 % | 1.9 / 1.2 % |
      | edge unknown or more than 1.5 ms off, of 1,000 short runs | 18 / 5 | 1,000 / 9 |
      | more than 5 % uneven, of the same | 5 / 0 | 363 / 0 |
      | 12 % missed refreshes for 200 frames | 3.09 / 3.18 % | 2.98 / 1.31 % |
      | 20 % for 200 frames | 3.95 / 4.20 % | 3.17 / 1.54 % |
      | hand-over to the screen | 21.7 / 21.8 ms | 13.8 / 22.2 ms |
    - The price at 60 fps is that last line: about 8 ms, one refresh, because frames are now shown at their plan and not before it. For about 0.6 points fewer uneven frames. Decided with the runs on the device below: it stays on.
    - On the AYN Thor at 60 fps (tuned build of cc0ebaa, five minutes a run through four worlds; two runs each, in the order new, old, old, new):
      | | new | DES_PACE_EDGE60=0 |
      |---|---|---|
      | uneven frames, loading left in | 0.92, 1.00 % | 1.99, 1.70 % |
      | the same, only stretches of 5 s below 5 % | 0.66, 0.68 % | 0.96, 1.08 % |
      | hand-over to the screen, median | 20.0, 18.8 ms | 13.2, 12.7 ms |
      | edge | 8.8, 7.2 ms | never found |
      | thrown away | 0, 0 | - |
      Half the uneven frames for 6 to 7 ms. 30 fps, one run: edge 8.2 ms, 1.32 %, as before. No freeze report in five whole runs. The runs with a larger reserve and the second pair were cut off by the battery (29 %).
    - The logged frames of the 58 runs through the guard: n3t3d's 4.0 ms goes after 12 frames and becomes 8.2, no other run is touched.
    - With DES_PACE_EDGE60=0 the plan, the clock and the whole state are those of before: 12 million random frames, the same after every call.
    - The log line [pace] says at its end how many searches ended, were confirmed, thrown away, put back, and the probes. The buffer for DES_PACE_LOG=2 holds 5 s at 120 fps (it lost a quarter of the lines at 60).
    - test_vsync_pace.c: the search at 1 to 4 refreshes a frame over all edges, with late and lost answers; wrong, remembered and moving edges; jumps of the refreshes, missed refreshes and long GPU work in play; edges above the range; no times at all. With the header of before 73 of its checks fail.
    - Open: an edge that moves down by more than a refresh in play stays uneven until the next loading screen in some runs. On a 60 Hz panel the edge is often not found in a short loading screen, and the first 2 to 5 s of play have up to 20 ms more delay than before.
468. **Havok's step runs on one PPU thread again, everywhere: DES_PHYS_THREADS (383) is removed (2026-12-24).** With three threads Havok's data was damaged in some runs; the game then crashed or stood still. Never in a release.
    - Found on the PC in the tour for 460 to 462: 0.9 s after 3,858 pieces broke loose the game stood still for good, with SPU image 8 (Havok's collision program) asking for transfers from addresses that are floats (0x3F5333C9 and others). Places seen to hold floats: entries of the list of pairs of an SPU job, an entry of a contact agent, a pointer to a contact manager.
    - Stress run on the PC, test level at 120 fps, 11 times: warp, then 10, 50 and 150 objects broken two seconds apart:
      | | runs | crashed or stood still |
      |---|---|---|
      | 3 threads, DES_PHYS_DIRECT and DES_PHYS_MOPP on or off | 9 | 5 |
      | 1 thread, with them | 9 | 0 |
      | 1 thread, without them | 4 | 0 |
      | none of our switches | 4 | 0 |
      It failed with 460 and 462 on and off, so they are not the cause. One thread: 0 of 17.
    - NOT understood: which code writes the floats. Four memory pictures and the code of the job queue, the thread memory and the SPU side were read without finding the writer. Best clue, from a check in the allocator that stopped the game at the first bad free list: one block was in use as a 512-byte sector of a contact track and lay in a thread's list of free 256-byte blocks as well, so it had two owners. In a second picture the head of a list of 8-byte blocks was a float. Who frees or hands out the block twice is open. The game's makers never ran it with more than one PPU thread (its constructor sets 1), so a fault of the program itself is as possible as one of ours.
    - One thread is also the faster setting on the AYN Thor (464), so nothing is lost there. On the PC, explosions at 120 fps with 150 objects ran at about 95 to 98 fps with one and with three.
    - Android builds from 383 up to 464 had three threads.
    - A second fault found on the way, not corrected: when 213 objects break at once (5,372 pieces) the picture is lost. The program's own list of draw commands (1 MB, func_00CEF0A0) runs over without a check. Two lists of 2 MB would do; low priority, it takes more than any place of the game has.
469. **460 and 462 on the PC (2026-12-24): right, but not faster, so they stay off there.** Tour of the maps, picture sheet as before. DES_PHYS_MOPP=2: 675,301 queries, 0 differences, one left to the lifted code. Explosions at 120 fps, two rounds in mixed order: no clear difference between off, DIRECT and three threads.
470. **AYN Thor at 60 fps: where the last uneven frames come from, and DES_NICE / the names JOB1 and JOBS for DES_PIN (off by default; 2026-12-24).** Runs of build cc0ebaa, tuned, the route of 467 (five minutes, four worlds) and the breaks of 465 at 60 fps.
    - Normal play: 0.6 to 0.7 % of the frames come uneven, and the game had almost all of them ready in time. They are lost in the system's own step. In the panel's 120 Hz mode SurfaceFlinger wakes 2.2 ms before the refresh a frame is shown at (its own plan is one refresh later, the display is simply faster), and it needs nearly all of that. When another window changes in the same step it is too late, and the frame comes a refresh, 8.5 ms, later.
      The other window is mostly the overlay of AYN's own com.odin.gameassistant, drawn anew once a second, sometimes the status bar. 35 of 38 late frames had such a change within three refreshes, of the frames on time 8 %. Nothing the game can do about it; not tried: the overlay switched off.
    - The recorder (DES_PERF_REC) is not the cause: its ticks do not fall on the late frames.
    - DES_DISPLAY_HZ=60, two runs each against 120 Hz, mixed order:
      | | 120 Hz mode | 60 Hz mode |
      |---|---|---|
      | frames a second | 58.97 | 59.54 |
      | uneven steps | 0.64, 0.61 % | 0.28, 0.28 % |
      | which are, in each run | about 45 frames one refresh of 8.5 ms late (two uneven steps each) | about 42 frames one refresh of 16.8 ms late |
      | hand-over to the screen, median | 22.5, 21.2 ms | 32.0, 31.7 ms |
      As many hitches, twice as long, and 10 ms more delay. So 120 Hz stays. At 30 fps (one run) 0.24 against 0.34 %, 35.5 against 20.8 ms.
    - Breaks and the explosion of 26 barrels at 60 fps: 57 fps over 42 s, longest frame 71 ms, 36 of 584 frames of the explosion over 25 ms. On the longest way through the threads (every thread switch recorded by the kernel, thor/sixty/boomt.sh and wayb.py) 34 ms before an uneven frame hold 23.4 ms of work, 3.2 ms of waiting for a core, the rest asleep. In one of ten it is more than 8 ms.
      All of the game's threads have the same nice value, -4, only the sound's output has -16. HighGraphics, ChrInsMan and the SPU dispatcher are put off the fastest core by the SPU jobs' threads for 8 to 27 ms and stay in its queue, while other cores are idle.
    - DES_NICE="name=value;..." gives threads a nice value, with the names of DES_PIN; JOB1 is the SPU dispatcher, JOBS are the other SPU job threads. Both off unless set. The dispatcher is found as the first "spu job" thread and is sometimes another one: good enough for a test only.
    - Three runs each of the breaks and the explosion, mixed order (thor/sixty/nice_ab.sh; ms over 16.7 in all frames above 20 ms, and frames over 25 ms, of about 2,290):
      | | over, s | over 25 ms |
      |---|---|---|
      | as it was | 1.80, 1.80, 1.99 | 65, 71, 81 |
      | HighGraphics, ChrIns, ChrProxy, Havok, dispatcher, main and render at nice -10 | 2.33, 2.05, 1.95 | 75, 78, 68 |
      | SPU jobs and _synth2 not on the prime core | 1.53, 1.60, 1.56 | 54, 54, 58 |
      The threads wait as long as before for a core, but Havok is on the prime core for 46 % of its time and not 36, HighGraphics for 35 and not 25, ChrInsMan for 28 and not 23.
    - **DES_PRIME_FREE (on for Android; 0 = as before).** The SPU job threads and _synth2 keep themselves off the prime core from their start on; the dispatcher gets all cores when it enters its native chain (sys_ppu_thread.c, ps3_prime_helper, ps3_hot_thread). Only with exactly one core of the highest clock and six or more cores, so not on a Snapdragon 8 Elite with its two; not with DES_HOTCORES=1.
      Two more runs each of the explosions: on 1.40, 1.58 s over, off 1.66, 1.93. The screen: gaps of two refreshes too many or more 21 and 30, off 43 and 42; all uneven gaps together 2.9, 2.9 %, off 2.7, 3.3 %, so the small ones did not go away. The longest frame, the break of 200, is about 70 ms with both.
      Normal play (five minutes, four worlds): at 60 fps 0.64 % uneven, off 0.68 and 0.66; at 30 fps 0.22 %, off 0.42 (one run each). Not run on the Pixel 10 Pro XL, which has one prime core too.
    - Every run on the device up to here carried the test scripts' own temperature watch, about 0.23 of a core in short bursts. The same for both sides of every comparison.
471. **Android at 60 fps: the panel could fall back to 60 Hz in the middle of a run (2026-12-24).** The activity asks for the display mode of 120 Hz, the picture's surface said "60 fps, fixed" (DES_ANDROID_FRAME_RATE). Mostly Android follows the mode; in 1 of the last runs (p60Y2) it went to 60 Hz after about 50 s and stayed: hiccups of 16.8 ms and not 8.5, the picture 10 ms later. Never at 30 fps, which says 120 already.
    - The activity now puts the rate of the mode it chose into DES_PANEL_HZ, and a frame rate that fits it a whole number of times says that rate (rsx_vulkan_backend.c, vk_android_frame_rate). A panel without such a mode keeps the frame rate's own hint.
472. **Android: three look-ups of the drawing thread (2026-12-25).** From a processor recording on the AYN Thor at 60 fps (walk, break of 200, 26 barrels; thor/sixty/prof.sh).
    - A colour surface keeps a list of its own views; vk_eng_surface_view went through all 2,048 objects of the table, 7 % of the drawing thread in explosions.
    - Prefetches in the three hashes that read guest memory with long strides (vertex data, sampled vertex data, textures).
    - Measured with 474's runs: main and drawing thread together 4 % less work in the explosion, no difference in a walk.
473. **What two reviews of everything since next-batch found (2026-12-25).** 13 findings, one was wrong, none is in the game's own logic. Corrected:
    - Android, game built in Termux: after an update of the app the old library went on without a word. termux_build.sh now puts android/library_version beside it; the app compares it with its own number and shows a "Game build" row
      (Build again = the build command and Termux). It still plays. No file counts as old: the releases up to now wrote none. The recorder's button says so when the library has no recorder. Compiled, not seen on a screen yet (the shell app was not installed).
    - termux_build.sh lacked the build option of 443 (one form of the SPU floats) and named setup.py's own command in its messages.
    - Windows: a list of 4,096 saved pipelines was full for good, new ones were never learned. It goes on for up to 8,192 more in a run; the next start keeps the newest 4,096 of the file (test_pso_list passes).
    - Translations: Arabic stayed as first built when the translation's folder changed with an update; it now holds the folder's hash and is built again. Repair takes the sizes of the files as they are without the translation.
    - A random run made before update 1.04 was installed is made again after it. Key pictures a player changed stay: tools/kbm_icons.py keeps them as <name>.png.old.
    - tools/tests/test_translations.py had two classes of the same name, so the first one's tests never ran. They run now and pass.
    - Kept on purpose: "English" on a European or Asian disc now means English (341). Who never chose a language and played in the PC's own gets English after the update: goes into the release notes.
474. **Android: 53 more PPU units at -O2 (DS_PPU_ANDROID_O2, on; 2026-12-25).** The game's threads spent 70 to 90 % of their time in lifted code built at -O1 (main 77, ChrInsMan 81, ChrProxy 86 to 90, Havok 70 to 77 %). The list of -O2 units came from a PC profile.
    - Now every unit with 0.1 % or more of the samples of the three scenes. Older tries said "no effect" (221, 223): then something else held the frame up.
    - AYN Thor, 60 fps, two runs each in the order 470, new profile, -O2, -O2, new profile, 470 (thor/sixty/cyc_ab.sh, processor counters per thread, no sampling). Time over the frame in all, breaks of 28 and 200, barrels:
      | | 28 | 200 | barrels | in all, with the teleport between |
      |---|---|---|---|---|
      | build of 470 | 343, 253 ms | 399, 429 | 501, 528 | 1340, 1357 |
      | 472 and a new profile | 304, 283 | 444, 401 | 478, 446 | 1397, 1282 |
      | the same and -O2 | 205, 160 | 376, 363 | 408, 409 | 1111, 1087 |
      The Havok thread's own work in the explosion: 475, 463 / 444, 475 / 426, 423 million cycles a second. The longest frame (60 ms, the break of 200) stays.
    - A walk costs the same with all three. The new profile alone gave nothing that can be told from the scatter.
    - A unit takes the same time and memory to compile at both levels (105: 29 and 31 s, 834 and 714 MB), so the build on a phone does not get harder.
    - The list goes by the US disc's unit numbers. Other discs split elsewhere: they get the same number of units, but not always the busy ones. That only costs speed.
    - All five other discs (Europe, Asia and Japan 1.00 and 1.04) patch without offsets, compile and link on Windows with the code of 4e9314c / b433e95 (2026-12-25; not started).

475. **SPU runtime: the shortest way for what lifted SPU code calls most (all platforms; 2026-12-25).** The code around the lifted jobs took a sixth of the job threads.
    - The running context holds the addresses of two thread-local variables (SPU_CTX_TLS=0 off): on Android each access was a call of the TLS resolver, 2.4 % of the job threads.
    - A plain GET or PUT of 16 to 16,384 bytes runs without a stack frame (SPU_DMA_FAST=0 off): all tests first, copies, barriers, line tests, notify and hook in the old order. 122 instructions for a GET of 16 bytes, 286 before.
    - spu_drain_call answers "came back where it should" before it builds its frame of 416 bytes. spu_lifted_lookup keeps its answers once a process (SPU_LOOKUP_TABLE=0 off), before each job began with an empty table.
    - A job start writes each byte of the local store once (SPU_JOB_CLEAR=0 off).
    - New special cases of a transfer have to go into mfc_submit, mfc_submit_lean and spu_wrch_mfc_dma; of a branch into both forms of spu_indirect_branch.
476. **Draw engine: less work a draw (Linux, Android; 2026-12-25).** RSX_ENGINE_FAST is a sum of bits, all on; 0 = as before.
    - 1 only the texture units that are on; 2 both programs looked at once; 4 the pipeline key of equal inputs looked up; 8 a fragment program that differs in its constants only takes over the analysis; 16 index batches in a row hashed as one run;
      32 only the vertex constants the program names; 64 the same for programs that index them (every row the game ever wrote).
    - VK_STATE_MEMO=0: equal state inside an open pass is set again. VK_CMD_POOL_RESET=1 (off, not measured): a pool a slot, reset whole.
    - Wrong bones: try RSX_ENGINE_FAST=63 first. A row never written read as 0 before and can hold ring data now, only for an index past every row.
477. **Android: Havok's own cache hints are back, one step earlier (DES_PHYS_AHEAD, 1 on Android, 0 elsewhere; 2026-12-25).** The lifter drops every dcbt; 57 of the program's 78 are in Havok, which walks lists of pointers to pairs, blocks and bodies.
    - ds_phys_hint at the program's places, ds_phys_ahead_pair (the pairs after next, with their blocks) and ds_phys_ahead_bodies. Prefetches only: nothing is calculated or written. 2 = only the program's own hints. US disc only (lifted-code.patch).
    - tools/lift_opt.py knows the three names; without that the functions lose __restrict and get slower.
    - **475 to 477 on the AYN Thor, 60 fps, two runs each (thor/sixty/ab477.sh).** Million cycles a second in user code; "off" = the same program with the switches at 0:
      | | before | off | 475 + 476 | and 477 |
      |---|---|---|---|---|
      | job threads, walk | 2138, 2136 | 2158, 2154 | 1957, 1974 | 1961, 1967 |
      | job threads, explosion | 2113, 2027 | 2120, 2079 | 1905, 1979 | 1914, 1908 |
      | main + drawing thread, walk | 2063, 2071 | 1987, 1974 | 1771, 1746 | 1792, 1742 |
      | main + drawing thread, explosion | 1478, 1444 | 1427, 1429 | 1320, 1335 | 1324, 1316 |
      | Havok thread, explosion | 443, 441 | 436, 449 | 433, 432 | 395, 396 |
      | all threads, walk | 6550, 6773 | 6522, 6506 | 6072, 6056 | 6167, 6066 |
      | time over the frame, four parts | 1118, 1132 ms | 1346, 1191 | 1087, 1123 | 1022, 869 |
    - Pictures of the four places before and after look the same (smoke and torches aside).
478. **Fewer wakes and sleeps for nothing (Android; 2026-12-25).** System time was 14 to 19 % on top of the program's own work.
    - SPU_SIGNAL_ONE: all SPU tasks in WAIT_SIGNAL slept on one condition. Each of the 187 signals a second to the sound task woke 5 to 10 idle tasks two or three times. Now each sleeper has its own futex word. Log line "a signal without a wake" = a writer that does not notify; never seen.
    - SPURS_WAKE_ONE: five policy module workers and the coordinator woke at every commit to the SPURS line, and this game registers no workload. The coordinator looks once a second while there is none.
    - SPURS_POP_WFE: HighGraphics waited for its SPU tasks with sched_yield and the global line lock in a loop. Now one yield, then WFE on the queue's line, 100 us at most.
    - Each = 0 for the old way. "sleeping 1s in WAIT_SIGNAL" (16 lines at most) is harmless.
    - Left: SDL's OpenSL ES driver stops and starts the sound track again and again, about 1 % of all cycles.
479. **Sound mixer (SPU image 10, synth2): a third less work (2026-12-25).** port/spu/spu_0010_*/spu_recomp.c, made by the scripts in nb_results/speed-1225b/synth2/tools.
    - arm64: the resampler does up to four samples at a time (SYNTH2_RESAMPLE=2 = the old loop), the mixer four passes (SYNTH2_MIX=1), the ADPCM decoder has its registers in locals (SYNTH2_DECODE=0 off). All platforms: fills of one word a pass are one block fill (SYNTH2_FILL=0 off).
    - Checks in the game: SYNTH2_RESAMPLE_CHECK, SYNTH2_MIX_CHECK, SYNTH2_DECODE_CHECK = 1. On the Thor (Stonefang with breaks and explosion): 24.5 million resampler passes, 6.2 million mixer passes, 81,920 blocks, 0 mismatches. On the PC 19.5 million passes, 0.
    - **All discs:** SPU image 10 of Europe, Asia 1.04 and Japan 1.04 is byte for byte the US one: the whole part, with fix 221's arm64 code they lacked. Asia and Japan 1.00: other registers in the resampler, so all but that (that too since fix 486); the code is 0x20 higher.
      The offline tests ran on the Asia and the US/EU file (arm64 in an emulator, x86-64), 0 mismatches. Not played on a device with those discs.
480. **Tried, not taken: a cache for indirect calls, a table for the thread pointer, a NEON loop over the coherency slots (2026-12-25).** Same profile, two runs each on the Thor at 60 fps (thor/sixty/ab480.sh). HighGraphic, million cycles a second, without and with:
    walk 958, 961 and 902, 953; break of 200 761, 759 and 768, 749; explosion 704, 733 and 716, 692. Uneven frames 1.66, 1.44 % and 1.67, 1.46 %. Fewer instructions, the same time: no more than two runs of one build differ.
    Code and tests are in nb_results/speed-1225b/game-threads.
481. **arm64: shorter forms of the SPU helpers (DES_SPU_LEAN=0 at build time = the long ones; 2026-12-25).** Float operations are the native one, plus 0 and one range test; rotqby and the cbd/chd/cwd/cdd masks come from tables; float compares are vector code; the local store is addressed without reading its pointer again (Android).
    - 3,000 random runs of images 1, 9 and 10 and 1.5 million float vectors: the same results as the long forms and as plain C. No lifted code can run on a raw SPU in such a build; spu_raw.c refuses with a message (the game never makes one).
    - **478 to 481 on the AYN Thor, 60 fps, two runs each (thor/sixty/ab481.sh), million cycles a second:**
      (these runs still held 480; the runs without it, i0a and i0b, are the same: walk 1799, 1807 job threads, 270, 281 mixer, 664, 662 system)
      | | before (477) | with them, SPURS_POP_WFE=0 | all |
      |---|---|---|---|
      | job threads, walk | 2013, 1944 | 1782, 1791 | 1784, 1699 |
      | job threads, break of 200 | 2258, 2226 | 2052, 2065 | 1994, 2013 |
      | sound mixer, walk | 431, 448 | 263, 273 | 268, 273 |
      | sound mixer, explosion | 838, 839 | 567, 578 | 572, 579 |
      | system time, walk | 907, 877 | 720, 732 | 669, 672 |
      | system time, break of 200 | 1174, 1163 | 891, 888 | 704, 718 |
      | all threads, explosion | 5840, 5724 | 5310, 5245 | 5321, 5296 |
      | uneven frames on the screen | 1.89, 1.80 % | 1.84, 1.54 | 1.68, 1.74 |
      Before 475: 2.04 and 2.06 % uneven.
    - **Never run on a Mac:** the short forms of 481 (all but the local store part) and RSX_ENGINE_FAST of 476 are on there too, by default. Off: CMake DS_SPU_LEAN=OFF, RSX_ENGINE_FAST=0.
    - Review of 475 to 481 as one change (2026-12-25; interactions, macOS and Linux by reading and syntax checks, the other discs): no defect. The gain ramp 2C20 (Asia 2C40), which no test covered: 40,000 cases x86-64 and 4,000 arm64 in an emulator, 0 mismatches.
    - **Normal play, the route through several worlds with the build of 475 to 481 without 480 (thor/sixty/route481.sh, 2026-12-25):** uneven frames at 30 fps 0.40, 0.20 % (before, 470: 0.22), at 60 fps 0.86, 0.66 % (before 0.64).
      No better on the screen and no worse: what is left there is lost in Android's display step (470). The gain is less load and shorter frames in explosions. No freeze, no fault line in the logs.
    - A longer check of the same build on the Thor at 60 fps, about 37 minutes: no freeze.
482. **Windows: a player gets the speed work of 372 to 397 without setting anything (USA disc; DES_SPEED=0 = the ten switches off; 2026-12-25).** Until now the native parts were on only on Android, and the build options only where a test set them, so a normal
    install on a PC had almost nothing of it.
    - **Native Linux (x86-64) too since 2026-12-27:** the ten switches are on there after a tour of all worlds on a Steam Deck and the user's own play test. The Windows program under Wine or Proton stays without, macOS too.
    - `project/ds_pc_defaults.cpp` sets, before main(): DES_BREAK_NATIVE, DES_DRAW_NATIVE, DES_PHYS_NATIVE, DES_FX_SPU, DES_FX_NATIVE, DES_LOCK_TICKET, DES_JOBS_WAKE, DES_DISPQ_FAST, GCM_DRAIN_TICKS, DES_LATE_FRAME. A variable that is set stays
      as it is, so NAME=0 turns one part back. DES_DISPQ_BATCH was on already (PLAY.bat). DES_BREAK_SPREAD is not among them: it gave little and changes when pieces start to move (389).
    - Only the USA disc until fix 486, all discs since. CMakeLists.txt looks for one of the hooks in ppu_recomp_060.cpp and sets DS_SPEED_HOOKS (then DS_US_HOOKS); without it nothing is set. Under Wine and Proton nothing is set either (never played there), DES_SPEED=1 turns it on.
    - setup/build.py on a Windows host: DES_SPU_RZ=1, DES_SPU_REGIONS=1 with DES_SPU_REGIONS_BLOCKS=40 (these three with AVX2 only), DES_PPU_HAVOK_O2, DES_PPU_BREAK_O2, DES_PPU_DRAW_O2, and the passes drain,mem,so,cs,cr,vscr,vsse,nan. NAME=0 turns one off
      (DES_LIFT_OPT_PASSES names the passes). An update compiles the whole game again, once.
    - The other discs get the build options. Their SPU images 6 to 8 are byte for byte the USA ones (Asia and Japan, 1.00 and 1.04; for 1.04 of Asia all twelve), and spu_regions.py finds the same loops. Europe's were not looked at.
      Asia and Japan, 1.00 and 1.04, lifted afresh, patched and put through the new passes: all 130 units of each pass the compiler's check (syntax and types only, no program made, nothing run).
    - A run of 12 minutes with the same options (Y3, 60 fps, Boletaria, Shrine of Storms, Latria, Stonefang, twice, with 28, 200 and 26 breaking objects; the native parts off): exit code 0, memory flat at 1,655 MB, 716 sound lines without a late or dropped block,
      59.8 to 60.0 fps in every minute after the first, one to six frames over 25 ms a minute (a build ran beside it).
    - DES_SPEED=0 does not undo the build options. For the old build: DES_SPU_RZ=0, DES_SPU_REGIONS=0, DES_PPU_HAVOK_O2=0, DES_PPU_BREAK_O2=0, DES_PPU_DRAW_O2=0, DES_LIFT_OPT_PASSES=drain,mem,so,cs,cr. The log says `[speed] 10 of the 10 quicker parts are on`, counted as the readers see them, or that they are off.
    - A CPU with AVX2 but without FMA3 (hardly any) now meets the DS_REQUIRE_FMA message in a normal build; its advice was wrong for that and names DS_AVX2=0 now. The normal build could not run there before either.
    - Review of the change (three readers, one check of what they found, 2026-12-25): these two points and a blank behind DES_SPEED=0 that made it count as on; nothing in the switches themselves, nor in the frame timing of 384 at any rate (read, not run).
    - The unit test of the lock (375) failed now and then on a busy PC. Two reasons, both in the test: it gave a thread 6 ms to take its number, and its crowded part counted rounds, not time. Now it waits for the number, and the crowded part ends after 8 s.
    - **In the game with the ten parts really on (after 483 and 484; build Z3; test level: 10, 50 and 150 objects, the barrel rows, then Stonefang's own explosion; break-all/time/day.sh, 74 s each).** Frames a second, 5 s at a time:
      | | most of the run | lowest 5 s |
      |---|---|---|
      | 4 logical processors, 60 fps | 60 | 35 |
      | 4, three rounds (222 s) | 57 to 60 | 34 |
      | 8, 60 fps | 60 | 52 |
      | 16, 60 fps | 60 | 56 |
      | 16, 30 fps | 30 | 29.6 |
      | 16, 120 fps | 120 | 109 |
      | 16, unlimited (240 Hz) | 240 | 193 |
      At 50 fps (a 100 Hz screen's values, 16 logical processors): 50, lowest 47.
      No call through a null pointer and no lock report in any of them. This PC held to fewer processors (DES_AFFINITY), not an older one.
    - The run of 12 minutes again with the ten parts on (Z3): exit code 0, memory flat at 1,600 MB, 719 sound lines without a late or dropped block, no 5 s below 58.6 fps after the start, no hitch over 60 ms, the pictures as in the run with them off.
    - **One freeze** in some 30 short runs on 4 logical processors, run t60F_1, with the ten switches off (483): Havok's post-collide job got a header that was not one (func_011E7EC0 from 0x011E3AB4). Found and fixed: 485.
483. **Windows: a setting that was asked for before it was set stayed "not set" for the whole program (2026-12-25).** boot_main.cpp keeps every answer of getenv, also "not set", and nothing told it about a later _putenv_s.
    - Found in the first runs of 482: ds_pc_defaults.cpp asks each name before it sets it, so all ten switches stayed off, while the environment itself had them. The runs of that build (bin_pn_Z1: z60_1, z60F_1, z60FF_1, t60F_1) measured only its build options.
    - The co-op join code did the same: PSNR_SERVER is read (the code words), replaced by the host's address and read again, and the second reading gave the words. The mod menu's set_env too. Neither has been released in this form (join codes came after v2026.12.17).
    - Now _putenv_s goes through boot_main.cpp as well: it sets the C library's copy (other DLLs read that one) and the process's, and renews the kept answer. Linux, Android and macOS have no such cache.
    - Test: tools/tests/test_env_cache.py cuts the cache out of boot_main.cpp; without the new line it fails.
484. **Windows: the lock in turn (375) steps aside when the turns take too long (DES_LOCK_REST, 1 on Windows, 0 elsewhere; 2026-12-25).** On 4 logical processors the game fell from 60 to 6 to 9 fps for 40 s at a time after a big break.
    - The cause: with more running threads than processors the number that is served can belong to a thread that has no processor. All others wait for that one, up to 44 ms a turn, where the game's own way lets anybody take the free lock. Shown by leaving one part out:
      all ten on 7.4 fps, without DES_LOCK_TICKET 60 (lowest 32), without DES_JOBS_WAKE 7.3. 8 and 16 logical processors never fell like that.
    - Now waits of 0.5 ms and more add up, 2 % of the time that passes is taken off again, and at 10 ms the calls go the game's own way for 10 s. Each next time twice as long, 320 s at most; a good minute starts it at 10 s again. Both ways work on the same lock at the same time.
    - The log says `[lock] the turns take too long (N us): the game's own way for N s (n)`. In the runs of 482: twice in 74 s and five times in 222 s on 4 logical processors, never on 8 and 16.
    - DES_LOCK_REST=0 = always in turn. Android, Linux and macOS are as before: the phones' runs were made without it.
    - Tests: tools/tests/test_lock_native.py, "turns that take too long".
485. **Havok's list of finished islands could run over: a freeze or a crash when much breaks at once (DES_JOBS_ROOM, on; 0 = as before; USA disc; 2026-12-25).** A fault of the game's own code, so in every version of this port up to now, on every system.
    - Havok's job queue has five rings of 128-byte entries. Ring 0 takes one job of type 0xE for every island whose collide tasks are done; only the PPU thread (guest thread 11) empties it. func_010CF180 makes rings 0, 1, 3 and 4 long enough at the start of a step, 128 places at least.
      When a broadphase job splits islands off in the middle of a step, func_0121D0A0 (loc_0121D378) makes only rings 3 and 4 longer.
    - The PPU looks whether there is room before it adds an entry. The SPU does not (image 7, local store 0x11360 and 0x113B8; images 6 and 8 have the same code). With more than 128 islands and thread 11 kept from running, the SPU's next entry goes over the oldest one:
      that island's results are never fetched, and the newest job is taken twice, the second time with its header and its result blocks long given back. After that garbage: calls through a null pointer, 9 fps, or a stand-still.
    - Found with a trap in the takers of the queue on 4 logical processors, the third run of the hunt (ha_2): job 0x000E00B1 with the same header twice, 463 us apart. It came in about one of 20 to 25 short runs, also with the parts of 482 off.
    - Shown with a second trap, which measures how full the rings are and holds thread 11 for 20 ms once when many jobs wait (16 logical processors, the test level, 74 s):

      | | jobs waiting / places in ring 0 | what happened |
      |---|---|---|
      | without the fix (q1_off) | 141 / 128 | 13 times over, one header used after it was given back, 400 null calls, 9.8 fps at the end |
      | with it (q2_on) | 142 / 1,024 | none, 60 fps, lowest 5 s 54.8 |

      Without the fix it did not run over in two further runs on 4 logical processors: it takes a delay in the right step.
    - Now ds_jobs_room (project/ds_lock_native.cpp) is called at loc_0121D378 and asks the game's own function for places for all islands and a quarter more, when ring 0 has fewer. Registers are as before afterwards. The log says `[jobs] N islands in one step: the queue of finished collide work is made longer, A to B (n)`.
      150 objects breaking at once make about 200 to 400 islands, 50 make about 90.
    - Twenty runs of 74 s with the fix on 4 logical processors, where the freeze had come in about one of 20 to 25: no overrun, no wrong header, no null call, no freeze. In 6 of the 20 more than 128 jobs waited at once (up to 201), more than the ring's 128 places at the start. Lowest 5 s of the big break 27 to 34 fps, as without the fix (28.4 and 28.8).
    - AYN Thor, build 485, 60 fps mode (59 on its 118 Hz screen), breaks of 28, 60 and 200 objects and an explosion: the ring was made longer once and twice (128 and 241 islands), lowest 5 s after the start 55.8 and 54.7, with DES_JOBS_ROOM=0 56.4. No null call and no freeze in any of the three.
    - It may also be what damaged the data with three Havok threads (468) and what stopped the AYN Thor once (463, 464). That is a guess.
    - The European, Asian and Japanese discs have the fault too; their patches got the fix with 486.
    - Test: tools/tests/test_lock_native.py, test_room: a ring filled the SPU's way loses a job without the call and none with it.
486. **All discs: the speed work of 366 to 481 and the freeze fix 485 on Europe, Asia and Japan as well (2026-12-26).** Until now the hooks were in the USA patch only. Now all five other patches have them: Europe, Asia and Japan with update 1.04, and the discs' own 1.00 programs of Asia and Japan. "US disc only" in the entries from 366 to 481 is history.
    - **Addresses:** the native parts took the USA program's addresses as numbers. They are in project/ds_disc.h now, one row a program; the lifted code's ppu_recomp.h says whose it is (DS_DISC, put in by the patch; without it: USA). All are constants: the USA program's machine code of the native parts is the same as before (compared). Only ds_freeze.cpp finds the disc while it runs.
      Not in the table, because only the 1.00 programs have them elsewhere: a few places behind a module's constants (kClone, kObjects, kChars, BONES_K, box and sine tables, FX_NUMBERS), beside the code that reads them.
    - **tools/carry_patch.py** carries new hooks from the USA patch to another disc's: only into a function whose text is the USA one line for line but for addresses. What does not fit is listed with NO. Europe and both 1.04 programs: 44 of 44 functions and files. The 1.00 programs: 29; the other 15 are other code there and were done by hand.
      It also refuses offsets from r2 as hooks write them (`gpr[2] - 0x788C`, the fault of 212), addresses in other notations, a function that has a twin when nothing tells the two apart, and a hook whose declaration stands in another unit. The last one happened: ds_phys_quiet on 1.00, where unit 094 begins earlier; found by the compiler. How to use it: patches/asia/README.md.
    - **tools/disc_check.py** compares every address of ds_disc.h with the programs: 138 checks each for Europe and 1.04, 117 for 1.00, all right. Planted wrong addresses are found.
    - **By hand on 1.00** (Asia and Japan have the same code there, at other addresses): clone set-up, bone palette, pose bones, shader constants, box, sine and cosine, HighGraphics' two billboard functions with their twelve curves, sounds of the test level, SPU images 1 (dispatcher: 112, 150, 381, 397) and 2 to 5 (particles, 377), and the synth2 resampler of image 10 (143, 152, 221, 479), which these discs never had.
      The particle move of 1.00 rounds four steps differently (push, place, speed, brake: it multiplies first, then adds); ds_fx_spu.cpp has both ways. Each part was first run against the disc's own lifted function on random and on edge cases, bit for bit.
    - **The resampler on Windows, 1.00 only:** with the short SPU float forms the loop of fix 143 alone is slower than the lifted code (made-up sound, a step of 0.92: 47.7 against 34.1 ns a sample), the native loop of 152 is quicker (21.5) below a step of 1.25 and slower above. So there the native loop runs below 1.25 and the lifted code above. The other discs still have fix 143's loop alone on Windows. **Open:** the same change for them.
    - Also carried: the start block of area 7 (320, missing on Asia and Japan), DES_SKIP_NOTICE (340, was USA only).
    - Units at -O2: the lists go by USA unit numbers. Europe and 1.04 fit. On 1.00 3 to 4 % of that code stands in other units; CMakeLists.txt adds those for DS_DISC 2 and 3. The gain was not measured.
    - PLAY.bat and setup/runstate.py now look at all seven patches when they ask whether a build is old; before, a change to an Asian or Japanese patch alone went unnoticed. android/setup.sh brings the patches up to date before it builds, as the PC and Mac builds do; before, ANDROID.bat after an update built new code against the old lifted code. Tried with a copy of the step alone, not with a real update.
    - Still absent on 1.00: co-op, menu pointing. Update 1.04 has both.
    - **Tests:** twelve test files of tools/tests run on the code of all six programs (DS_RECOMP_DIR): 72 of 72 pass, none skipped. They now also fail when one hook is missing, when a native form never does the work, and when a return address stands behind no call of its function (whether it is the right call: tools/disc_check.py).
    - **In the game (Windows, 60 fps, a saved character, Stonefang, 50 objects and an explosion, 165 s each):** one run with the comparisons on, one as a player has it. Europe, Asia 1.00 and 1.04, Japan 1.00 and 1.04: every process ended normally, 16 to 17 million compared calls a disc in 15 native parts, 0 differences.
      The resampler: 26 million passes a disc, 0 mismatches. Europe and Japan 1.00 had one more run with DES_DISPQ_FAST=2 (65,158 and 64,004 runs with some 720,000 commands each) and the mixer's check (6.7 million passes): 0 differences. The decoder's check printed nothing: no mismatch, but no count either.
      DES_SKIP_NOTICE: Europe, Japan 1.00 and Japan 1.04 came to the title without a button press; Asia only compiled.
      The game picture was looked at in all of them. The job ring of 485 was made longer twice in every run (196 to 241 islands at most).
    - **AYN Thor, boss loops of ten minutes (Phalanx, Tower Knight, with deaths and reloads, god mode off, 60 fps mode = 59 on its 118 Hz screen; 2026-12-26):** the untuned build, as players make it, holds what the tuned one (profile-guided, 485) does.

      | build | mean fps | worst 5 % of the 5 s parts | lowest 5 s | frames on time |
      |---|---|---|---|---|
      | released 2026.12.17 (two runs, 12-25) | 51.0 and 50.5 | 46.4 and 45.4 | 44.0 | not recorded |
      | this code, untuned | 58.6 | 56.3 | 55.4 | 99.12 % |
      | 485, tuned | 58.5 | 55.4 | 55.2 | 99.12 % |

      Untuned at 30 fps, five minutes: 29.4 of 29.5, lowest 28.5. No crash, null call or freeze. Large breaks and explosions were not measured with the untuned build.
    - **Not done:** frame rates of the other discs against the old code; arm64, Linux and macOS programs of the other discs (their files were compiled for arm64, nothing was linked or started); a real playthrough on any of them.
487. **The Linux AppImage's package check refused one of our own test files (2026-12-27).** `check_payload` in `linux/appimage/build-appimage.sh` stops at any file called `ppu_recomp*`: that is what recompiled game code is called. `tools/tests/lock_shim/ppu_recomp.h` (fix 375) is a small stand-in for one test, and the package takes all of `tools/`. The package now leaves that folder out; the check itself is as strict as before. Found by the check GitHub runs on every pushed branch: without this the next release would have had no Linux AppImage. `tools/tests/test_appimage_kit.py` now looks for such names, so the unit tests find it too.
488. **A disc image that is cut off is refused before the extraction (2026-12-27).** A player's Termux setup unpacked all 12,511 files and then said "11378 of the disc's 12511 files are missing or have the wrong size", with the advice to run it again. The image was cut off: on the US disc exactly that count (and the 16 bytes) comes out when the image ends at about 1.59 GB of 8.76. `iso_extract.py` read past the end without an error and wrote empty files. `complete_files()` now compares the size of the image (or of the .iso inside a .zip) with the end of the last file the setup needs, in `title_id()` and `probe()`, which every way in calls first: SETUP and the launcher, Linux, macOS, Termux and repair. The message gives both sizes and says to copy the image again. A cut .zip gets its own message. The system update (PS3_UPDATE) may be missing, as it is never extracted. An image from which only padding is missing still works. Tests: `setup/tests/test_disc_image.py`.
489. **A review of the Linux setup, updates and texts (2026-12-27).** Read by six readers, checked by three more: 49 faults, all but one (not known) in v2026.12.17 as well. Lists and proofs are not in the repository. The ones that stopped players:
    - **AppImage, second start.** It is mounted at another /tmp/.mount_* path at every start, and CMake keeps the full paths of ninja, clang-cl and Python. From the second start on, and after every update, the build stopped at "configuring". Now the tools are copied once per version to deps/kit/<id> (setup/kit_copy.py; usr/lib/kit-id is made by build-appimage.sh), and setup/build.py configures afresh when the ninja or compiler folder in CMakeCache.txt is gone. That also repairs folders of v2026.12.17, with one full build. AppRun copied every file of the kit at each start, which made ninja compile project/ again: now only files that differ.
    - **Linux and macOS ZIP: no script could be run.** The ZIPs are packed by Python on Windows, which marks entries as FAT, and unpackers then ignore the Unix mode. create_system = 3, and a mode for the ordinary files too; the workflow checks the scripts.
    - **Native build without FFmpeg headers, and on Fedora** (they are in /usr/include/ffmpeg there): CMake stopped. build.sh looks for the folder and passes it, or builds without movies as it always said.
    - **Update of a Linux ZIP copy took the Windows ZIP**, so linux/ stayed old while VERSION said the new one. setup/update.py takes the system's own ZIP and keeps the scripts executable. The OLD updater does the next update, so the Windows ZIP has linux/ and mac/setup_steps.py too, and build.sh sets the right to run again.
    - Also: compile jobs by memory (1.5 GB each) in build.sh; a moved game folder; sources that changed but carry an old date (their sha256 in the build folder's .sources); curl, wget or Python for the portable Python; a full disk or damaged zip during the extraction said in words; relative paths to the image and key; an edited input.toml stays (.new beside it); play.sh says when an update is not built yet (built/ in the build folder, as PLAY.bat); LD_RES_SCALE_SHADOW on native Linux.
    - The installer and launcher windows came from the Steam Deck (495).
    - Open: keyboard and Xbox button icons, F7 / F9 and texture packs in the native build; accented letters in DES_NAME; a sound device lost while playing (untested).
    - Tested: setup/tests/test_kit_copy.py, the release packing with this tree, and in the Linux workflow a second start with the AppImage's own tools (linux/appimage/test_second_start.sh). NOT tested: a whole setup and update with a real AppImage, Fedora, Debian, a real update of a ZIP copy.

490. **The launcher window for Linux gets to the player: ZIP, git clone and update (2026-12-27; for the first release that has it).** GitHub builds mac/launcher as an AppImage on ubuntu-22.04 with its own WebKitGTK (.github/workflows/launcher-linux.yml: cargo test, vitest, no game files, glibc 2.35 at most, a start in a virtual screen).
    - release.yml calls that workflow and puts the file into the Linux ZIP as DemonsSoulsLauncher.AppImage (executable) and on the release as DemonsSoulsLauncher-Linux.AppImage. Without it the packing stops.
    - setup/update.py: update_launcher() takes it on x86-64 Linux when there is a native build (port/build_linux; the Proton kit has no use for it). linux/native/build.sh runs `update.py --launcher` after a good build: a folder without the file gets the newest release's, with --newest after an update (port/.update_pending). It never stops a build; DES_KEEP_LAUNCHER=1 = never. No such file in the release (v2026.12.17 and older): one line of text.
    - linux/native/launcher.py starts it when it is there and keeps its own window as the fallback. To ship a release WITHOUT the window: revert this one commit.
    - Tested: setup/tests/test_launcher_window.py (7, on Windows and in the Linux workflow), the release packing with stand-ins. NOT tested: a real release with it.

491. **Android: pink where textures belong on a graphics chip without DXT, such as Mali (2026-12-27).** A player's picture from a Poco X7 Pro (Mali): text, icons and clothes in solid pink, the frame rate fine.
    - Cause: the PS3's textures are DXT1/3/5 (BC1 to BC3). Adreno samples them, so does the Pixel 10's PowerVR (it reports the three formats one by one). Mali does not, and vk_eng_texture_create then returned nothing: every such texture was the 1x1 pink stand-in. In v2026.12.17 too.
    - Now such a texture is RGBA8 and each upload is unpacked on the CPU (rsx_bc_decode.h, in vk_eng_texture_upload). The crossbar is the view's, on the same four channels. Nothing changes where the chip has the formats. Log: `DXT textures unpacked on the CPU`.
    - Memory: 4 to 8 times the DXT size, and the engine kept up to 1024 textures, those of areas long left too. New hook texture_mem_over: over PS3_VK_BC_MB (768) MB the engine lets go, before it makes a new texture, what no frame used for 120 frames, the longest unused first.
    - PS3_VK_BC=0 takes this path on a chip that has DXT, to test it.
    - Tested: libs/video/tests/test_bc_decode.c (now in mac/tests), 1024x1024 random blocks of each kind against Pillow's decoder (at most 1 of 255 apart, rounding), test_rsx_draw_engine.c with the limit (241 checks). NOT tested: on a Mali phone.
    - AYN Thor with PS3_VK_BC=0 (1-1, 4-1, 3-1, back to 1-1 at 30 fps, one run each): the pictures match the normal ones. Graphics memory at the end 1120 MB normal, 1699 MB unpacked, 1385 MB with PS3_VK_BC_MB=100. One stall of 120 to 300 ms when a world appears (normal 60 to 74 ms); standing 29.5 fps in all three.
    - The same player had no sound in the game and parts of the map that came seconds late. Not explained: no log. The release has neither the audio watchdog of 325 nor the later work on new shaders.

492. **Vulkan and Metal: the flight through the Nexus after the tutorial ran at 14 to 19 fps on a Steam Deck, now 60 (2026-12-27).** Scene remo/scn000010.
    - Cause: a shadow map that was only cleared (no caster in view) went through guest memory at every read: a wait for the GPU, 16 MB back, converted, decoded, uploaded again. The scene reads two of 2048x2048 a frame, 57 ms on the Deck.
    - eng_zdepth_snapshot now takes a cleared target when the backend sets depth_snapshot_of_clear. Vulkan does (its clears are recorded at once), so also Android gets it. Metal does too: it encodes its records in order, and a clear that no draw covers is its own pass. D3D12 has its own renderer.
    - macOS (M2 Pro, 2026-12-28, by the Mac's own session): the scene reads one such map a frame there. Before: 1,063 stores, 21 of 80 seconds under 58 fps, down to 45. Now: no store, 60 fps throughout. Same pictures in the flight, 1-1 and 4-1. NOT seen there: shadows of other moving characters.
    - PS3RECOMP_ENG_CLEAR_SNAPSHOT=0 = as before. Test: test_rsx_draw_engine.c, "depth snapshot of a clear" (249 checks in all). Same pictures with and without on the Deck. NOT tested: on an Android device.

493. **Steam Deck: the GPU clock stayed at 800 MHz for every other game after a session that was killed (2026-12-27).** Steam's "Exit game" can end play.sh before its trap runs.
    - play.sh notes its pid in $XDG_RUNTIME_DIR/des-gpu-clock; a watcher outside Steam's process tree (systemd-run --user) and the next play.sh put the clock back to automatic when that pid is gone. A "manual" setting without the mark is the player's and stays.

494. **macOS: two memory leaks, and the first check of this version on a Mac (2026-12-27; M2 Pro, 16 GB, macOS 26.6.2, by the Mac's own session).**
    - Leak 1, 88 MB in half an hour: texture2DDescriptorWithPixelFormat: returns an autoreleased object, and the RSX FIFO thread has no autorelease pool. mtl_tex2d_desc (rsx_metal_backend.m) makes one that ARC frees; all 18 places use it.
    - Leak 2, 113 MB in half an hour: every spu_ch_wake made a condition variable, also for job contexts on the stack that nobody destroys. The Mac now has Linux's rule of 461: none there means nobody slept, so nothing is made. DES_CH_WAKE_ALWAYS=1 = as before (DES_MAC_WAKE_ALWAYS until 496).
    - 32 minutes, 16 warps through six worlds: 1327 MB at the start and 1896 at the end before, 1158 and 1670 after; laps 2 and 3 added 87 MB before, 19 after. Mean 59.9 fps.
    - Against v2026.12.17 on the same route (Nexus, Tutorial, 4-1, 1-1; at 1x and 2x): both at 60 fps, the same pictures; the seam in the HUD bars at 2x (337/361) is gone. PLAY, boss rush and randomiser start from the launcher.
    - Tests: test_nv308a_inline did not link on a Mac (mac/tests/coh_ppu_stub.c). setup/tests/test_linux_launcher.py is now test_launcher_window.py: mac/tests has a file of the old name, and unittest discover took the wrong one.
    - Later (2026-12-28): the user listened, the sound is fine (475, 479); an update from a v2026.12.17 copy works. NOT done: another Mac.

495. **Native Linux: the launcher window, the installer and updates (2026-12-27, made and tested on a Steam Deck; the user tried it there and wants it in).**
    - The launcher of Windows and macOS (mac/launcher) runs on Linux, with a controller too (gamepad.rs, padnav.ts); linux/native/launcher.py starts it and stays as the fallback. Programs it starts do not get the AppImage's environment.
    - A copy from a release ZIP updates on the Updates page (release.rs: setup/run.py update, then the build); before, the page knew only git.
    - The installer fits a Steam Deck's screen, needs no keyboard, names every disc, and copes with half-made containers, Bazzite, Silverblue and Fedora's FFmpeg.
    - Play shows a progress bar while a translation goes into the game (Arabic takes 5 to 6 minutes on a Deck, almost all of it the title movie).
    - Checked on the Deck: install from the disc image in 18 minutes; an update from a stand-in release; 32 minutes through five worlds at 59 to 60 fps. The game's memory still grew by about 4 MB a minute in the second lap: see 496. NOT tested: a real GitHub release, a download cut off half-way.

496. **Native Linux: the game's memory grew by 3 to 4 MB a minute (2026-12-28, found on a Steam Deck by that machine's own session).**
    - The Mac's leak 2 (494) was on Linux too. The rule of 461 (no condition variable there = nobody slept, make none) held only with DES_WAKE_FAST=1, which is off on Linux. Standing still for 150 s: 10.9 MB more, all but 0.01 of it 118,989 blocks from the wake in spu_ch_wake.
    - The rule now holds on Linux, Android and macOS whatever DES_WAKE_FAST says; the rest of WAKE_FAST stays off on Linux. DES_CH_WAKE_ALWAYS=1 = as before. Windows never had it.
    - Checked before the change: with DES_WAKE_FAST=1 the memory stood still at 49.51 MB for a minute, at 60 fps. Android had the rule since 461.
    - On the Deck afterwards: no block from the wake, live memory the same at 90 and 180 s. The same 32 minutes through the worlds: anonymous memory 692 MB after the first visit to each world and 694 MB 15 minutes later; 59.1 to 59.9 fps, long frames and sound as before the fix.

497. **A Settings menu in the running game (2026-12-28, asked for by the user; the look is the game's own options screen).** F2, or SELECT held for half a second (a short press still reaches the game); in the START menu and on the title one short press. Android: the MENU touch button. DES_SETTINGS_MENU=0 = off, DES_SETTINGS_PAD=0 = not on the pad.
    - Rows: ds_settings_model.h (one table: variable, values, platforms, live or at the next start). At once: full screen, picture shape, frame rate, picture options, sound, mouse speed, easy mode, god mode (asks first), mana regeneration, roll. At the next start: full screen on macOS, the frame rate on Android (resolution and HDR too until fix 512).
    - No address of the game in it: br_step, which all six programs have, runs it. State ds_settings.cpp, look ds_settings_ui.cpp, the player's own menu.tpf and dsfont24 read by ds_settings_art.cpp (drawn by code where they are missing), renderer libs/video/rsx_options.h, input libs/input/settings_input.h, live switches ds_settings_play.cpp.
    - Frame rate: the guest clock (Windows only, libs guest_clock.h) runs on without a jump, then the vblank period, the step, the present interval. func_00A16360 kept its own "60 fps" flag and would have turned 1/30 back into 1/60: it now asks ds_rate_sixty().
    - Saved in menu_settings.ini beside the port, only what was changed, with the value the start had given. The next start uses a line while that value is still the same; a launcher takes the lines over when no game runs. PLAY.bat and the play.sh scripts pass the player's own choice as DES_FPS_ASKED, since "auto" is another number on another screen. ";direct" = the run was started by a script, not by a launcher. The cases are in mac/tests/settings_start_cases.txt, read by the C++, Rust, Python and Java tests.
    - A resolution or HDR that ends the game (the line still says "started") goes back to the one before at the next start, with a message at the title. Since 512 this covers a change in the running game as well.
    - Overlay pictures may be 2048 x 1152 now (512 lines before); a larger one was hidden without a word. ds_overlay.h sends a picture only when the top one changed. A sampler or colour table is freed only after the GPU has finished the frame that uses it.
    - God mode, easy mode, mana regeneration and roll from the menu are not used in boss rush and co-op.
    - Film grain (PS3_GRAIN) had a faint diagonal pattern: its sin() hash runs out of float steps at large numbers. Now a whole-number hash (PCG, grain_hash) on D3D12, Vulkan and Metal.
    - Measured on Windows: 233.2 fps with the menu there but never opened, 233.4 with DES_SETTINGS_MENU=0. Game time 1.000 s per s at 30 and 60 (US, EU, Japan 1.04, Steam Deck).
    - Checked on an AYN Thor (Android): SELECT held opens it, a short press does not; buttons and taps change rows; 40 fps, FXAA and 4x filtering picked there are taken over by the first screen and used by the next start (39.3 fps measured). 4-1 at the 60 setting: 58.96 fps with the menu there, 58.96 with DES_SETTINGS_MENU=0 (two runs each). The Thor's own controls count as a pad, so the touch controls and their MENU button are hidden on it: that button has not been tried on a device yet.
    - Tests: DES_SETTINGS_TEST, _LOG and _DUMP (head of ds_settings.cpp); mac/tests/test_settings_*.
498. **Map loads crash or hang after some ten warps: SPURS event flags ran out (2026-12-24).**
     - The game makes a SPURS event flag per file it unpacks, at a new heap address each time, and there is no call that ends one. The runtime kept a host-side slot per address, 64 of them, and never gave one
       back; when none was free `cellSpursEventFlagInitialize` failed, the inflate set-up (func_00BD5330) with it, and the game's own panic in Decompressor.cpp followed (`[null-write] ... guest-fn=0x00A9DD58`,
       or a load that never ends). It takes about eight area changes in one session.
     - Now the wait slot comes from the flag's address (libs/spurs/cellSpurs.c, 256 shared slots, which cannot run out). Two flags on one slot only wake each other to look again.
     - tests/test_spurs_event_flags_many.c: 2000 flags, two flags that share a slot, 16 waiters at once. In the game: 50 runs with 12 map loads each (600 loads, 30 of the runs with three copies of the game at once), none crashed or hung; the build before crashed or hung in 2 of 4 such runs.
     - Pull request 82 (ziggyziggler). Here also: the filter bit of a flag's line is written only once, and tests/test_spurs_event_flags_many.c builds on Windows.
499. **Setup: Linux, Fedora, Android (2026-12-26, pull request 83, ziggyziggler).**
     - setup/build.py looked for the finished program without `.exe` on Linux and called a build that worked failed. setup.py (install record), disc_cleanup.py and runstate.py had the same fault.
     - CMake finds Fedora's FFmpeg headers; android/setup.sh takes Java 17 to 22 only (Gradle 8.9).
500. **Camera follows the player the same at any frame rate: US 1.00 disc only (2026-12-24).**
     - The camera trails the player by a fixed share of the way each frame (0.1 while walking), made for 30 frames a second, so above 30 fps it hung closer and stiffer. The share now follows the frame's length: `1 - (1 - share)^(dt * 30)`, in `des_cam_share` in patches/lifted-code.patch (ppu_recomp_016.cpp, `func_00119670` and the four call sites that use the share). At 1/30 s it returns the share unchanged; `DES_CAM_SHARE=0` gives the old behaviour. The turning speed was right already.
     - Distance behind a walking player at 30 / 60 / unlimited fps: 0.40 / 0.30 / 0.08 before, 0.40 at 30 and 0.41 at unlimited now.
     - Measured on Windows after the merge (2026-12-28), camera point behind a running player, `DES_CAM_SHARE=0` / now: 1.22 / 1.22 at 30 fps, 0.61 / 1.19 at 60, 0.43 / 1.18 at about 85.
     - Not covered: other regions (their lifted code is different and ignores this); measured only on the US 1.00 disc.
     - Pull request 84 (ziggyziggler). Still by the frame: the camera's distance (+0x1A8), its rest pitch (+0x18C), the ramp of the turning speed (+0x218) and the change of a camera area (+0x294).
501. **The title's films as one red plate after a visit to some worlds (2026-12-27).**
   - A texture at a render target's address was always that target. After the worlds are left, their memory goes to the title, and the frames of the title's films can lie where a world had a depth target. That depth, all far,
     read as a colour is (1, 0, 0).
   - Now every colour and depth target keeps a sample (64 places) of the guest memory under it, taken when it is drawn, at most every 32 frames. Drawing never touches guest memory, so a target that has not been drawn for more
     than two frames and whose memory differs from its sample is out of date: the memory is shown until the target is drawn again (`eng_mark_*` in libs/video/rsx_draw_engine.c). The engine's own stores do not count.
   - The log says it, 24 times at most: "is out of date, its memory is newer". `RSX_ENGINE_MEMORY_NEWER=0`: as before.
   - libs/video/tests/test_rsx_draw_engine.c: a depth and a colour target whose memory is rewritten; both fail without the change.
     - Pull request 89 (ziggyziggler). The shared draw engine, so Linux, Android and macOS; the D3D12 renderer has the same gap by reading (not seen there). Here also: a colour target that was bound but never drawn no longer hides the newer memory; the samples stay inside the used width of a row.
502. **Less work per frame on desktop Linux (2026-12-26).**
     - Textures and meshes are looked at for changes by the clock (whole hashes 60 times a second at most, samples 120), not once a frame. `PS3RECOMP_ENG_LOOK_EVERY_FRAME=1` is the old way and the default on every other system. A clear-only shadow map takes the backend's snapshot (`PS3RECOMP_ENG_CLEAR_SNAPSHOT=0`: off). Pipeline keys are hashed eight bytes at a time.
     - Desktop Linux no longer defines `DES_DESKTOP_LINUX`, so it takes the runtime paths of fix 240 like Windows and macOS. `-DDES_DESKTOP_LINUX=1` brings the old ones back.
     - SPU `fa fs fm fma fms fnms` in single precision on x86 with FMA, with an exact correction to truncation; lanes outside its range go through the doubles as before. `-DSPU_X4_OFF=1`: without. 100 million random lanes an operation and 40,560 special ones against integer arithmetic: no difference.
     - After the merge: a texture that changed once keeps its full check every frame, as before (fix 302). The merged code trusted it again after 255 quiet checks; a small rewrite could then stay unseen for up to 16 checks, the fault of fix 138 (portraits without a face).
     - Not covered: NVIDIA and Intel cards; other systems keep what they had.
     - Pull request 86 (ziggyziggler), taken over by hand: ours kept are the run table of 391, the sparse hash, the look-up of equal keys (476) and the snapshot of a cleared map (492), which now also ends when the first caster is drawn. SPU order: SPU_X86_RZ, then this form, then the doubles. shufb and fesd are vector code on every SSE4.1 build (tests test_spu_shufb, test_spu_fesd: 0 differences).
     - The pull request on main, checked on a Steam Deck (2026-12-28, 800 MHz GPU): fps 0 to 2.5% above main, Latria +1.7%; the author's gain was larger.
503. **Pipelines are built off the render thread on desktop Linux (2026-12-26).**
     - The driver compiled a whole pipeline on the render thread the first time something was drawn. The shader workers now build it; a draw waits up to 3 ms a frame for it and is then left out for that frame, but for occlusion counts, which wait. `RSX_VK_ASYNC_PIPELINES=0`: as before.
     - `pipelines.bin` beside the shader cache lists the pipelines of earlier sessions; they are built again in the background at the start (`RSX_VK_PIPELINE_WARM=0`: not). It is thrown away when the build, the driver or the card changes.
     - Not covered: NVIDIA and Intel cards; other systems are as before.
     - Pull request 85 (ziggyziggler). Here it is fix 436's own code, now on by default on desktop Linux too: workers by processor (2, 4 or 6), the list written every 10 s and at exit when there is no pipeline cache thread, shadow, depth and occlusion draws wait without a limit, no pinning, the workers end at exit.
     - The pull request on main, checked on a Steam Deck (2026-12-28), empty caches, first 45 s of 1-1 and of the Nexus: frames over 100 ms 1 and 8 to 10 (off: 10 to 12 and 15 to 16), worst 276 ms (off: 752). Frames of 25 to 50 ms are not fewer. 17 early quits: all clean.
     - This branch, checked on a Steam Deck (2026-12-28, 6c25fdf, 800 MHz GPU): uncapped 1-1 69.5 fps (before the merge 68.1), Latria 78.9 (75.5). Empty caches, seconds 5 to 45, frames over 100 ms: 1-1 1 a run, worst 263 ms (before 11 to 13, 581); Nexus 0 to 1, worst 103 ms (before 8, 681). Second start: 553 known pipelines in 0.07 s. 16 map loads, 10 early quits, title films: clean. More draws are left out while pipelines build (3642 to 4005 a run, before some 950): not looked at in pictures.
     - The same commit on an AYN Thor (Android): 7 starts, 14 map loads, settings menu; 4-1 at 58.99 fps (before 58.97). One start of the seven had a single stop of 1045 ms during loading, cause unknown.
504. **What was left of pull request 79 (erikomis; the rest is 443, 448, 457).**
     - macOS: 16384 pipelines and shader functions, one line in the log when a table is full; an autorelease pool for each pass of the frame clock. Android build on a Mac: pkg-config sees only the arm64 prefix.
     - Not taken: DES_ADPF_ACTUAL (448/457 do it), PS3RECOMP_ENG_TEXCACHE (more than Vulkan's object table holds), the CNTVCT clock (its first-use check can differ between threads, and it runs on while the device sleeps), textures decoded off the render thread (leaves out draws that must not be left out).
505. **Desktop Linux: parts of the player vanish for a moment on a first start: a pause instead, OFF by default (2026-12-28, found and written on a Steam Deck by that machine's own session).**
     - Fix 503 leaves a draw out while its pipeline is built. That is meant for objects that are new. A mesh already on the screen also gets a new pipeline when another light reaches it: with an empty cache the whole figure was gone for about 0.1 s and complete after 0.3 to 0.4 s, the hair missing for 0.45 s. Floor, walls and HUD were never missing, and with a filled cache nothing is left out.
     - The engine keeps the meshes of the last two frames (cached geometry, target, blending) and asks for their pipelines with must_draw 3. If one is left out, the backend waits for those pipelines at the present and does not show that frame: the last complete picture stays. New objects still come late. `RSX_VK_HOLD_MS`: the longest wait in ms, 400 in the measurements below. The default is 0, as before the fix: no pauses is what is wanted here. The pipelines are there before they are needed since fix 506.
     - Only for a backend with `pipeline_hold` set, which is Vulkan on desktop Linux. Android, macOS and Windows keep what they had.
     - The first version on the Deck, empty caches: the figure is complete in every picture; three holds of 190 to 260 ms and some 25 of 17 to 130 ms in one walk. Frames over 100 ms, seconds 5 to 45: 1-1 6 (worst 272 ms; without 1, 263), Nexus 3 (366; without 0 to 1, 103). RSX_VK_ASYNC_PIPELINES=0: 11 (486) and 8 (660).
     - Test: test_engine_pipeline_known.c, "hold".
506. **Desktop Linux: nothing is left out and nothing pauses on a first start: pipelines are linked from parts built ahead (2026-12-28, written and measured on a Steam Deck by that machine's own session, reviewed here).**
     - Why Android's list (436, point 4) did not help: RADV compiles a pair again for nearly every render state (199 of 200 cold builds in a walk had both programs in the finished list, 48 ms each), and with `RSX_ENGINE_CUBE_BOUND=1` only 38 of the 217 fragment texts of the walk were in the list at all. Built during play it also cost a quarter of the frames.
     - Now (`rsx_vulkan_gpl.h`, VK_EXT_graphics_pipeline_library): the list's threads build each of the disc's programs once, as a part of a pipeline; a draw with a new combination links its parts on the render thread, 0.02 ms on average, 0.3 to 3.4 ms at worst. Culling and the depth test are dynamic state, so one part a program is enough; pipelines with stencil or depth bounds are built whole as before. A linked pipeline draws slower (1-1 68 against 71.5 fps, Latria 64.5 against 76.9), so one thread at nice 19 builds each one whole afterwards and swaps it in. The list rests while a scene is drawn.
     - `RSX_ENGINE_CUBE_BOUND` is 0 by default on Linux too (Android since 436), 1 = as before; macOS and Windows keep 1. play.sh sets `PS3RECOMP_DISC_SHADERS`.
     - Steam Deck, empty caches, the same walk: draws left out 3643 to 3868 before, 0 to 7 now when the player reaches the world after 24 s, 0 when the list is done; a player who is there after 18 s missed 139 and 146 draws in 11 and 12 frames (4 list threads, two runs), and the list then does not finish while that player stays in the world (1795 of 2560 parts after 106 s). Frames over 100 ms in 1-1: 0 (2 before, worst 509 ms), Nexus 0 to 1 as before. The list takes 18 to 20 s on the first start, about 1 s later; the title loses about 3 % of its frames meanwhile. Filled cache: 1-1 and Latria level with before. 16 map loads (954 MB at the end), 10 early quits, validation layer without errors. SPIR-V folder 146 MB, Mesa's cache 54 MB.
     - Found in the review and changed after those runs: the list also rests in the middle of a group of parts when a scene starts, and a line or point draw no longer gets lost while its slot's job is pending. linux/native/build.sh says at once when the Vulkan headers are older than 1.3.210.
     - Off by itself without the extensions or fast linking. `RSX_VK_GPL=0` turns it off, `RSX_VK_GPL_WHOLE=0` the whole builds, `RSX_VK_GPL_REST` (6) how long that thread rests, `RSX_VK_LIST_WORKERS` (4 with 8 threads or more, else 3). Not tried on an NVIDIA or Intel driver. Not compared by eye: shiny armour (open water, the Leechmonger's cave and the Tower Knight's courtyard are the same).
     - The final program on the Deck: two normal walks with 0 draws left out, 6 maps, 5 early quits, validation without errors. OPEN: one frame of 547 ms in the Nexus in one of four runs, cause unknown; six more runs did not bring it back.
507. **Windows launcher: after an install into a new folder the choices it showed were not played (issue 88, 2026-12-28).** A player saw "5K (4x)" and got 1280x720 (their report: `surface 1280x720 -> 5120x2880`).
     - Cause: the launcher shows launcher.json (kept for the Windows user) with launcher.ini (in the install folder) on top. Play reads only launcher.ini, and a setting is written there only when it is changed. In a new folder the line is missing: shown, never written, never played. The same for anti-aliasing, sharpening, filtering, full screen, window size, HDR and the play options.
     - Now `launcher_ini::fill_missing` puts what is shown and has no line into launcher.ini when Play is pressed. A line that is there is never touched. Extra settings with a space in a value stay where they are, the ini cannot hold them.
     - Tests: `what_is_shown_is_played_after_an_install_into_a_new_folder`, all 189 launcher tests pass. Not tried in the launcher window itself.
508. **The game's own debug menus, and every developer map (2026-12-29). The menus are gibbed's work.** USA disc 1.00 only, all of it off by default.
     - **Credit:** gibbed brought both menus back in 2020 (DemonsSoulsDebug, https://github.com/gibbed/DemonsSoulsDebug, Copyright (c) 2020 Rick, zlib licence, docs/third_party/DemonsSoulsDebug-LICENSE.txt). How the menu hangs together, what retail lacks, the create and draw routines, the larger memory zone and the title menu come from there. project/ds_debugmenu.cpp is an altered version, rebuilt in C++. The research was not ours; what is ours is listed as such below.
     - `DES_DEBUG_MENU=1` (with the mod menu): the menu inside the running game. Mod menu, Player page, "Game's debug menu", then close the mod menu. D-pad moves, Cross enters, Circle goes back, SELECT steps on: shown without input, then off. The game gets no buttons while it is open. Its memory zone is 12 MB (retail 2, the patch 8): 6.7 MB used at most over all worlds, in area 2. Many entries are Japanese and many do nothing on this disc.
     - `DES_DEBUG_TITLE=1`: the title debug menu instead of the title screen (Map Select, Model Viewer and others).
     - Our changes: opened from the mod menu, so SELECT stays free; not with co-op or boss rush; English names in Map Select, its four missing maps added, the two that cannot load emptied.
     - Button groups: the pad object keeps one counter for each of its four groups (0 general, 1 in play, 2 debug, 3 menus) and a group is blocked while its counter is ABOVE 0. 0x1C67A8 adds one, 0x1C6760 takes one away. The names in the patch's symbols.inc read the other way round; its code is right.
     - **It hung at the start at first:** sceNpTrophyGetGameInfo wrote its numbers in the PC's byte order. 32 trophies became 536870912, and the menu makes one entry for each. Now big-endian, with this disc's own counts (38: 1, 5, 5, 27); sceNpTrophyGetTrophyInfo likewise.
     - **Developer maps** (mod menu, Teleport page): the 21 maps the game never shows. The game's warp takes the full four-byte number; areas 1 to 7 drop the last two bytes on the way, except for the two leftovers of area 3 (`ds_dev_map_full_id`). Two start points moved: m99_99_98_02 has none and the default is the edge of its floor; m03_00_00_00's has a floor in h0000b0.hkx only, and the game loads l0000b0.hkx.
     - Northern Limit 3 (m07_02) loads, but no floor for it is on the disc: the player falls. The menu says so. m99_99_98_05 and _06 cannot load (only the layout; a list with another map's files).
     - Nothing is saved while a developer map is loaded (`g_ds_save_block` stops the two profile save functions), and the save is backed up before the first such warp of a session. The game saves again in a normal map. The two title steps that wait for a save clear the block too.
     - Tests: `DES_MODMENU_TEST_WORLD="<s>:dev,<row>"`, mac/tests/test_modmenu_world.cpp.
509. **Windows: after about 19 map changes in one session the next one hung (2026-12-29).** Found while trying all developer maps in one run: `sys_ppu_thread_create` answered EAGAIN.
     - The game ends two threads at each map change and joins them. sys_ppu_thread_exit sets the event the joiner waits for BEFORE the thread's own epilogue, which stamps the slot FINISHED. When the joiner was quicker it freed the slot, the epilogue stamped it afterwards, and it was never free again. All 64 were gone after 19 changes.
     - The join now waits for the host thread itself, as pthread_join does on the other systems. They never had it. Every disc.
     - sys_ppu_thread_detach had the same gap on every system (from reading, never seen): the epilogue alone stamps FINISHED now, and signals under the table lock.
510. **The sound stops for good in the middle of the game: a lost signal in libmixer (2026-12-28).**
     - Seen on Android (Snapdragon 8 Gen 2 class, US 1.00 disc) after 32 minutes: the game went on at 30 fps without any sound, `voice thread 0%` in the `[audio-rate]` lines. The sound does not come back by itself.
     - Once per audio block libmixer's `_cellsurMixerMain` wakes `_sys_MixerChStripMain` (US: 0x0154D3E0): sys_mutex_lock with a limit of 100 us, new count, sys_cond_signal, unlock. It does not look at the lock's result. When the host
       pauses the strip thread for longer than that between its check of the count and its sys_cond_wait, the signal goes out before anybody waits. Both threads then sleep for good, and MOMixerThread (semaphore 3) and synth2 behind them.
       Read from the stuck process: count 0x57ED0 written, 0x57ECF the last one the strip thread had seen, both sys_cond_wait records not signalled, the mutex free.
     - Now sys_mutex_lock with a limit under 1 ms goes on trying for up to about a second (runtime/syscalls/sys_mutex.c). In the US executable this is the only lock with such a limit; limits of 1 ms and more are as before.
     - tests/sync_stress/test_mutex_short_limit.c: the same hand-off with the strip thread paused 2 ms at that place now and then. Before: stuck at the first pause. Now: 20000 hand-offs, 200 pauses.
     - Found and fixed by jsp244 (pull request 95).
511. **Android: the game closed at the last frame of some music, for example 1:52 into the Phalanx's track (2026-12-29).** Found and fixed by jsp244 (pull request 96). Very likely issue 93.
     - The ATRAC3plus bit reader loads 4 bytes at a time without a limit check. cellAtrac.c kept a streamed track in a malloc block of exactly the file's size, and Android puts large blocks right against a guard page, so the last frame could be read past the end.
     - Now 4096 zero bytes follow the file. The sound does not change. 9 of the disc's 587 longer tracks crashed before, none now (the author's run on a handheld, Android 13).
     - libs/codec/tests/test_atrac_track_end.c needs no game files.
512. **Resolution and HDR Output of the Settings menu change at once (2026-12-30, asked for by the user: "most games don't need a restart for that").** Before, both waited for the next start.
     - Values: rsx_opts.res (twelfths, 6 to 48) and .hdr (0, 80 to 600 nits, forced) in the mailbox of 497 (libs/video/rsx_options.h, rules in its head). `RSX_CAP_RES_LIVE` and `RSX_CAP_HDR_LIVE` say what the renderer in use can change; without them the row says "at the next start" and all is as before.
     - Resolution (D3D12, Vulkan, Metal): at the end of a present, with the frame submitted and the GPU done. Every colour and depth target whose scale changes gets a new one, all of them made before the first old one goes; the old pictures are drawn stretched into the new ones. No memory for one: the old scale stays and the menu goes back to it ("Your graphics card could not do that."). The small luminance passes and the shadow map keep their size (Metal: only the shadow map).
     - Programs that read WPOS carry the scale in their text and need new pipelines the first time a scale is used. For 4 frames after a switch the renderer waits for them, 250 ms a frame at most, instead of leaving draws out: a short pause right after the choice. Going back to a scale used before needs none.
     - HDR (Windows): the swap chain's buffers are made again in the other format, between two frames. The brightness is a root constant now and changes without that. While the menu is open the renderer looks every 2 s (Picture page) whether the window's screen is in HDR; the output then follows Windows' own switch.
     - The menu sends a value 450 ms after the last change: a held direction walks through all eight resolutions, repeats first after 380 ms, and would make every target anew each time. The label changes at once. Closing the menu sends at once. One resolution at a time: the next one waits until the renderer has done or refused the one before, 5 s at most.
     - Trials: the line's mark is "started" on the disk before the renderer gets the value, so the next start finds a crash or a hang in the change and goes back. A resolution is good after 5 s in use with a renderer that still takes options (asked every 250 ms while it is on trial; a lost Vulkan or D3D12 device takes none). A normal close: a value the renderer never had is tried at the next start; one it had and did not get to, or after which it went silent for 2 s, goes back. Closing the game with HDR on and no "Keep" turns it off again, also when HDR came from the file at this start. HDR that was turned on is asked about as soon as it is there ("Keep it?", 20 s, GO BACK by default); no answer, "Go back", or the menu closed by F2, SELECT or a hit = off again at once. Back or CLOSE right after turning it on waits for the question. HDR that does not come on within 3 s goes back too. Another brightness and OFF are no trials.
     - The HDR row is grey while the screen is not in HDR in Windows ("Turn on HDR for this screen in Windows first."). With HDR on in the menu and off in Windows the row stays usable and says so. A first start with HDR on a screen that is not in HDR no longer asks about a picture that is not there: the question comes when HDR does.
     - The file's format did not change. Launchers of before read it as before: a value on trial stays in the file, a good one is taken over.
     - Tests without the menu: `LD_RES_SEQ` / `DES_RES_SEQ="20:2,30:480p,40:1.5,50:1"`, `DES_HDR_SEQ="40:200,50:300,60:off"` (seconds from the first present), `LD_RES_FAIL="2:5"` (the 2nd switch gets no memory for its 5th target). With the menu: `DES_SETTINGS_TEST="30:open;31:set,DES_RES_SCALE,2;40:set,DES_RES_SCALE,1.5;45:close"`; `set,DES_HDR,force` turns HDR on on any screen, with the question. Each switch is one line in the log: `[live-video] #1 D3D12 resolution: x1 = 1280x720 -> x2 = 2560x1440, ok, 41.3 ms, 23 targets, 512.0 MB`. A sequence variable makes its row in the menu grey.
     - Tests: mac/tests/test_settings_model.cpp (live_trials), test_settings_input.c (mailbox), test_settings_ui.cpp (texts, with the fallback font), test_settings_live.cpp (the menu's state with a made-up renderer: held direction, failures, films, closing, trials, HDR question). All pass on Windows.
     - Measured, D3D12 on the RTX 4090 (1-1, 60 fps): 20 render targets (24 with SMAA and sharpening), 10 to 37 ms a resolution switch, one frame of up to 55 ms on the screen. 49 switches in a row: 293 to 295 MB video memory at 1x each time. The still parts of a picture at 2x after 3x and 360p equal a start at 2x, pixel for pixel. Nothing changed in the menu: 152 fps before and after (unlimited, two runs each). The debug layer has no errors in runs with every scale, HDR and SMAA + sharpening. A forced failure (also of a filter's texture) keeps the old scale and the filters. Game killed right after a change: the next start goes back.
     - Vulkan stops taking options once a submit or present said the device is lost, so a value on trial is not counted as good.
     - Android had no Resolution row, neither in the menu nor on the app's first screen: found on the device, the engine could do it all along. Now both have it: 360p, 480p, 1x (default), 1.5x, 2x. The first screen takes the menu's choice over like the others (MenuSettings.java, setup/tests/test_android_menu.py).
     - Measured, Vulkan on the AYN Thor (Adreno 740, 60 fps setting, Tower of Latria): 23 targets, 10 to 41 ms a switch, 47 switches in two runs, one of them made to fail (the old size stays). Memory in use grew by about 4 MB over 42 switches. Speed at 1x as before (58.98 against 58.99 fps); 56 to 57 fps at 3x.
     - Measured, Vulkan on a Steam Deck (native Linux, 1-1): 16 targets, 4 to 31 ms a switch, 39 of 40 quick switches (the 40th made to fail), video memory 223 to 224 MB at 1x throughout, no errors from the validation layer. At 2x the Deck runs at 21 to 49 fps, at 3x at 19. Speed at 1x as before within the spread of the runs. Killed right after a change: the next start goes back.
     - Neither device can blit its depth format: depth starts empty after a switch there ("res: no blit for format 130"). No effect was seen, but the pictures were taken a second or more later.
     - Measured, Metal on an M2 Pro (1-1): 22 targets, 7 to 42 ms a switch, 39 of 40 quick switches (one made to fail), memory at 1x 42 MB higher after the first round and steady from then on, 60 fps before and after. The game's own window and the launcher's. No new errors in Metal's debug layer.
     - That debug layer had stopped the game on the title screen since before this change: a cached draw bound the stage buffer with the geometry buffer's offset, then the right buffer. No picture was ever wrong. eng_encode_draw binds the right one at once now.
     - NOT tested: a real HDR screen (switching was tried with "force" only); a switch in the middle of loading or a film; the row by touch on a device.
513. **Android: "Touch controls" on the first screen (2026-12-30, asked for by the user).** The touch controls hide whenever Android reports a gamepad or joystick, which on a handheld is always, and nothing could bring them back.
   - `DES_TOUCH=1` ("On"; "Auto" writes no line) keeps them on the screen. A controller works beside them: ps3_pad_touch_set was merged with it already. Java only, so a game built for an older version has it too.
   - While they are always on, a controller can open the Settings menu under them. TouchControls then looks at the menu's state ten times a second all along, not only after a touch, and leaves just CLOSE.
   - One row more made the first screen's chips smaller on some devices: a tap in the gap between two chips now counts for the nearer one.
   - Run on the AYN Thor: On and Auto by a tap on the row; the stick, MENU, CLOSE, START and Circle by touch (presses of 40, 80 and 150 ms; an injected tap without any length is missed), START and SELECT of the device beside them. NOT tested: two fingers at once with a controller, a phone with a pad connected over Bluetooth.
514. **Android, built in Termux: an update compiles only what changed (2026-12-30).** termux_build.sh unpacked the release's archive straight over the copy on the device, and tar gives every file the date of the release. All of project/ was compiled again at every update; the game's own code was not (the lifter and the rewriters write a file only when its content changed).
   - Worse: a file changed by a release that was made BEFORE the player's last build looked older than that build and was left out. Now the archive is unpacked beside the copy: a file with the same content keeps the date it has there, a changed one gets today's. `setup/tests/test_termux_unpack.py` (fails with the old way).
   - The step up from v2026.12.17 still compiles nearly everything: vm.h, ppu_vmx.h and the other headers that every piece of the game's code includes have changed, and lift_opt's passes too. Extracted game files, SDL2, glslang and the packages stay.
515. **Android, built in Termux: a dumped disc FOLDER stopped the setup with "module 'os' has no attribute 'link'" (2026-12-30, from a player on Reddit).** Python in Termux is built without os.link, and copy_folder_dump caught only OSError. A disc image was not affected: it is extracted, not linked.
   - `repair.link_or_copy` copies then; it also goes on when Android's shared storage refuses the rights or the date of the copy. The same for every other hard link in setup/ and tools/ (repair, boss rush, mods, PC Remaster, models). `setup/tests/test_repair.py` runs a folder install without os.link.
   - For v2026.12.17: with the folder's files copied into /sdcard/DemonsSoulsRecomp/game first, that version links nothing and goes on. NOT tested: a folder install on a device.
516. **Mods with the game on another drive: every change in mods/ copied the whole game again (2026-12-30).**
     - game_mods is made of hard links, and files on another drive are copied instead. The next build saw that such a copy is not the same file as the original, removed it and copied it again, the 2.5 GB of films included.
     - Now a copy with the same size and time stays. A file with more than one hard link is never taken for such a copy: that is a mod's file from mods/. On one drive nothing changes.
     - tools/tests/test_make_mods_links.py, no game files.
517. **The same for boss rush, co-op, the randomiser and the test level, and for drives without hard links (2026-12-30, after pull request 97).**
     - They had their own link_tree with the same fault: with the game on another drive every new randomiser seed copied the whole game again. One function for all now, tools/game_links.py.
     - It also copied everything each time on ONE drive without hard links (exFAT, Python in Termux). It now tries one link first. Where links work, a file that is not the game's is always replaced by a link, nothing is guessed from size and date; where they do not, a copy with the same size and date (2 seconds, for FAT32) stays.
     - make_mods.py keeps the list of the mods' files (MODS_BUILT.json) during a build and after the mods are taken out. Before, a build that was cut off lost it, and a mod's file with the size and date of the game's own could have stayed.
     - tools/tests/test_make_mods_links.py, now also in the "patches" job. NOT tested: a real exFAT drive.
518. **Adding the Arabic translation took minutes, now about half a minute (2026-12-30; a player saw "about 14 min left" and thought of the network).**
     - Nearly all of it was the title movie: 300 frames drawn one after the other by one process (make_ar_title_movie.py). Up to 6 processes draw now, one core stays free, and what a frame does not show (smoke, rays, dust, the logo) is not worked out.
     - The movie file is byte for byte the old one, all 300 frames compared too. On a 7950X3D without boost: 315.6 s before, 37 to 40 s with 4 or 6 processes, 33 s with 12. An Arabic game is built again once after the update, as after every change of the translation. The launcher's progress bar counts the frames as before.
     - The processes end when the one that started them does. What one of them could not draw is drawn at the end.
     - tools/tests/test_arabic_movie.py, also in the "patches" job. The whole build (apply_ar.py) was run too, without the launcher. NOT tested: a Steam Deck, macOS.
