@echo off
rem Tailscale (userspace networking) + Win32-OpenSSH on Windows Vista x64 via VxKex.
rem Run from an elevated command prompt. See README.md for the prerequisites.
rem   Setup-TailscaleSSH.cmd [path\to\public_key.pub]
setlocal EnableExtensions
set "HERE=%~dp0"
set "TSDIR=C:\Tailscale"
set "SSHDIR=C:\OpenSSH"
set "SSHDATA=%ProgramData%\ssh"
rem VxKex may be installed in Program Files; use the registered KexDir.
set "KEXDIR="
for /f "tokens=2,*" %%A in ('reg query "HKLM\SOFTWARE\VXsoft\VxKex" /v KexDir 2^>nul ^| find "KexDir"') do set "KEXDIR=%%B"
if not defined KEXDIR set "KEXDIR=C:\VxKex"
set "KEXCFG=%KEXDIR%\KexCfg.exe"

net session >nul 2>&1 || (echo [!] Run this script from an elevated command prompt.& exit /b 1)
if not exist "%KEXCFG%" (echo [!] VxKex is not installed: %KEXCFG% not found.& exit /b 1)
if not exist "%KEXDIR%\VistaRunCon.exe" (echo [!] %KEXDIR%\VistaRunCon.exe not found. Install VxKex Vista 2.0.1 or later.& exit /b 1)
for %%F in (tailscale.exe tailscaled.exe) do if not exist "%TSDIR%\%%F" (echo [!] %TSDIR%\%%F not found.& exit /b 1)
for %%F in (sshd.exe sshd-session.exe sshd-auth.exe ssh-keygen.exe ssh-shellhost.exe sftp-server.exe) do if not exist "%SSHDIR%\%%F" (echo [!] %SSHDIR%\%%F not found.& exit /b 1)

echo [1/6] Enabling VxKex for Tailscale and OpenSSH
for %%F in ("%TSDIR%\tailscale.exe" "%TSDIR%\tailscaled.exe" "%SSHDIR%\sshd.exe" "%SSHDIR%\sshd-session.exe" "%SSHDIR%\sshd-auth.exe" "%SSHDIR%\ssh-keygen.exe" "%SSHDIR%\ssh-shellhost.exe" "%SSHDIR%\sftp-server.exe" "%SSHDIR%\ssh.exe" "%SSHDIR%\ssh-add.exe" "%SSHDIR%\ssh-agent.exe" "%SSHDIR%\scp.exe" "%SSHDIR%\sftp.exe") do (
    if exist "%%~F" "%KEXCFG%" /EXE:"%%~F" /ENABLE:1 >nul || echo [!] KexCfg failed for %%~F
)

echo [2/6] Installing the tailscaled boot task (SYSTEM, userspace networking)
copy /y "%HERE%tailscaled-run.cmd" "%TSDIR%\tailscaled-run.cmd" >nul || exit /b 1
schtasks /create /f /tn Tailscaled /sc onstart /ru SYSTEM /rl HIGHEST /tr "%TSDIR%\tailscaled-run.cmd" >nul || exit /b 1

echo [3/6] Adding %SSHDIR% to the system PATH
reg query "HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Environment" /v Path | find /i "%SSHDIR%" >nul
if errorlevel 1 (
    for /f "tokens=2,*" %%a in ('reg query "HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Environment" /v Path ^| find /i "Path"') do (
        reg add "HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Environment" /v Path /t REG_EXPAND_SZ /d "%%b;%SSHDIR%" /f >nul
    )
)
rem ssh-shellhost cannot render DBCS (cp932 etc.) console cells on Vista; use cp437 in SSH sessions only.
reg query "HKLM\SOFTWARE\Microsoft\Command Processor" /v AutoRun >nul 2>&1
if errorlevel 1 (
    reg add "HKLM\SOFTWARE\Microsoft\Command Processor" /v AutoRun /t REG_SZ /d "if defined SSH_CLIENT chcp 437 >nul" /f >nul
) else (
    echo [i] Command Processor AutoRun already set; add "if defined SSH_CLIENT chcp 437 >nul" manually if SSH sessions show garbage.
)

echo [4/6] Creating host keys and sshd_config in %SSHDATA%
if not exist "%SSHDATA%" mkdir "%SSHDATA%"
if not exist "%SSHDATA%\logs" mkdir "%SSHDATA%\logs"
if not exist "%SSHDATA%\sshd_config" copy /y "%HERE%sshd_config" "%SSHDATA%\sshd_config" >nul
"%SSHDIR%\ssh-keygen.exe" -A >nul
if not "%~1"=="" type "%~1" >> "%SSHDATA%\administrators_authorized_keys"
rem sshd refuses keys readable by others or not owned by Administrators/SYSTEM.
for %%F in ("%SSHDATA%\ssh_host_*_key" "%SSHDATA%\administrators_authorized_keys") do (
    if exist "%%~F" (
        icacls "%%~F" /inheritance:r /grant "*S-1-5-18:F" /grant "*S-1-5-32-544:F" >nul
        icacls "%%~F" /setowner "*S-1-5-32-544" >nul
    )
)

echo [5/6] Registering the sshd service (127.0.0.1:22, reachable through Tailscale)
sc query sshd >nul 2>&1 || sc create sshd binPath= "%SSHDIR%\sshd.exe" start= auto DisplayName= "OpenSSH SSH Server" >nul
sc config sshd start= auto >nul

echo [6/6] Starting tailscaled and sshd
schtasks /run /tn Tailscaled >nul
sc start sshd >nul 2>&1

echo.
echo Done. Next steps:
echo   1. Log in:  "%TSDIR%\tailscale.exe" up --unattended --hostname=%COMPUTERNAME%
echo      (open the printed URL on any device and approve the machine)
echo   2. From another tailnet device:  ssh Administrator@^<tailnet IP shown by "tailscale ip -4"^>
echo   3. Reboot once so that services pick up the new PATH.
endlocal
