@echo off
rem Runs the Claude connector of the installed Media Suite (MediaSuiteMcp.exe) on this stdio.
rem Media Suite 1.7.0 and later records its location when it opens.
setlocal
set "app="
for /f "tokens=2,*" %%a in ('reg query "HKCU\Software\MediaSuite\Claude" /v Application 2^>nul ^| findstr /c:"REG_SZ"') do set "app=%%b"
if not defined app (
    echo Media Suite 1.7.0 or later was not found. Install it from https://github.com/victorhmrod/MediaSuite/releases and open it once. 1>&2
    exit /b 1
)
for %%p in ("%app%") do set "connector=%%~dppMediaSuiteMcp.exe"
if not exist "%connector%" (
    echo The Claude connector was not found next to "%app%". Reinstall Media Suite 1.7.0 or later. 1>&2
    exit /b 1
)
"%connector%"
