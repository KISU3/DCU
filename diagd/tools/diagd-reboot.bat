@echo off
setlocal
title DCU diagd authenticated reboot
set /p "DIAGD_HOST=Ubuntu host: "
if not defined DIAGD_HOST (
 echo Host required.
 exit /b 1
)
set "DIAGD_PORT=47000"
set /p "DIAGD_PORT=TCP port [47000]: "
if not defined DIAGD_PORT set "DIAGD_PORT=47000"
set "DIAGD_SECRET=%LOCALAPPDATA%\DCU\diagd.key.dpapi"
if not exist "%DIAGD_SECRET%" (
 echo Credential missing. Run diagd-register.bat first.
 pause
 exit /b 2
)
echo Target: %DIAGD_HOST%:%DIAGD_PORT%
echo This request may reboot the entire Ubuntu system.
set /p "CONFIRM=Type REBOOT to continue: "
if /i not "%CONFIRM%"=="REBOOT" (
 echo Cancelled.
 exit /b 0
)
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -Command "$ErrorActionPreference='Stop'; $c=$null; $s=$null; try { $p=0; if(-not [int]::TryParse($env:DIAGD_PORT,[ref]$p) -or $p -lt 1 -or $p -gt 65535){throw 'Invalid port'}; Add-Type -AssemblyName System.Security; $raw=[IO.File]::ReadAllBytes($env:DIAGD_SECRET); $key=[Security.Cryptography.ProtectedData]::Unprotect($raw,$null,[Security.Cryptography.DataProtectionScope]::CurrentUser); if($key.Length -ne 32){throw 'Invalid credential length'}; $c=New-Object Net.Sockets.TcpClient; $c.ReceiveTimeout=8000; $c.SendTimeout=8000; $c.Connect($env:DIAGD_HOST,$p); $s=$c.GetStream(); $w=New-Object IO.StreamWriter($s,[Text.Encoding]::ASCII,1024,$true); $w.NewLine=[char]10; $w.WriteLine('DCU1 HELLO'); $w.Flush(); $r=New-Object IO.StreamReader($s,[Text.Encoding]::ASCII,$false,1024,$true); $line=$r.ReadLine(); $f=$line.Split(' '); if($f.Length -ne 4 -or $f[0] -ne 'DCU1' -or $f[1] -ne 'CHALLENGE'){throw 'Invalid server challenge'}; $issued=[long]$f[2]; $nonce=$f[3]; if($nonce -notmatch '^[0-9a-f]{64}$' -or [Math]::Abs(([DateTimeOffset]::UtcNow.ToUnixTimeSeconds())-$issued) -gt 30){throw 'Expired or malformed challenge'}; $payload=([string]::Join([char]10,@('DCU1','windows-admin',[string]$issued,$nonce,'reboot')))+[char]10; $h=[Security.Cryptography.HMACSHA256]::new($key); try{$mac=[BitConverter]::ToString($h.ComputeHash([Text.Encoding]::UTF8.GetBytes($payload))).Replace('-','').ToLowerInvariant()}finally{$h.Dispose();[Array]::Clear($key,0,$key.Length)}; $w.WriteLine('DCU1 AUTH windows-admin '+$mac); $w.Flush(); $reply=$r.ReadLine(); Write-Host ('Server: '+$reply); if($reply -eq 'DRY-RUN'){Write-Host 'Authenticated. No reboot performed.'} elseif($reply -eq 'REBOOTING'){Write-Warning 'Reboot request accepted.'} else {throw ('Request rejected: '+$reply)} } catch {Write-Host ('ERROR: '+$_.Exception.Message) -ForegroundColor Red; exit 1} finally {if($s){$s.Dispose()};if($c){$c.Dispose()}}"
set "RC=%ERRORLEVEL%"
pause
exit /b %RC%
