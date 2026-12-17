@echo off
rem Pulls the newest performance run from the Thor (or any Android device) over USB and packs it into a zip:
rem perf_runs\<run>.zip -- the files, a report and the game's logs. Send that zip.
rem   PULL_THOR_PERF.bat [run name | all]
rem Needs USB debugging on and the device connected. The device's "Record performance log" row on the app's
rem first screen makes the runs. The work is done by android\pull_perf.sh in Git for Windows' bash.
setlocal EnableExtensions
cd /d "%~dp0"
title Demon's Souls - pull the performance run
set "DS_P=%CD%"
set "BASH="
if exist "%ProgramFiles%\Git\bin\bash.exe" set "BASH=%ProgramFiles%\Git\bin\bash.exe"
if not defined BASH if exist "%ProgramFiles(x86)%\Git\bin\bash.exe" set "BASH=%ProgramFiles(x86)%\Git\bin\bash.exe"
if not defined BASH if exist "%LocalAppData%\Programs\Git\bin\bash.exe" set "BASH=%LocalAppData%\Programs\Git\bin\bash.exe"
if not defined BASH for /f "delims=" %%G in ('where git 2^>nul') do if not defined BASH if exist "%%~dpG..\bin\bash.exe" set "BASH=%%~dpG..\bin\bash.exe"
if not defined BASH if exist "deps\portablegit\bin\bash.exe" set "BASH=%CD%\deps\portablegit\bin\bash.exe"
if not defined BASH goto :need_bash
"%BASH%" --login -c "cd \"$(cygpath -u \"$DS_P\")\" && android/pull_perf.sh %*"
if errorlevel 1 goto :failed
echo.
echo Done. Send the zip named above.
if exist "perf_runs" start "" explorer "%CD%\perf_runs"
pause
exit /b 0

:need_bash
echo Git for Windows (its bash runs the script) was not found. Run ANDROID.bat once: it fetches a portable Git.
pause
exit /b 1

:failed
echo.
echo The pull did not finish. Check that the device is connected with USB debugging on, and that the app's
echo "Record performance log" was on for a run. Then run this again.
pause
exit /b 1
