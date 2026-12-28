@echo off
rem Launches the native PC build of Demon's Souls (BLUS-30443, ps3recomp static recompilation).
rem Run SETUP.bat once first. Game files: game\   Saves: gamedata\dev_hdd0\home\00000001\savedata
rem
rem Controls: an Xbox (XInput) controller is used when one is plugged in (A = Cross, B = Circle, X = Square,
rem Y = Triangle, LB/RB = L1/R1, LT/RT = L2/R2, Back = Select). A DualSense or DualShock 4 is read through
rem SDL2.dll (the build puts it beside the game); Steam Input and DS4Windows work too. Without a controller, keyboard + mouse:
rem   WASD move   mouse camera (IJKL also)   LMB attack (R1)   Shift strong attack (R2)
rem   RMB block (L1)   Ctrl parry (L2)   Space roll/dash/back (Circle)   E interact/confirm (Cross)
rem   F two-hand (Triangle)   R use item (Square)   Tab or middle mouse lock on (R3)   C (L3)
rem   arrows d-pad (switch items)   Enter Start   Backspace Select   F1 capture/release the mouse
rem Keys only count while the game window is in front. At Create Profile a text box opens for the
rem character name: type it, Enter = OK, Esc = Cancel (the game ignores keys while it is open).
rem "set DES_NAME=<name>" before launching skips the box and uses that name.
rem Settings menu (NOTES 497): F2 in the game window, or Back held on a pad, changes most of these choices while you
rem play. They are kept in menu_settings.ini; one you change here or in the launcher afterwards wins. "set
rem DES_SETTINGS_MENU=0" turns the menu off.
rem God mode (fix 44): F9 in the game window turns it on / off (the window title says [GOD MODE - F9]):
rem you cannot die and HP, MP and stamina stay full. "set DES_GOD=1" before launching starts with it on.
rem Easy mode (fix 164): F7 turns it on / off ([EASY MODE - F7] in the title): attacks that hit you
rem take half as much HP. "set DES_EASY=1" starts with it on; "set DES_EASY_DAMAGE=70" makes it 70 percent.
rem Mana regen (QoL Fixes): "set DES_MANA_REGEN=1" gives MP back over time, 3 a second of game time
rem ("set DES_MANA_REGEN_RATE=60" for another rate in MP a minute, 1-600).
rem OmniRoll (fix 165): "set DES_OMNIROLL=1" makes locked-on rolls follow the stick at any angle ("Omnidirectional Roll" by
rem hamzafallahi, Nexus Mods mod 192, built into the port).
rem
rem Every run is logged to logs\last_run_out.txt / last_run_err.txt (previous run kept as *_prev.txt).
rem They grow by roughly 600 MB an hour. Attach the end of last_run_err.txt when you report a crash.
rem Runs at up to 60 fps by default (docs\NOTES.md fix 28), 50 on a 100 Hz monitor (fix 42);
rem set DES_FPS=30 for the original 30, or any whole number 31-240 (the launcher's Custom... asks).
rem Frame timing is recorded on every run: press F8 in the game right after a stutter, then run
rem REPORT.bat to pack it up for a GitHub issue (see README.md).
rem Where the PC cannot hold 60 (Boletarian Palace: ~58 since fix 36) the game step stretches to match,
rem so the game still runs at real speed instead of in slow motion (fix 33; DES_ADAPTIVE_STEP=0 = fixed 1/60).
rem Sound and music work (fix 29). Known gaps: intro movies are skipped.
rem Uses the build SETUP.bat / BUILD.bat make (port\build_opt).
rem DemonsSoulsLauncher.exe runs this file with the choices from its window as these variables;
rem DES_LAUNCHER=1 (set by it) skips the pauses: the launcher reports errors itself.
setlocal
rem Python tools read and write UTF-8 whatever the Windows code page (on a Japanese cp932 PC the lift failed)
set "PYTHONUTF8=1"
rem In a network folder (\\server\share\..., GitHub #45) cmd cannot cd: pushd gives the share a drive
rem letter while this window is open, and this file runs again from there.
if not "%~d0"=="\\" goto :ds_local
pushd "%~dp0" || goto :ds_unc_failed
call "%CD%\%~nx0" %*
set "DS_RC=%errorlevel%"
popd
exit /b %DS_RC%
:ds_local
set "D=%~dp0"
if "%D:~-1%"=="\" set "D=%D:~0,-1%"
set "PS3_TITLE=Demon's Souls (ps3recomp)"
rem DES_GAME=<folder next to this file> picks the game files (default "game"); the PC Remaster mod copy
rem is "game_remaster" (the launcher's Game: PC Remaster mod, NOTES fix 45), your imported models
rem "game_mod" (Game: My models). Saves are shared.
if "%DES_GAME%"=="" set "DES_GAME=game"
if /i "%DES_GAME%"=="game_remaster" set "PS3_TITLE=Demon's Souls (ps3recomp) - PC Remaster mod"
rem DES_BOSS_RUSH=1 (the launcher's Game: Boss rush): game_bossrush, which tools\make_boss_rush.py makes from game\
rem the first time and after an update of the mode (hard links: no extra disk space), saves of its own in
rem bossrush\gamedata (your normal saves are never used) and the run timer's files in bossrush\ (splits.txt,
rem results.txt). A new character starts in the Nexus; the timer runs from the first boss fog to King Allant.
if not "%DES_BOSS_RUSH%"=="1" goto no_boss_rush
set "DES_GAME=game_bossrush"
set "PS3_TITLE=Demon's Souls (ps3recomp) - Boss rush"
set "PS3_GAMEDATA_ROOT=%D%\bossrush\gamedata"
set "DES_BOSS_RUSH_DIR=%D%\bossrush"
if not exist "%D%\.venv\Scripts\python.exe" goto boss_rush_failed
"%D%\.venv\Scripts\python.exe" "%D%\tools\make_boss_rush.py" || goto boss_rush_failed
:no_boss_rush
rem DES_RANDOM=items, enemies or both (the launcher's Game: Randomiser; NOTES fix 167, 168): game_random, which tools\make_random.py makes from
rem game\ (hard links) with the items in the world and the bosses' demon's souls shuffled (keys stay). Each playthrough
rem is a run, random\runs\<n>\: its own seed (DES_RANDOM_SEED=<text>, or new, for another) and saves (start a new
rem character). DES_RANDOM_RUN=<n> picks it (default: the last played, else 1); make_random.py leaves the number it
rem built in random\last.txt (and moves an older random\seed.txt + random\gamedata into a run). Spoilers in
rem game_random\RANDOM_SPOILER.txt. Not with boss rush.
rem enemies: every ordinary enemy becomes a random one; DES_RANDOM_HP=own keeps the new enemy's own HP (default: the
rem HP of the one it replaced).
set "DS_RANDOM_ON="
for %%m in (items enemies both) do if /i "%DES_RANDOM%"=="%%m" set "DS_RANDOM_ON=%%m"
if not defined DS_RANDOM_ON goto no_random
if "%DES_BOSS_RUSH%"=="1" goto no_random
set "DES_GAME=game_random"
set "PS3_TITLE=Demon's Souls (ps3recomp) - Randomiser"
if not exist "%D%\.venv\Scripts\python.exe" goto random_failed
"%D%\.venv\Scripts\python.exe" "%D%\tools\make_random.py" --mode %DS_RANDOM_ON% || goto random_failed
set "DS_RUN="
set /p DS_RUN=<"%D%\random\last.txt"
if not defined DS_RUN goto random_failed
set "PS3_GAMEDATA_ROOT=%D%\random\runs\%DS_RUN%\gamedata"
:no_random
rem DES_COOP=host or join (the launcher's Co-op, docs/COOP.md): seamless co-op. game_coop, which tools\make_coop.py
rem makes from game\ (hard links), and saves of its own in coop\gamedata -- a copy of your normal saves the first
rem time, so a session never touches them. Host: this game is the server (TCP + UDP port 36100, and the game's own
rem UDP port 3658); the other player joins with this PC's address. Join: DES_COOP_JOIN=<the host's address>.
rem Co-op is off (DES_COOP and DES_COOP_JOIN cleared) with boss rush, which does not mix with it, and when
rem DES_COOP is anything but host / join. The address the player typed is only tested with "if defined" and
rem copied with set "..." outside any ( ) block, so a ) or a space in it cannot break this script.
if not defined DES_COOP goto coop_off
if "%DES_BOSS_RUSH%"=="1" goto coop_off
if defined DS_RANDOM_ON if not "%DES_BOSS_RUSH%"=="1" goto coop_off
if /i "%DES_COOP%"=="host" goto coop_on
if /i "%DES_COOP%"=="join" goto coop_on
:coop_off
set "DES_COOP="
set "DES_COOP_JOIN="
goto no_coop
:coop_on
if /i not "%DES_COOP%"=="host" if not defined DES_COOP_JOIN goto coop_no_address
if not exist "%D%\.venv\Scripts\python.exe" goto coop_failed
"%D%\.venv\Scripts\python.exe" "%D%\tools\make_coop.py" || goto coop_failed
set "DES_GAME=game_coop"
set "PS3_TITLE=Demon's Souls (ps3recomp) - Co-op"
rem The first time: a copy of the normal saves, made in coop\gamedata.tmp and renamed when it is complete, so a
rem copy cut short (full disk) is never taken for the co-op saves. No normal saves yet: the game makes the folder.
if exist "%D%\coop\gamedata" goto coop_saves_ok
if not exist "%D%\gamedata" goto coop_saves_ok
if exist "%D%\coop\gamedata.tmp" rmdir /s /q "%D%\coop\gamedata.tmp"
if exist "%D%\coop\gamedata.tmp" goto coop_copy_failed
xcopy /e /i /q /y "%D%\gamedata" "%D%\coop\gamedata.tmp" >nul
rem (without /b, xcopy copies what a junction or symlinked gamedata points to, not the link)
rem xcopy: 0 = copied, 1 = no files to copy (empty saves folder), 2 or more = failed
if errorlevel 2 goto coop_copy_failed
if not exist "%D%\coop\gamedata.tmp" goto coop_saves_ok
ren "%D%\coop\gamedata.tmp" gamedata
if not exist "%D%\coop\gamedata" goto coop_copy_failed
:coop_saves_ok
set "PS3_GAMEDATA_ROOT=%D%\coop\gamedata"
set "PS3_NET_ONLINE=1"
set "DES_COOP_AUTO=1"
set "DES_COOP_MAILBOX="
rem The server connection is retried in the background: the guest may start before the host.
set "PSNR_RECONNECT=1"
set "PS3_NP_ONLINE_ID=%DES_NAME%"
if not defined PS3_NP_ONLINE_ID set "PS3_NP_ONLINE_ID=%USERNAME%"
set "PSNR_SERVER=%DES_COOP_JOIN%"
if /i "%DES_COOP%"=="host" set "PSNR_SERVER=127.0.0.1"
:no_coop
rem Mods (mods\README.txt): mod archives (.zip / .7z / .rar as downloaded from Nexus Mods) put in mods\ are played
rem through game_mods, which tools\make_mods.py builds from game\ (hard links) and the archives -- again only after
rem a change in mods\. game\ is never changed: take an archive out and its change is gone. Only with the normal game
rem (not boss rush, co-op, the PC Remaster or model copies); DES_MODS=0 plays without them. make_mods.py exits 3
rem when mods\ has no archives.
if "%DES_MODS%"=="0" goto no_mods
if /i not "%DES_GAME%"=="game" goto no_mods
if not exist "%D%\mods\" goto no_mods
if not exist "%D%\.venv\Scripts\python.exe" goto no_mods
"%D%\.venv\Scripts\python.exe" "%D%\tools\make_mods.py"
set "DS_MODS_RC=%errorlevel%"
if "%DS_MODS_RC%"=="3" goto no_mods
if not "%DS_MODS_RC%"=="0" goto mods_failed
set "DES_GAME=game_mods"
set "PS3_TITLE=Demon's Souls (ps3recomp) - with mods"
goto no_mods
:mods_failed
echo.
echo Mods: game_mods could not be made (the messages above say why). Playing without mods this time.
if not defined DES_LAUNCHER pause
:no_mods
set "PS3_HDD0_ROOT=%D%\hdd0"
set "PS3_HDD1_ROOT=%D%\hdd1"
set "RSX_LIVE_DRAW=1"
set "GCM_NO_TITLE_RECYCLE=1"
set "PS3_NP_STRICT_OFFLINE=1"
rem Co-op is online (DES_COOP is cleared above when co-op is off).
if defined DES_COOP set "PS3_NP_STRICT_OFFLINE="
set "SPU_INTERP_UNLIFTED=1"
set "PS3_DEV_FLASH=%D%\no_flash"
set "SPURS_JC_EVENTS=0"
rem Movies play (title logo, intro, story, endings -- NOTES fix 71). "set DES_MOVIES=0" before
rem launching skips them, as before.
if "%DES_MOVIES%"=="0" (set "PS3_NO_SAIL=1") else (set "PS3_NO_SAIL=")
set "PAD_KEYMAP=souls"
set "OSK_TEXT=%DES_NAME%"
set "PAD_SCRIPT="
rem Sound: threads start in PS3 priority order. Without it the audio notify queue (created by a
rem higher-priority thread) is read before it exists and the game stays silent (NOTES fix 29).
set "PS3_PRIO_START=1"
rem Power saving (the launcher's "Power saving (laptops)", GitHub issue #59): the SPU command dispatcher sleeps
rem whenever its queue is empty instead of keeping a core busy (adaptive by default: it spins only while busy).
rem Cooler and quieter on a laptop, up to ~6 percent fewer frames in the heaviest areas. SPU_DISPQ_WAIT set by
rem hand wins (0 = always spin, 1 = always sleep, 2 = adaptive).
if "%DES_POWER_SAVE%"=="1" if not defined SPU_DISPQ_WAIT set "SPU_DISPQ_WAIT=1"
rem The SPU command dispatcher takes the rest of a fetched queue line without reserving it again (NOTES fix 150,
rem the default since fix 372). DES_DISPQ_BATCH=0 is the old loop, 3 checks every entry and says so in the log.
if not defined DES_DISPQ_BATCH set "DES_DISPQ_BATCH=1"
rem Even frame pacing (fix 37): when the game falls behind it renders two frames back to back;
rem this spaces their presents out instead of showing them a millisecond apart (judder).
set "LD_PRESENT_PACE=0.85"
rem The SPU code is built for AVX2 when the building CPU has it (fix 36); then a CPU without it
rem stops with a message box instead of crashing. BUILD.bat leaves no_avx2.txt for a build without.
set "PS3_REQUIRE_AVX2="
if not exist "%D%\port\build_opt\no_avx2.txt" set "PS3_REQUIRE_AVX2=1"
rem F12 while the game window is in front records that frame for debugging (every draw as an
rem image + the draw log) into captures\f<frame>. About 1 GB and a few seconds per press.
set "LD_F12_CAPTURE=%D%\captures"
rem 60 fps mode (default): the game steps a fixed 1/30 s per frame and its frame loop takes two
rem vblanks, so 60 fps = a 1/60 s step (DES_60FPS) + 120 Hz vblanks + guest clock at 200% (so the
rem game's own frame skip still keeps the speed right when a frame runs long) -- the same recipe
rem as RPCS3's 60 FPS patch. "set DES_FPS=30" before launching gives the original 30 fps.
rem 50 fps mode (NOTES fix 42): on a ~100 Hz monitor 60 fps cannot be even (frames stay up 1, 2 or 3
rem refreshes -- judder when the camera turns), so there the default is 50 fps with every frame shown for
rem exactly 2 refreshes: 100 Hz vblanks, guest clock 167%, present on every 2nd refresh. The adaptive step
rem keeps game speed right. "set DES_FPS=60" (or 30 / 50) before launching picks the mode by hand
rem ("set DES_FPS=unlimited" = uncapped, a number 31-240 = custom). The launcher's frame rate choice
rem just sets DES_FPS and calls this file.
set "DES_REFRESH="
for /f %%R in ('powershell -NoProfile -Command "(Get-CimInstance Win32_VideoController | Where-Object CurrentRefreshRate | Select-Object -First 1).CurrentRefreshRate"') do set "DES_REFRESH=%%R"
if "%DES_REFRESH%"=="" set "DES_REFRESH=60"
rem Auto (DES_FPS unset): an even rate for this screen (:auto_fps below): 60 on 60 / 120 / 240 Hz, 50 on
rem 100 Hz, 72 on 144 Hz, 55 on 165 Hz, 75 on 75 Hz; with DES_VRR=1 (G-Sync / FreeSync) always 60.
rem DES_FPS_ASKED: the choice itself, before it becomes a number, for the game's Settings menu (NOTES 497).
set "DES_FPS_ASKED=%DES_FPS%"
if "%DES_FPS%"=="" set "DES_FPS_ASKED=auto"
if "%DES_FPS%"=="" call :auto_fps
if "%DES_FPS%"=="60" (
  set "DES_60FPS=1"
  set "PS3_VBLANK_HZ=120"
  set "PS3_CLOCK_SCALE=200"
)
if "%DES_FPS%"=="50" (
  set "DES_60FPS=1"
  set "PS3_VBLANK_HZ=100"
  set "PS3_CLOCK_SCALE=167"
  set "LD_PRESENT_INTERVAL=2"
  set "LD_PRESENT_PACE=0"
)
rem Uncapped (fix 43): 480 Hz vblanks (game loop up to 240 fps), shortest step 1/240 s so the adaptive
rem step keeps real speed, no vsync. Boletarian Palace ~68 fps; frames are not evenly paced.
if "%DES_FPS%"=="unlimited" (
  set "DES_60FPS=1"
  set "PS3_VBLANK_HZ=480"
  set "PS3_CLOCK_SCALE=200"
  set "DES_MAX_FPS=240"
  set "LD_PRESENT_INTERVAL=0"
  set "LD_PRESENT_PACE=0"
)
set "FPS_NOTE="
set "DES_CUSTOM=1"
for %%F in (30 50 60 unlimited) do if /i "%DES_FPS%"=="%%F" set "DES_CUSTOM="
if defined DES_CUSTOM call :custom_fps || exit /b 1
rem DES_VRR=1 (the launcher's "G-Sync / FreeSync screen" box): vsync-off presents may tear (LD_ALLOW_TEARING),
rem which is what lets a variable-refresh monitor show every frame the moment it is ready, at any refresh
rem rate; 60 fps then runs vsync off too. Not for other screens: without VRR it tears.
if "%DES_VRR%"=="1" (
  set "LD_ALLOW_TEARING=1"
  if "%DES_FPS%"=="60" set "LD_PRESENT_INTERVAL=0"
  set "FPS_NOTE=%FPS_NOTE% (G-Sync / FreeSync)"
)
echo Running at %DES_FPS% fps%FPS_NOTE%.
rem Frame-timing recording (NOTES fix 46), on for every run (~25 MB an hour, no visible cost): press
rem F8 in the game window right after you see a stutter -- the window title counts the marks. Saved to
rem perf\<date_time>\perf.txt; REPORT.bat packs the newest one (+ a short summary, your PC's specs and
rem the end of the log) into a zip to attach to a GitHub issue. Only the newest 10 recordings are
rem kept. "set DES_RECORD=0" before launching turns recording off.
set "PD="
if "%DES_RECORD%"=="0" goto :no_record
for /f %%T in ('powershell -NoProfile -Command "Get-Date -Format yyyy-MM-dd_HH-mm-ss"') do set "TS=%%T"
set "PD=%D%\perf\%TS%"
if not exist "%PD%" mkdir "%PD%"
for /f "skip=10 delims=" %%P in ('dir /b /ad /o-n "%D%\perf" 2^>nul') do rmdir /s /q "%D%\perf\%%P"
set "DES_PERF=1"
set "LD_PRESENT_LOG=%PD%\perf.txt"
set "LD_PRESENT_LOG_FROM=0"
set "LD_PRESENT_LOG_SECS=0"
rem When a game step runs 28 ms or more, a few stack samples of the main thread and HighGraphics go in the
rem recording too, so a freeze says what the game was doing (docs/NOTES.md fix 59). Costs nothing otherwise.
if not defined DES_PERF_STACKS set "DES_PERF_STACKS=1"
if not defined DES_PERF_STACK_THREADS set "DES_PERF_STACK_THREADS=HighGraphics"
echo Recording frame timing: press F8 in the game right after any stutter you see.
:no_record
set "EXE=%D%\port\build_opt\DemonsSoulsRecomp.exe"
if not exist "%EXE%" (
  echo DemonsSoulsRecomp.exe is not built yet. Run SETUP.bat first.
  if not defined DES_LAUNCHER pause
  exit /b 1
)
rem After an update (git pull, or a new ZIP unpacked over this folder) the game has to be rebuilt:
rem BUILD.bat re-applies the patches that changed and recompiles. Until then this would run the OLD
rem exe with the NEW settings -- e.g. movies on with an exe that cannot play them stays on a black
rem screen (GitHub #4). A successful full build leaves a copy of the patches it was made from in
rem port\build_opt\built (setup/build.py); when the folder's patches differ from those (or a build from
rem before 2026-11-03 left none, or a rebuild failed or was stopped) the game was not rebuilt: build it
rem now, then play. Only then -- an up-to-date folder starts straight away.
rem (gotos, not ( ) blocks: a ")" in the folder's path would end a block.)
rem DES_NO_REBUILD=1 ("Keep my build after updates" in the launcher) plays the build there is instead, and a
rem rebuild that does not finish asks whether to play it anyway.
rem A setup or build running in this folder (logs\setup.lock, its process alive) may be linking the exe right now.
if exist "%D%\logs\setup.lock" call :lock_live
if defined LOCKED goto locked
rem DES_BUILD_CHECKED=1: the Tauri launcher has already asked setup\run.py status and decided (rebuilt, or the player
rem chose the old build): no test, no rebuild window. With DES_LAUNCHER alone (an older launcher)
rem the rebuild window opens.
if "%DES_BUILD_CHECKED%"=="1" goto play
call :stale
if not defined STALE goto play
if "%DES_NO_REBUILD%"=="1" goto stale_keep
if defined DES_LAUNCHER goto stale_launcher
echo.
echo This folder was updated: rebuilding the game first with BUILD.bat (a few minutes; only what
echo changed is recompiled). The old build may not work with the new files.
echo.
call "%D%\BUILD.bat"
if errorlevel 1 goto build_failed
goto play
:stale_launcher
rem The launcher runs this file without a window: rebuild in a window of its own and wait for it (the
rem launcher keeps Play greyed out meanwhile), then start the game if the build is now current. The
rem window closes by itself when the build works; when it fails it asks whether to play the build there is
rem anyway (setup\rebuild_window.bat leaves logs\play_old_build.flag for a yes).
if exist "%D%\logs\play_old_build.flag" del "%D%\logs\play_old_build.flag"
start "Demon's Souls - rebuilding after the update" /wait /d "%D%" cmd /c call "%D%\setup\rebuild_window.bat"
call :stale
if not defined STALE goto play
if not exist "%D%\logs\play_old_build.flag" exit /b 1
del "%D%\logs\play_old_build.flag"
goto play
:stale_keep
echo.
echo This folder was updated, but DES_NO_REBUILD=1 ("Keep my build after updates" in the launcher): playing
echo the build you already have. Its fixes are from before the update; run BUILD.bat to get the new ones.
echo.
goto play
:build_failed
echo.
echo BUILD.bat did not finish. If it asks for SETUP.bat, run SETUP.bat: it keeps your game files.
echo The build you already have is still there, but it was made before this update.
choice /c YN /m "Play the build you already have anyway"
if errorlevel 2 exit /b 1
goto play
:play
rem A game from an earlier Play can still be running (stuck on a black screen, or its window gone): a second one
rem cannot start next to it (its recording and save files are taken), so nothing seemed to happen. Ask whether to
rem close it -- in a message box when the launcher runs this without a window.
tasklist /FI "IMAGENAME eq DemonsSoulsRecomp.exe" /NH 2>nul | findstr /i /c:"DemonsSoulsRecomp.exe" >nul || goto not_running
if defined DES_LAUNCHER goto running_box
echo.
echo Demon's Souls is still running from an earlier start (maybe stuck on a black screen), and a second
echo copy cannot start next to it.
choice /c YN /m "Close the running one and start again"
if errorlevel 2 exit /b 1
goto close_running
:running_box
powershell -NoProfile -Command "Add-Type -AssemblyName System.Windows.Forms; $m = 'Demon''s Souls is still running from an earlier start (maybe stuck on a black screen), and a second copy cannot start next to it.' + [char]10 + [char]10 + 'Close the running one and start again?'; exit [int]([System.Windows.Forms.MessageBox]::Show($m, 'Demon''s Souls', 'YesNo', 'Warning') -eq 'Yes')"
if not errorlevel 1 exit /b 1
:close_running
taskkill /F /IM DemonsSoulsRecomp.exe >nul 2>&1
rem wait until it is gone (up to ~10 s) before its cache and logs are touched
for /l %%i in (1,1,10) do (
  tasklist /FI "IMAGENAME eq DemonsSoulsRecomp.exe" /NH 2>nul | findstr /i /c:"DemonsSoulsRecomp.exe" >nul || goto not_running
  ping -n 2 127.0.0.1 >nul
)
:not_running
rem (again: a rebuild may have switched between the AVX2 and the plain build)
set "PS3_REQUIRE_AVX2="
if not exist "%D%\port\build_opt\no_avx2.txt" set "PS3_REQUIRE_AVX2=1"
rem A killed run can leave truncated files in the HDD1 cache that the next run trusts.
if exist "%D%\hdd1\cache" rmdir /s /q "%D%\hdd1\cache"
if not exist "%D%\logs" mkdir "%D%\logs"
if exist "%D%\logs\last_run_out.txt" move /y "%D%\logs\last_run_out.txt" "%D%\logs\last_run_out_prev.txt" >nul
if exist "%D%\logs\last_run_err.txt" move /y "%D%\logs\last_run_err.txt" "%D%\logs\last_run_err_prev.txt" >nul
echo Starting Demon's Souls (the logos and loading take about a minute)...
cd /d "%D%"
"%EXE%" "%D%\%DES_GAME%\PS3_GAME\USRDIR\EBOOT.elf" > "%D%\logs\last_run_out.txt" 2> "%D%\logs\last_run_err.txt"
set "CODE=%errorlevel%"
if not "%CODE%"=="0" (
  echo.
  echo Demon's Souls exited with code %CODE%. The logs are in logs\last_run_*.txt.
  echo To report the crash, run REPORT.bat and attach the zip it makes to a GitHub issue.
  if not defined DES_LAUNCHER pause
)
exit /b %CODE%

rem Custom frame rate N (31-240): 2 vblanks per game frame, guest clock N/30 (at most 200%, as the
rem 60 fps and uncapped modes), shortest adaptive step 1/N above 60. When the monitor's refresh is a
rem whole multiple of N every frame stays up the same number of refreshes (vsync, even pacing);
rem otherwise vsync is off, which is smooth on a G-Sync / FreeSync screen and may tear on others.
:coop_no_address
echo.
echo Co-op: Join needs the host's address. Type it in the launcher's Co-op box (the host sees theirs there).
if not defined DES_LAUNCHER pause
exit /b 1
:coop_copy_failed
if exist "%D%\coop\gamedata.tmp" rmdir /s /q "%D%\coop\gamedata.tmp"
echo.
echo Co-op: your saves could not be copied to coop\gamedata (is the disk full?). Your normal saves are untouched.
echo Free some disk space and start again, or set Co-op to Off in the launcher to play alone.
if not defined DES_LAUNCHER pause
exit /b 1
:coop_failed
echo.
echo Co-op: game_coop could not be made from your game files (the messages above say why). Run SETUP.bat
echo if it asks for it, or set Co-op to Off in the launcher to play alone.
if not defined DES_LAUNCHER pause
exit /b 1
:random_failed
echo.
echo Randomiser: game_random could not be made from your game files (the messages above say why). Run SETUP.bat
echo if it asks for it, or pick "Game: Normal" in the launcher to play the normal game.
if not defined DES_LAUNCHER pause
exit /b 1
:boss_rush_failed
echo.
echo Boss rush: game_bossrush could not be made from your game files (the messages above say why). Run SETUP.bat
echo if it asks for it, or pick "Game: Normal" in the launcher to play the normal game.
if not defined DES_LAUNCHER pause
exit /b 1
rem LOCKED=<pid> when logs\setup.lock's owner is still running ({"op":"build","pid":N,...}: the pid is the 4th token).
rem The owner is always a python.exe (setup\run.py): a setup window closed with X leaves the lock behind, and Windows
rem soon gives its pid to another program, which must not stop the game from starting.
:lock_live
set "LOCKED="
for /f "usebackq tokens=4 delims=:,}" %%A in ("%D%\logs\setup.lock") do (
  tasklist /FI "PID eq %%A" /FI "IMAGENAME eq python.exe" /NH 2>nul | findstr /c:" %%A " >nul && set "LOCKED=%%A"
)
exit /b 0
:locked
echo.
echo A setup or build is running in this folder (process %LOCKED%). Wait for it to finish, then start again.
if not defined DES_LAUNCHER pause
exit /b 1

rem STALE=1 when patches\ differs from what the last successful build used (see :play above).
:stale
set "STALE="
for %%P in (ps3recomp-local.patch lifted-code.patch lifted-code-eu.patch lifted-code-asia.patch lifted-code-japan.patch lifted-code-asia104.patch lifted-code-japan104.patch) do (
  if not exist "%D%\port\build_opt\built\%%P" set "STALE=1"
  fc /b "%D%\patches\%%P" "%D%\port\build_opt\built\%%P" >nul 2>&1 || set "STALE=1"
)
exit /b 0

:auto_fps
set "DES_FPS=60"
if "%DES_VRR%"=="1" exit /b 0
set /a "R1=DES_REFRESH+1, M0=DES_REFRESH %% 60, M1=R1 %% 60"
if %M0% EQU 0 exit /b 0
if %M1% EQU 0 exit /b 0
if %DES_REFRESH% GEQ 95 if %DES_REFRESH% LEQ 105 (set "DES_FPS=50" & exit /b 0)
set "AUTO_BEST=0"
for %%K in (1 2 3 4 5) do call :auto_try %%K %DES_REFRESH%
if %AUTO_BEST% EQU 0 for %%K in (1 2 3 4 5) do call :auto_try %%K %R1%
if %AUTO_BEST% GTR 0 set "DES_FPS=%AUTO_BEST%"
exit /b 0
rem :auto_try <k> <refresh>: refresh / k when it divides evenly into 45-75 fps and beats the best so far.
:auto_try
set /a "AT_M=%2 %% %1, AT_N=%2 / %1"
if not %AT_M%==0 exit /b 0
if %AT_N% LSS 45 exit /b 0
if %AT_N% GTR 75 exit /b 0
if %AT_N% GTR %AUTO_BEST% set "AUTO_BEST=%AT_N%"
exit /b 0

:custom_fps
set "N="
set /a "N=%DES_FPS%" 2>nul
if not "%N%"=="%DES_FPS%" goto :bad_fps
if %N% LSS 31 goto :bad_fps
if %N% GTR 240 goto :bad_fps
set "DES_60FPS=1"
set /a "PS3_VBLANK_HZ=N*2"
set /a "PS3_CLOCK_SCALE=(N*100+15)/30"
if %PS3_CLOCK_SCALE% GTR 200 set "PS3_CLOCK_SCALE=200"
if %N% GTR 60 set "DES_MAX_FPS=%N%"
set "LD_PRESENT_PACE=0"
set "LD_PRESENT_INTERVAL=0"
set "FPS_NOTE= (vsync off: %DES_REFRESH% Hz is not a multiple of %N%)"
rem Windows reports fractional refresh rates rounded down (99.98 Hz -> 99), so try one higher too.
set /a "K=DES_REFRESH/N, RMD=DES_REFRESH %% N, K2=(DES_REFRESH+1)/N, RMD2=(DES_REFRESH+1) %% N"
if %K2% GEQ 1 if %RMD2% EQU 0 set "LD_PRESENT_INTERVAL=%K2%"
if %K% GEQ 1 if %RMD% EQU 0 set "LD_PRESENT_INTERVAL=%K%"
if not "%LD_PRESENT_INTERVAL%"=="0" set "K=%LD_PRESENT_INTERVAL%"
if not "%LD_PRESENT_INTERVAL%"=="0" set "FPS_NOTE= (vsync on: every frame shown %K% of your monitor's %DES_REFRESH% Hz refreshes)"
exit /b 0
:bad_fps
echo DES_FPS=%DES_FPS% is not a frame rate this port can run: use 30, 50, 60, unlimited, or a whole
echo number from 31 to 240.
if not defined DES_LAUNCHER pause
exit /b 1

:ds_unc_failed
echo This network folder could not be given a drive letter: "%~dp0"
echo Map the share to a drive letter (Explorer: This PC - Map network drive) and start from there,
echo or keep this folder on a local disk and only your disc image on the network.
if not defined DES_LAUNCHER pause
exit /b 1
