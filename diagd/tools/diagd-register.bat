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
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -Command "$ErrorActionPreference='Stop'; if($env:DIAGD_SSH -notmatch '^[A-Za-z0-9_.-]+@[A-Za-z0-9.-]+$'){throw 'SSH target must be user@host'}; Add-Type -AssemblyName System.Security; $dir=Split-Path -Parent $env:DIAGD_SECRET; [IO.Directory]::CreateDirectory($dir)|Out-Null; $key=New-Object byte[] 32; $rng=[Security.Cryptography.RandomNumberGenerator]::Create(); $rng.GetBytes($key); $rng.Dispose(); $psi=New-Object Diagnostics.ProcessStartInfo; $psi.FileName='ssh.exe'; $psi.Arguments='-T '+$env:DIAGD_SSH+' sudo /usr/local/sbin/dcu-diagd-set-secret'; $psi.UseShellExecute=$false; $psi.RedirectStandardInput=$true; $psi.RedirectStandardOutput=$true; $psi.RedirectStandardError=$true; $proc=[Diagnostics.Process]::Start($psi); $proc.StandardInput.BaseStream.Write($key,0,$key.Length); $proc.StandardInput.Close(); $stdout=$proc.StandardOutput.ReadToEnd(); $stderr=$proc.StandardError.ReadToEnd(); $proc.WaitForExit(); if($proc.ExitCode -ne 0){[Array]::Clear($key,0,$key.Length); throw ('Ubuntu registration failed: '+$stderr)}; $protected=[Security.Cryptography.ProtectedData]::Protect($key,$null,[Security.Cryptography.DataProtectionScope]::CurrentUser); $tmp=$env:DIAGD_SECRET+'.tmp'; [IO.File]::WriteAllBytes($tmp,$protected); Move-Item -Force $tmp $env:DIAGD_SECRET; [Array]::Clear($key,0,$key.Length); Write-Host 'Credential registered and DPAPI-protected for this Windows user.'; Write-Host $stdout"
set "RC=%ERRORLEVEL%"
pause
exit /b %RC%
