@echo off
rem Double-click to open this project in Keil uVision5.
setlocal
set "PROJ=%~dp0MDK\Project.uvprojx"

set "UV4="
for %%P in ("C:\Keil_v5\UV4\UV4.exe" "C:\Keil\UV4\UV4.exe" "D:\Keil_v5\UV4\UV4.exe" "D:\Keil\UV4\UV4.exe") do if exist %%P set "UV4=%%~P"

if not defined UV4 (
  echo [ERROR] Keil UV4.exe not found in common paths.
  echo Please open this file manually with Keil:
  echo   %PROJ%
  pause
  exit /b 1
)

start "" "%UV4%" "%PROJ%"
