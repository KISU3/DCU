@echo off
setlocal
title DCU diagd authenticated reboot client

echo ==========================================
echo   DCU diagd - Authenticated Ubuntu reboot
echo ==========================================
echo WARNING: This requests a full reboot of the remote Ubuntu system.
echo The request requires a local key file and an explicit confirmation.
echo.

set /p "DIAGD_HOST=Enter Ubuntu host IPv4 address or hostname: "
if not defined DIAGD_HOST (
    echo [ERROR] Host is required.
    pause
    exit /b 1
)

set "DIAGD_PORT=47000"
set /p "DIAGD_PORT_INPUT=TCP port [47000]: "
if not "%DIAGD_PORT_INPUT%"=="" set "DIAGD_PORT=%DIAGD_PORT_INPUT%"
set "DIAGD_KEY_FILE=%~dp0diagd.key"

if not exist "%DIAGD_KEY_FILE%" (
    echo [ERROR] Missing key file: "%DIAGD_KEY_FILE%"
    echo Provision the same 32-byte secret on Windows and Ubuntu.
    pause
    exit /b 1
)

echo.
echo Target: %DIAGD_HOST%:%DIAGD_PORT%
echo Protocol: HMAC-SHA256 challenge-response
echo.
set "DIAGD_CONFIRM="
set /p "DIAGD_CONFIRM=Type REBOOT to continue: "
if /i not "%DIAGD_CONFIRM%"=="REBOOT" (
    echo Cancelled. No command was sent.
    pause
    exit /b 0
)

rem PowerShell is inline; no PS1 sidecar is required.
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -Command "$ErrorActionPreference='Stop'; $client=$null; $stream=$null; $hmac=$null; function Read-Line($s) { $bytes=New-Object 'System.Collections.Generic.List[byte]'; while ($bytes.Count -lt 256) { $v=$s.ReadByte(); if ($v -lt 0) { throw 'Connection closed while reading response.' }; if ($v -eq 10) { return [Text.Encoding]::ASCII.GetString($bytes.ToArray()).TrimEnd([char]13) }; $bytes.Add([byte]$v) }; throw 'Protocol line exceeded limit.' }; try { $port=0; if (-not [int]::TryParse($env:DIAGD_PORT,[ref]$port) -or $port -lt 1 -or $port -gt 65535) { throw ('Invalid TCP port: '+$env:DIAGD_PORT) }; $keyText=(Get-Content -LiteralPath $env:DIAGD_KEY_FILE -Raw).Trim(); if ($keyText -notmatch '^[0-9a-fA-F]{64}$') { throw 'Key file must contain exactly 64 hexadecimal characters.' }; $keyBytes=New-Object byte[] 32; for ($i=0; $i -lt 32; $i++) { $keyBytes[$i]=[Convert]::ToByte($keyText.Substring($i*2,2),16) }; Write-Host ('[INFO] Connecting to {0}:{1} ...' -f $env:DIAGD_HOST,$port); $client=[System.Net.Sockets.TcpClient]::new(); $client.ReceiveTimeout=5000; $client.SendTimeout=5000; $client.Connect($env:DIAGD_HOST,$port); $stream=$client.GetStream(); $challenge=Read-Line $stream; if ($challenge -notmatch '^CHALLENGE ([0-9a-f]{64})$') { throw ('Unexpected challenge: '+$challenge) }; $nonce=$Matches[1]; $hmac=[System.Security.Cryptography.HMACSHA256]::new($keyBytes); $message=[Text.Encoding]::ASCII.GetBytes(('DCU-REBOOT-V1'+[char]10+$nonce)); $macBytes=$hmac.ComputeHash($message); $mac=([BitConverter]::ToString($macBytes)).Replace('-','').ToLowerInvariant(); $request=[Text.Encoding]::ASCII.GetBytes(('REBOOT '+$mac+[char]10)); $stream.Write($request,0,$request.Length); $stream.Flush(); $client.Client.Shutdown([System.Net.Sockets.SocketShutdown]::Send); $reply=Read-Line $stream; Write-Host ('[INFO] diagd response: '+$reply); switch ($reply) { 'AUTHENTICATED-DRY-RUN' { Write-Host '[OK] Authentication succeeded; dry-run only. No reboot was performed.'; exit 0 } 'REBOOTING' { Write-Warning 'Authenticated reboot request accepted. Ubuntu may now restart.'; exit 0 } 'HELPER-FAILED' { throw 'Authentication succeeded, but the Ubuntu reboot helper failed.' } 'REJECTED' { throw 'Server rejected the client or HMAC authentication.' } default { throw ('Unexpected response: '+$reply) } } } catch { Write-Host ('[ERROR] '+$_.Exception.Message) -ForegroundColor Red; exit 1 } finally { if ($hmac) { $hmac.Dispose() }; if ($stream) { $stream.Dispose() }; if ($client) { $client.Dispose() } }";
set "RESULT=%ERRORLEVEL%"
echo.
if not "%RESULT%"=="0" echo [ERROR] Request failed. Check the message above.
pause
exit /b %RESULT%
