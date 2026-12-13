@echo off
setlocal
title DCU diagd LAN reboot client

echo ==========================================
echo   DCU diagd - Ubuntu system reboot request
echo ==========================================
echo WARNING: This may reboot the entire remote Ubuntu system.
echo Only use this on your trusted private LAN.
echo.

set "DIAGD_HOST=192.168.45.222"
set /p "DIAGD_HOST_INPUT=Ubuntu IPv4 address [%DIAGD_HOST%]: "
if not "%DIAGD_HOST_INPUT%"=="" set "DIAGD_HOST=%DIAGD_HOST_INPUT%"

set "DIAGD_PORT=47000"
set /p "DIAGD_PORT_INPUT=TCP port [%DIAGD_PORT%]: "
if not "%DIAGD_PORT_INPUT%"=="" set "DIAGD_PORT=%DIAGD_PORT_INPUT%"

echo.
echo Target: %DIAGD_HOST%:%DIAGD_PORT%
echo Allowed Windows client address configured on Ubuntu: 192.168.45.156
echo Command: ASCII 0 (full system reboot request)
echo.
set "DIAGD_CONFIRM="
set /p "DIAGD_CONFIRM=Type REBOOT to send the command: "
if /i not "%DIAGD_CONFIRM%"=="REBOOT" (
    echo Cancelled. No command was sent.
    pause
    exit /b 0
)

rem Send exactly one ASCII '0' byte, then half-close the TCP send direction.
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -Command "$ErrorActionPreference='Stop'; $client=$null; $stream=$null; try { $port=0; if (-not [int]::TryParse($env:DIAGD_PORT,[ref]$port) -or $port -lt 1 -or $port -gt 65535) { throw ('Invalid TCP port: '+$env:DIAGD_PORT) }; Write-Host ('[INFO] Connecting to {0}:{1} ...' -f $env:DIAGD_HOST,$port); $client=[System.Net.Sockets.TcpClient]::new(); $client.ReceiveTimeout=5000; $client.SendTimeout=5000; $client.Connect($env:DIAGD_HOST,$port); $stream=$client.GetStream(); $command=[byte[]](0x30); $stream.Write($command,0,1); $stream.Flush(); $client.Client.Shutdown([System.Net.Sockets.SocketShutdown]::Send); $buffer=New-Object byte[] 256; $response=New-Object System.IO.MemoryStream; while (($count=$stream.Read($buffer,0,$buffer.Length)) -gt 0) { $response.Write($buffer,0,$count); if ($response.Length -gt 1024) { throw 'Response exceeded the 1024-byte safety limit.' } }; $reply=[System.Text.Encoding]::ASCII.GetString($response.ToArray()).Trim(); Write-Host ('[INFO] diagd response: '+$reply); switch ($reply) { 'DRY-RUN' { Write-Host '[OK] Request accepted in dry-run mode. No reboot was performed.'; exit 0 } 'REBOOTING' { Write-Warning 'diagd accepted the reboot request. The remote system may now restart.'; exit 0 } 'INVALID' { throw 'diagd rejected the command format.' } 'REJECTED' { throw 'diagd rejected the client or reboot request.' } default { throw ('Unexpected or empty response from diagd: '+$reply) } } } catch { Write-Host ('[ERROR] '+$_.Exception.Message) -ForegroundColor Red; exit 1 } finally { if ($stream) { $stream.Dispose() }; if ($client) { $client.Dispose() } }";
set "RESULT=%ERRORLEVEL%"
echo.
if not "%RESULT%"=="0" echo [ERROR] Request failed. Check the message above.
pause
exit /b %RESULT%
