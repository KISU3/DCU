@echo off
setlocal
title DCU diagd credential registration
echo One-time registration. Ubuntu administrator authorization is required.
set /p "DIAGD_SSH=Ubuntu SSH target (user@host): "
if not defined DIAGD_SSH (
 echo SSH target required.
 exit /b 1
)
set "DIAGD_SECRET=%LOCALAPPDATA%\DCU\diagd.key.dpapi"
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -Command "$ErrorActionPreference='Stop'; if($env:DIAGD_SSH -notmatch '^[A-Za-z0-9_.-]+@[A-Za-z0-9.-]+$'){throw 'SSH target must be user@host'}; Add-Type -AssemblyName System.Security; $dir=Split-Path -Parent $env:DIAGD_SECRET; [IO.Directory]::CreateDirectory($dir)|Out-Null; $key=New-Object byte[] 32; $rng=[Security.Cryptography.RandomNumberGenerator]::Create(); $rng.GetBytes($key); $rng.Dispose(); $tmp=[IO.Path]::GetTempFileName(); try { [IO.File]::WriteAllBytes($tmp,$key); $remote=$env:DIAGD_SSH+':.ssh/.dcu-diagd-key-upload'; $scp=New-Object Diagnostics.ProcessStartInfo; $scp.FileName='scp.exe'; $scp.Arguments='-q '+([char]34)+$tmp+([char]34)+' '+$remote; $scp.UseShellExecute=$true; $p=[Diagnostics.Process]::Start($scp); $p.WaitForExit(); if($p.ExitCode -ne 0){throw 'SCP upload failed'}; $ssh=New-Object Diagnostics.ProcessStartInfo; $ssh.FileName='ssh.exe'; $ssh.Arguments='-t '+$env:DIAGD_SSH+' \"chmod 600 ~/.ssh/.dcu-diagd-key-upload && sudo /usr/local/sbin/dcu-diagd-set-secret < ~/.ssh/.dcu-diagd-key-upload; rc=$?; rm -f ~/.ssh/.dcu-diagd-key-upload; exit $rc\"'; $ssh.UseShellExecute=$true; $p=[Diagnostics.Process]::Start($ssh); $p.WaitForExit(); if($p.ExitCode -ne 0){throw 'Ubuntu secret installation failed'}; $protected=[Security.Cryptography.ProtectedData]::Protect($key,$null,[Security.Cryptography.DataProtectionScope]::CurrentUser); $dest=$env:DIAGD_SECRET+'.tmp'; [IO.File]::WriteAllBytes($dest,$protected); Move-Item -Force $dest $env:DIAGD_SECRET; Write-Host 'Credential registered and DPAPI-protected for this Windows user.' } finally { [Array]::Clear($key,0,$key.Length); Remove-Item -Force -ErrorAction SilentlyContinue $tmp }"
set "RC=%ERRORLEVEL%"
pause
exit /b %RC%
