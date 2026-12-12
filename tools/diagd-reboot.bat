@echo off
setlocal
title DCU diagd reboot client

echo ==========================================
echo   DCU diagd - Ubuntu system reboot request
echo ==========================================
echo WARNING: This may reboot the entire remote Ubuntu system.
echo.

set /p "DIAGD_HOST=Enter Ubuntu host IPv4 address or hostname: "
if not defined DIAGD_HOST (
    echo [ERROR] Host is required.
    exit /b 1
)

set "DIAGD_PORT=47000"
set /p "DIAGD_PORT_INPUT=TCP port [47000]: "
if not "%DIAGD_PORT_INPUT%"=="" set "DIAGD_PORT=%DIAGD_PORT_INPUT%"

echo.
echo Target: %DIAGD_HOST%:%DIAGD_PORT%
echo Command: ASCII 0 (full system reboot request)
echo.
set "DIAGD_CONFIRM="
set /p "DIAGD_CONFIRM=Type REBOOT to send the command: "
if /i not "%DIAGD_CONFIRM%"=="REBOOT" (
    echo Cancelled. No command was sent.
    exit /b 0
)

powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0diagd-reboot.ps1" -HostName "%DIAGD_HOST%" -Port "%DIAGD_PORT%"
set "RESULT=%ERRORLEVEL%"
echo.
if not "%RESULT%"=="0" echo [ERROR] Request failed. See message above.
pause
exit /b %RESULT%
