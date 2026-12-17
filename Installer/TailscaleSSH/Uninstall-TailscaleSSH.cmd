@echo off
rem Removes the boot task, the sshd service and the VxKex settings created by Setup-TailscaleSSH.cmd.
rem Tailscale state (%ProgramData%\Tailscale), host keys (%ProgramData%\ssh) and the binaries are kept.
setlocal
net session >nul 2>&1 || (echo [!] Run this script from an elevated command prompt.& exit /b 1)
set "KEXDIR="
for /f "tokens=2,*" %%A in ('reg query "HKLM\SOFTWARE\VXsoft\VxKex" /v KexDir 2^>nul ^| find "KexDir"') do set "KEXDIR=%%B"
if not defined KEXDIR set "KEXDIR=C:\VxKex"
sc stop sshd >nul 2>&1
sc delete sshd >nul 2>&1
schtasks /delete /f /tn Tailscaled >nul 2>&1
taskkill /f /im tailscaled.exe >nul 2>&1
for %%F in (C:\Tailscale\tailscale.exe C:\Tailscale\tailscaled.exe C:\OpenSSH\sshd.exe C:\OpenSSH\sshd-session.exe C:\OpenSSH\sshd-auth.exe C:\OpenSSH\ssh-keygen.exe C:\OpenSSH\ssh-shellhost.exe C:\OpenSSH\sftp-server.exe C:\OpenSSH\ssh.exe C:\OpenSSH\ssh-add.exe C:\OpenSSH\ssh-agent.exe C:\OpenSSH\scp.exe C:\OpenSSH\sftp.exe) do (
    if exist "%%F" "%KEXDIR%\KexCfg.exe" /EXE:"%%F" /ENABLE:0 >nul
)
reg query "HKLM\SOFTWARE\Microsoft\Command Processor" /v AutoRun 2>nul | find "SSH_CLIENT" >nul && reg delete "HKLM\SOFTWARE\Microsoft\Command Processor" /v AutoRun /f >nul
echo Removed. C:\OpenSSH is still on the system PATH; remove it manually if needed.
endlocal
