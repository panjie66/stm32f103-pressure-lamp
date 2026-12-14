@echo off
rem =====================================================================
rem  Flash firmware\Project.hex into STM32F103C8 via ST-Link.
rem  Requires st-flash (stlink tools): https://github.com/stlink-org/stlink/releases
rem  Success marker: "Flash written and verified! jolly good!"
rem =====================================================================
setlocal
set "HERE=%~dp0"
set "HEX=%HERE%firmware\Project.hex"

set "STFLASH="
where st-flash >nul 2>nul && set "STFLASH=st-flash"
if not defined STFLASH if exist "%HERE%_tools\stlink\stlink-1.9.0-x86_64-w64-mingw32\bin\st-flash.exe" set "STFLASH=%HERE%_tools\stlink\stlink-1.9.0-x86_64-w64-mingw32\bin\st-flash.exe"

if not defined STFLASH (
  echo [ERROR] st-flash.exe not found.
  echo   Option 1: open MDK\Project.uvprojx in Keil and press F8 to download.
  echo   Option 2: install stlink tools ^(add st-flash to PATH^), then rerun this script.
  pause
  exit /b 1
)
if not exist "%HEX%" (
  echo [ERROR] firmware not found: %HEX%
  pause
  exit /b 1
)

echo Flashing: %HEX%
"%STFLASH%" --reset --format ihex write "%HEX%"
echo.
echo Exit code = %ERRORLEVEL%   ^(0 = success^)
pause
