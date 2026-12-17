# TailscaleSSH: Tailscale + Win32-OpenSSH on Windows Vista x64

This optional companion makes an NT 6.0 x64 machine reachable over SSH
through its Tailscale (tailnet) IP. Neither third-party program is modified or
bundled. VxKex starts them and supplies the NT 6.1 behavior they rely on.

## Verified target

- Windows Vista Ultimate x64 SP2 (6.0.6003, Japanese), VMware.
- Tailscale 1.42.0 (Go 1.20.3), from the official `tailscale-setup-1.42.0.exe`.
  Uses `tailscale.exe` and `tailscaled.exe`. wintun is not used.
- Win32-OpenSSH 10.4.0.0p1-Preview, `OpenSSH-Win64.zip`.

## How it works

- `tailscaled --tun=userspace-networking` runs as SYSTEM from the `Tailscaled`
  boot task. Inbound tailnet TCP is forwarded to `127.0.0.1`, so `sshd` listens
  on loopback only and is not exposed on the LAN.
- Both programs declare PE subsystem 6.1. KexCfg configures them to start
  through `VistaRunCon.exe`, the console variant of VistaRun.
- The VxKex fixes these programs need:
  - **KexDll**: disconnects go-winio's placeholder named-pipe instance, which
    NT 6.0 leaves listening (Tailscale LocalAPI).
  - **KxCryp**: `CryptStringToBinary` ignores `CRYPT_STRING_STRICT`, which
    sshd-session needs.
  - **KxAdvapi**: `CreateProcessAsUser` accepts impersonation tokens, which
    the sshd user session needs.

## Install

1. Install VxKex with `VxKexSetup.exe`.
2. Put `tailscale.exe` and `tailscaled.exe` in `C:\Tailscale\`. They are named
   `ClientCmd` and `Service` inside the installer's `amd64.msi`.
3. Extract `OpenSSH-Win64.zip` into `C:\OpenSSH\`.
4. From an elevated prompt, run
   `"%KEXDIR%\TailscaleSSH\Setup-TailscaleSSH.cmd" C:\path\to\your_key.pub`,
   where `%KEXDIR%` is the install folder (default `C:\Program Files\VxKex`).
5. Run `C:\Tailscale\tailscale.exe up --unattended`, approve the login URL,
   then reboot once.
6. Connect with `ssh Administrator@<tailscale ip -4>`. sftp also works; use
   `/C:/...` paths.

`Uninstall-TailscaleSSH.cmd` removes the task, the service and the VxKex
settings. It keeps the binaries, the Tailscale state and the host keys.

## Known limits

- Interactive shells (`ssh-shellhost`) cannot render DBCS console cells on
  NT 6.0. The setup sets a cmd `AutoRun` that switches SSH sessions only to
  code page 437.
- MagicDNS is not applied to the OS in userspace mode. Connect by tailnet IP.
- `PasswordAuthentication yes` is the default in `sshd_config`. Restrict
  sources with tailnet ACLs, or switch it to `no` once keys work.
