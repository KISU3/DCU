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
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -Command "$ErrorActionPreference='Stop'; $c=$null; $s=$null; $key=$null; $requestSent=$false; function Invoke-ResetReason([string]$hostName,[int]$port,[byte[]]$secret) { $client=$null; $stream=$null; try { $client=New-Object Net.Sockets.TcpClient; $client.ReceiveTimeout=8000; $client.SendTimeout=8000; $client.Connect($hostName,$port); $stream=$client.GetStream(); $writer=New-Object IO.StreamWriter($stream,[Text.Encoding]::ASCII,1024,$true); $writer.NewLine=[char]10; $reader=New-Object IO.StreamReader($stream,[Text.Encoding]::ASCII,$false,1024,$true); $writer.WriteLine('DCU1 HELLO GET_RESET_REASON'); $writer.Flush(); $challenge=$reader.ReadLine(); if($null -eq $challenge){throw 'No challenge received'}; $fields=$challenge.Split(' '); if($fields.Length -ne 4 -or $fields[0] -ne 'DCU1' -or $fields[1] -ne 'CHALLENGE'){throw 'Invalid server challenge'}; $issued=[long]$fields[2]; $nonce=$fields[3]; if($nonce -notmatch '^[0-9a-f]{64}$' -or [Math]::Abs(([DateTimeOffset]::UtcNow.ToUnixTimeSeconds())-$issued) -gt 30){throw 'Expired or malformed challenge'}; $payload=([string]::Join([char]10,@('DCU1','windows-admin',[string]$issued,$nonce,'get_reset_reason')))+[char]10; $h=[Security.Cryptography.HMACSHA256]::new($secret); try{$mac=[BitConverter]::ToString($h.ComputeHash([Text.Encoding]::UTF8.GetBytes($payload))).Replace('-','').ToLowerInvariant()}finally{$h.Dispose()}; $writer.WriteLine('DCU1 AUTH windows-admin '+$mac); $writer.Flush(); $reply=$reader.ReadLine(); if($reply -notmatch '^RESET_REASON [01]$'){throw ('Unexpected resetreason response: '+$reply)}; return [int]$reply.Substring(13) } finally {if($stream){$stream.Dispose()};if($client){$client.Dispose()}} }; try { $port=0; if(-not [int]::TryParse($env:DIAGD_PORT,[ref]$port) -or $port -lt 1 -or $port -gt 65535){throw 'Invalid port'}; Add-Type -AssemblyName System.Security; $raw=[IO.File]::ReadAllBytes($env:DIAGD_SECRET); $key=[Security.Cryptography.ProtectedData]::Unprotect($raw,$null,[Security.Cryptography.DataProtectionScope]::CurrentUser); if($key.Length -ne 32){throw 'Invalid credential length'}; $c=New-Object Net.Sockets.TcpClient; $c.ReceiveTimeout=8000; $c.SendTimeout=8000; $c.Connect($env:DIAGD_HOST,$port); $s=$c.GetStream(); $w=New-Object IO.StreamWriter($s,[Text.Encoding]::ASCII,1024,$true); $w.NewLine=[char]10; $r=New-Object IO.StreamReader($s,[Text.Encoding]::ASCII,$false,1024,$true); $w.WriteLine('DCU1 HELLO'); $w.Flush(); $line=$r.ReadLine(); if($null -eq $line){throw 'No server challenge received'}; $f=$line.Split(' '); if($f.Length -ne 4 -or $f[0] -ne 'DCU1' -or $f[1] -ne 'CHALLENGE'){throw 'Invalid server challenge'}; $issued=[long]$f[2]; $nonce=$f[3]; if($nonce -notmatch '^[0-9a-f]{64}$' -or [Math]::Abs(([DateTimeOffset]::UtcNow.ToUnixTimeSeconds())-$issued) -gt 30){throw 'Expired or malformed challenge'}; $payload=([string]::Join([char]10,@('DCU1','windows-admin',[string]$issued,$nonce,'reboot')))+[char]10; $h=[Security.Cryptography.HMACSHA256]::new($key); try{$mac=[BitConverter]::ToString($h.ComputeHash([Text.Encoding]::UTF8.GetBytes($payload))).Replace('-','').ToLowerInvariant()}finally{$h.Dispose()}; $w.WriteLine('DCU1 AUTH windows-admin '+$mac); $w.Flush(); $requestSent=$true; try{$reply=$r.ReadLine()}catch{$reply=$null}; if($reply -eq 'DRY-RUN'){Write-Host 'Authenticated. Server is DRY-RUN; no reboot performed.'; exit 0} elseif($reply -eq 'REBOOTING'){Write-Host 'Server acknowledged reboot request.'} elseif($null -eq $reply){Write-Warning 'Connection closed after the authenticated reboot request was sent; outcome is pending.'} else {throw ('Reboot request rejected: '+$reply)}; $s.Dispose();$s=$null;$c.Dispose();$c=$null; Write-Host 'Waiting 90 seconds before opening a new authenticated connection...'; Start-Sleep -Seconds 90; $verified=$false; for($attempt=1;$attempt -le 9;$attempt++){ try { $reason=Invoke-ResetReason $env:DIAGD_HOST $port $key; if($reason -eq 1){Write-Host 'Ubuntu RESET_REASON 1'; Write-Host 'Reboot verified successfully.' -ForegroundColor Green; $verified=$true; break}; Write-Warning ('Ubuntu RESET_REASON 0 on verification attempt '+$attempt+'; reboot is not yet verified.') } catch { Write-Warning ('Reset Reason query attempt '+$attempt+' failed: '+$_.Exception.Message) }; if($attempt -lt 9){Start-Sleep -Seconds 15} }; if(-not $verified){throw 'Reboot outcome remains unverified. The reboot request was not resent; run the resetreason query again after the host is ready.'} } catch { if($requestSent){Write-Host ('REBOOT OUTCOME PENDING: '+$_.Exception.Message) -ForegroundColor Yellow}else{Write-Host ('ERROR: '+$_.Exception.Message) -ForegroundColor Red}; exit 1 } finally {if($s){$s.Dispose()};if($c){$c.Dispose()};if($key){[Array]::Clear($key,0,$key.Length)}}"
set "RC=%ERRORLEVEL%"
pause
exit /b %RC%
