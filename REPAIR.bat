@echo off
rem Checks the game files against what the setup recorded from your disc image, and replaces only the missing
rem or damaged ones. Saves, mods and texture packs are not touched.
rem   REPAIR.bat                    quick check, then asks
rem   REPAIR.bat image.iso          with this disc image (or drag it onto this file)
rem   REPAIR.bat check --full       report only, comparing the content of every file
rem   REPAIR.bat repair --full      repair, comparing the content of every file
setlocal EnableExtensions
set "PYTHONUTF8=1"
pushd "%~dp0" || goto :failed
if not exist ".venv\Scripts\python.exe" (
  echo Run SETUP.bat first: the Python environment it makes is not there.
  goto :failed
)
".venv\Scripts\python.exe" setup\repair.py %*
set "DS_RC=%errorlevel%"
popd
if not defined DS_NO_PAUSE pause
exit /b %DS_RC%
:failed
if not defined DS_NO_PAUSE pause
exit /b 1
