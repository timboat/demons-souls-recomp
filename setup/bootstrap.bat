@echo off
rem The head of SETUP.bat without a console: DemonsSoulsLauncher.exe's Install page runs this hidden, then
rem setup\steps.py. It makes sure Python 3.10+, Git and the .venv with setup\requirements.txt are there (portable copies
rem in deps\, nothing is installed), asks nothing, never pauses, and tells the launcher what it does with '@@' lines
rem (setup\progress.py): '@@progress boot -1 text', and '@@error boot 1 text' before it exits with 1.
rem SETUP.bat is untouched: the console way still works the same.
setlocal EnableExtensions
set "PYTHONUTF8=1"
if "%~d0"=="\\" (
  echo @@error boot 1 This folder is on a network path ^(\\server\share^): the build tools cannot use it. Move the folder to a local drive.
  exit /b 1
)
cd /d "%~dp0.."
set "KIT=%CD%"
rem CMake treats [ ] in a path as a wildcard and cmd breaks on &: say so here, as SETUP.bat does
set "DS_P=%CD%"
if not "%DS_P:[=%"=="%DS_P%" goto :bad_path
if not "%DS_P:]=%"=="%DS_P%" goto :bad_path
if not "%DS_P:&=%"=="%DS_P%" goto :bad_path

if not exist "deps" mkdir "deps"
echo @@progress boot -1 Looking for Python
set "PY="
if defined DS_TEST_NO_PYTHON goto :portable_python
where py >nul 2>nul && py -3 -c "import sys; sys.exit(0 if sys.version_info >= (3, 10) else 1)" >nul 2>nul && set "PY=py -3"
if not defined PY (
  where python >nul 2>nul && python -c "import sys; sys.exit(0 if sys.version_info >= (3, 10) else 1)" >nul 2>nul && set "PY=python"
)
:portable_python
if not defined PY if not exist "deps\python\tools\python.exe" (
  echo @@progress boot -1 Getting Python 3.13 ^(15 MB, portable, from python.org^)
  call "%KIT%\setup\get_python.bat"
)
if not defined PY if exist "deps\python\tools\python.exe" set "PY=deps\python\tools\python.exe"
if not defined PY (
  echo @@error boot 1 Python 3.10 or newer is needed and the portable one could not be downloaded: check the internet connection, or install Python from python.org.
  exit /b 1
)
if defined DS_TEST_NO_GIT goto :portable_git
where git >nul 2>nul && goto :have_git
:portable_git
if not exist "deps\mingit\cmd\git.exe" (
  echo @@progress boot -1 Getting Git ^(MinGit, 40 MB, portable^)
  call :get_git
)
if not exist "deps\mingit\cmd\git.exe" (
  echo @@error boot 1 Git is needed and the portable one could not be downloaded: check the internet connection.
  exit /b 1
)
set "PATH=%CD%\deps\mingit\cmd;%PATH%"
:have_git

rem The Python that made .venv may have been removed or upgraded since: make it again
if exist ".venv\Scripts\python.exe" (
  ".venv\Scripts\python.exe" -c "" >nul 2>nul || (
    echo The Python that made .venv is no longer installed: making it again
    rmdir /s /q ".venv"
  )
)
if not exist ".venv\Scripts\python.exe" (
  echo @@progress boot -1 Creating the Python environment
  %PY% -m venv .venv || goto :failed
)
echo @@progress boot -1 Installing the Python packages ^(45 MB, once^)
".venv\Scripts\python.exe" -m pip install --disable-pip-version-check -q -r setup\requirements.txt || goto :failed
echo @@progress boot 100 Python, Git and the packages are ready
exit /b 0

:get_git
pushd "%SystemRoot%"
set "DS_FETCH=%KIT%\setup\fetch.ps1"
set "DS_DEST=%KIT%\deps\mingit"
powershell -NoProfile -ExecutionPolicy Bypass -Command "& ([scriptblock]::Create([IO.File]::ReadAllText($env:DS_FETCH))) -Url 'https://github.com/git-for-windows/git/releases/download/v2.56.0.windows.4/MinGit-2.56.0.4-64-bit.zip' -Sha256 e3bf78351fe777fba47ddee5950082f8a98bb0f02604fdc7ba3ee2cb68ffa877 -Dest $env:DS_DEST -Name 'MinGit 2.56.0.4'; exit $LASTEXITCODE"
popd
exit /b 0

:failed
echo @@error boot 1 The Python environment could not be set up: check the internet connection, then press Retry. The log has the details.
exit /b 1

:bad_path
echo @@error boot 1 This folder's path has a [ ] or ^& in it, which the build tools cannot handle: %CD%. Move or rename the folder ^(for example C:\Games\DemonsSouls^).
exit /b 1
