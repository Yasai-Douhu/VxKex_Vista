# Windows PowerShell 5.1 (WMF 5.1, KB3191566) on Windows Vista x64 SP2

Validated 2026-12-19 on the VMware VM "Windows Vista x64 Edition" (6.0.6003, ja-JP, .NET 4.8 with the
`patch_netfx48_vista.py` CLR patch). VM results only — not validated on real hardware.

Source: `Win7AndW2K8R2-KB3191566-x64.msu`.
- SHA-256 `c51abfc6…99f0032b0`.
- Authenticode valid, signed by Microsoft Corporation.

CBS cannot install the Win7 package on NT 6.0, so it is deployed side by side from the component manifests.

## Result

`PSVersion 5.1.14409.1005`, `CLRVersion 4.0.30319.42000`, for both x64 and x86.

| Area | x64 | x86 |
|---|---|---|
| Engine, console host, classes, jobs, runspaces, transcripts, help | OK | OK |
| FileSystem / Process / Service / ACL / EventLog / Get-WinEvent / Get-Counter / Get-FileHash | OK | OK |
| `Get-WmiObject` | OK | OK |
| CIM: `Get-CimInstance`, `Get-CimClass`, `Invoke-CimMethod` | OK | OK |
| `Invoke-WebRequest` / `Invoke-RestMethod` over TLS 1.2 (api.nuget.org) | OK | OK |
| Compress/Expand-Archive, ConvertTo-Json | OK | OK |
| PowerShellGet / PackageManagement (`Install-Module`, `Get-PackageProvider`) | loaded | loaded |
| LocalAccounts | OK | not shipped for x86 by WMF |
| ISE (`powershell_ise.exe`) | starts, console and command pane work | not tested |
| Remoting / WinRM 3.0, DSC, Workflow, ScheduledJob | not deployed / not tested | |

### Effect on Vista's PowerShell 2.0

Vista's PowerShell 2.0 files (`System32\WindowsPowerShell\v1.0`, registry key `PowerShell\1`) are not modified.

Once `PowerShell\3` exists, Vista's own `v1.0\powershell.exe` also starts the 5.1 engine, as on Win7 with WMF. `powershell -Version 2` still runs 2.0 on CLR 2.0.50727.

## Layout (side by side)

| What | Where |
|---|---|
| `$PSHOME` x64 / x86 | `%SystemRoot%\System32\WindowsPowerShell\v5.1`, `%SystemRoot%\SysWOW64\WindowsPowerShell\v5.1` |
| 82 managed assemblies (SMA 3.0.0.0, cmdlets, MMI incl. the x86/x64 native MMI, policy files) | .NET 4 GAC |
| PackageManagement / PowerShellGet 1.0.0.1 | `%ProgramFiles%` and `%ProgramFiles(x86)%\WindowsPowerShell\Modules` |
| Engine registration | `HKLM\SOFTWARE\Microsoft\PowerShell\3\PowerShellEngine` (both views; ApplicationBase = v5.1) |
| Machine `PSModulePath` | `v5.1\Modules;%ProgramFiles%\WindowsPowerShell\Modules;` + original. The original is kept in `PowerShell\3\VistaSideBySide` |
| WMI v2 client (mi, miutils, mibincodec, mimofcodec, wmidcom, MMI.Native.Unmanaged) | app-local in `$PSHOME`; Vista's WMI is not replaced |
| MI DCOM protocol | `HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Management Infrastructure\Protocols\WMIDCOM\1.0` → `$PSHOME\wmidcom.dll` |
| `IWbemObjectSinkEx` marshaling | IID `{E7D35CFA…}`, proxy CLSIDs `{00B8308C…}` / `{E7D35CFA…}` → `$PSHOME\MI\fastprox.dll` / `wbemsvc.dll` (Win7 copies) |

## Install (Installer\PowerShell51)

The Microsoft package is not redistributed. The user supplies the MSU, and the installer builds the
side-by-side copy on Vista itself.

1. Copy the `Installer\PowerShell51` folder to Vista. Put `Win7AndW2K8R2-KB3191566-x64.msu` next to
   `Install-PowerShell51.exe` (`C:\` is also searched).
2. Run `Install-PowerShell51.exe` and accept UAC (the manifest requires administrator).
3. Log off and on again, so new processes see the new `PSModulePath`.

```text
Install-PowerShell51.exe [path\to\msu] [/quiet]
Install-PowerShell51.exe /uninstall [/quiet]
```

What it does:

- Checks: x64, administrator, .NET Framework 4.5+ (`NDP\v4\Full` Release ≥ 378389), MSU SHA-256.
- Extracts the MSU and its CAB with Vista's `expand.exe` (to `%TEMP%\ps51vista`, deleted afterwards).
- Stages the files from the component manifests: language-neutral, en-US and the system UI language.
  The rules are the same as `scripts/build_ps51_vista.py`, including the PE patches below.
- Refreshes `kxnfx.dll` (System32/SysWOW64) and `KxAdvapi.dll` (System32, SysWOW64, `%KexDir%\Kex32`,
  `%KexDir%\Kex64`) from its `x64\` / `x86\` folders. It only replaces copies that already exist and differ.
  A file in use is moved aside and deleted at the next reboot. It warns if kxnfx (TLS) or KxAdvapi (CIM)
  is missing.
- Copies the files, installs the assemblies with Fusion `IAssemblyCache`, and writes the registry
  described under Layout.
  - The GAC display names are recorded in `PowerShell\3\VistaSideBySide\Assemblies`, so uninstall
    does not need the MSU.
- Runs `powershell.exe` (v5.1) and checks that `$PSVersionTable.PSVersion` is 5.1.14409.1005.
- Log: `%TEMP%\PowerShell51-Vista-Install.log`.

Uninstall removes v5.1, the GAC entries, the WMF module versions, `PowerShell\3` and the MI keys, and
restores `PSModulePath`. Vista's PowerShell 2.0 stays. The refreshed VxKex DLLs stay too: they are part
of VxKex.

### Building the installer

```text
powershell -ExecutionPolicy Bypass -File scripts\ps51vista\build.ps1
```

- Compiles `scripts\ps51vista\Install-PowerShell51.cs` with the .NET 4 `csc.exe` (C# 5, x64).
- Builds kxnfx with `KexNetFx\build.ps1`.
- Copies KxAdvapi from `Installer\KxAdvapi.dll` and `Installer\Kex32\KxAdvapi.dll`.

`Install-PowerShell51.exe /stage <cab> <out>` only stages. It is used to diff the C# staging against
the Python reference build:

```text
expand -F:* Win7AndW2K8R2-KB3191566-x64.msu msu
expand -F:* msu\Windows6.1-KB3191566-x64.cab cab
python -I scripts\build_ps51_vista.py cab out
```

`out\manifest.json` records every staged file with its SHA-256. For patched files it also records the
original hash.

## Modified binaries (in the staged copy only; `originals` are the CAB)

- `powershell.exe`, `powershell_ise.exe` (x64 and x86): subsystem and OS version 6.1 → 6.0, checksum recomputed.
  - NT 6.0 refuses to create a process from a 6.1-subsystem image ("プログラムはゲスト OS で実行できません").
  - The DLLs keep 6.1; the Vista loader does not check that for DLLs.
  - The Authenticode signature is no longer valid. Test-signing was not done yet.
- `MI\fastprox.dll`: the import `api-ms-win-security-lsalookup-l1-1-0.dll` is renamed to `kxadvapi.dll`.

## VxKex changes made for this

- **kxnfx (TLS without VxKex)**
  - No IFEO entry is used for `powershell.exe`, so KexDll is absent from the process.
  - When the CLR loads secur32/sspicli and KexDll is absent, kxnfx now:
    - patches secur32's `RegQueryValueExW` import, so the `SecurityProviders` list includes `kxschanl.dll`;
    - hands the CLR KxCryp instead of secur32.
  - This gives every plain .NET 4 process modern TLS through KxSChanl. Native code is not affected.
- **KxAdvapi**
  - `LookupAccountNameLocalA/W` and `LookupAccountSidLocalA/W` are implemented as local lookups.
  - Before: they forwarded to `sechost.dll`, which does not exist on NT 6.0.
  - Other `sechost.*` forwarders remain, for example `LsaLookupOpenLocalPolicy`.

## Why there is no IFEO entry for powershell.exe

On NT 6.0 the native IFEO key of an image name also applies to the 64-bit side of a WOW64 process.

With `GlobalFlag 0x100` (verifier, which loads KexDll) on `powershell.exe`, every 32-bit `powershell.exe` dies in `wow64!Wow64LdrpInitialize` with 0xC0000001. That includes Vista's own x86 PowerShell 2.0.

This happens even if the 64-bit KexDll does nothing. Verifier presence alone triggers it, so it cannot be fixed inside KexDll.

Use VxKex IFEO entries only for image names that have no 32-bit twin. The PowerShell features above work without it.
