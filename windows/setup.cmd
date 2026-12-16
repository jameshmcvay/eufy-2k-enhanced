@echo off
rem Sets up the tools eufyctl needs in one private folder. No administrator rights.
rem Usage: windows\setup.cmd [folder]   (default: %LOCALAPPDATA%\eufyctl\msys64)
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0setup.ps1" %*
exit /b %ERRORLEVEL%
