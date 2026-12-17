@echo off
rem Runs tailscaled (userspace networking) in a restart loop. Started at boot by the "Tailscaled" scheduled task as SYSTEM.
setlocal
set "TSDIR=%~dp0"
set "STATEDIR=%ProgramData%\Tailscale"
if not exist "%STATEDIR%" mkdir "%STATEDIR%"
:loop
"%TSDIR%tailscaled.exe" --tun=userspace-networking --statedir="%STATEDIR%" > "%STATEDIR%\tailscaled-console.log" 2>&1
ping -n 6 127.0.0.1 >nul
goto loop
