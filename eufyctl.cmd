@echo off
setlocal
set "EUFY_MSYS=%LOCALAPPDATA%\eufyctl\msys64"
if exist "%~dp0windows\location.txt" set /p EUFY_MSYS=<"%~dp0windows\location.txt"
if not exist "%EUFY_MSYS%\usr\bin\python3.exe" (
    echo The tools are not set up yet. Run windows\setup.cmd first.
    exit /b 1
)
rem Arguments are passed on as typed: no wildcards, no path translation.
set "MSYS=noglob winsymlinks:sys"
set "LANG=C.UTF-8"
set "LC_ALL="
set "BASH_ENV="
"%EUFY_MSYS%\usr\bin\bash.exe" --noprofile --norc "%~dp0windows\eufyctl.sh" %*
exit /b %ERRORLEVEL%
