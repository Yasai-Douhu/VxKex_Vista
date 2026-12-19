# Visual Studio 2019 (16.11) on Windows Vista x64 SP2 via VxKex_Vista

Validated 2026-12-19 on the VMware VM "Windows Vista x64 Edition" (6.0.6003, ja-JP).
VM results only — not yet validated on real hardware.

## Result

| Item | State |
|---|---|
| `VisualStudioSetup(2019).exe` bootstrapper + VS Installer 4.13 | works (install finishes "with warnings") |
| VS 2019 Community 16.11.38010 (`devenv.exe`) | start window, "Continue without code", main IDE window (準備完了) |
| MSBuild 16 + Roslyn csc, .NET Framework 4.7.2 target | builds and runs (`hello` exe prints NT 6.0.6003 SP2) |
| Microsoft.DiagnosticsHub.* (profiler) | fails to install: its KB2882822 MSU needs `dism.exe` (not on Vista) |
| Start-menu shortcut creation | warning 0x800706F4 |
| Debugger engine (`vsdebugeng.dll`) | expected to fail: imports `webservices.dll`, which Vista lacks (not yet addressed) |
| C++ workload | not installed/tested in this run |

## Prerequisites

1. .NET Framework 4.8 with the Vista patch:
   - Make an MSI admin image and run `scripts/patch_netfx48_vista.py` on it.
   - Install `kxnfx.dll` (`KexNetFx/`) into System32 and SysWOW64.
   - `clr.dll` and `PenIMC2_v0400.dll` import kxnfx.
2. TLS 1.2 for the installer downloads (Vista SChannel defaults to TLS 1.0):
   - `SCHANNEL\Protocols\TLS 1.1|1.2\Client`: `Enabled=1`, `DisabledByDefault=0`.
   - .NETFramework v4/v2, both registry views: `SchUseStrongCrypto=1`, `SystemDefaultTlsVersions=1`.
   - WinHttp and IE: `DefaultSecureProtocols` / `SecureProtocols` = `0xA80`.
   - kxnfx also routes `secur32`/`sspicli` to KxCryp, so System.Net uses KxSChanl.
3. VxKex enabled for these programs, with `WinVerSpoof=1` (Win7) and child propagation on:
   - `VisualStudioSetup(2019).exe`
   - `devenv.exe`
4. **Configure 32-bit exes in `Wow6432Node` IFEO only.** If `GlobalFlag` is also set in the 64-bit IFEO key, the 64-bit verifier and KexDll load into the WOW64 process. `wow64!Wow64LdrpInitialize` then terminates it with 0xC0000001. KxCfg already writes only the Wow6432Node key.

## VxKex changes made for VS2019

- **KxBase**
  - `WerRegisterRuntimeExceptionModule` / `WerUnregisterRuntimeExceptionModule` stubs.
    - Before: a forwarder to a kernel32 export that is missing on Vista made the NT 6.0 loader unmap kxbase while still referencing it, which caused an AV in `RtlInitAnsiString`.
  - `SetThreadErrorMode` / `GetThreadErrorMode`, implemented on ntdll `Rtl*ThreadErrorMode`.
  - 41 `Reg*` / `OpenProcessToken` / `OpenThreadToken` / `SetThreadToken` forwarders now point to `advapi32` (`RegQueryValueExA/W` point to `kxadvapi`) instead of Vista kernel32, which lacks them.
    - devenv's private-registry detour resolves them from kernel32 and exited with -1.
- **KxDw**
  - `dwrw10.dll` (x64-only) is loaded at runtime, falling back to system DWrite.
  - The x86 static import made `msenv.dll` fail to load ("1つ以上のコンポーネントが見つかりません").
- **KxUser**
  - `SHAssocEnumHandlersForProtocolByApplication` stub (E_NOTIMPL).
  - **All 319 named shell32 forwards are pinned to the Vista shell32 ordinals** (x86 and x64 separately).
    - KexDll rewrites the import descriptor name `shell32` → `kxuser` but keeps ordinal thunks.
    - `msenv.dll` imports `IsUserAnAdmin` by ordinal 680. That bound to kxuser's export #680, which happened to be `GetAltTabInfoW`.
    - The bad return value led to `free()` of a code address → heap corruption 0xC0000374 after the first-run screen.
  - Any Kx DLL that replaces a DLL imported by ordinal must keep that DLL's ordinals. KxNet (ws2_32) and KxDx (d2d1 #1) already do this.
- **KxCom**: `CoGetApartmentType` (x86 and x64 built).
- **KxAdvapi**: KxSChanl is enabled per process by appending `kxschanl.dll` to the `SecurityProviders` value that secur32/sspicli read.
  - Before: this only happened when the return address was in secur32/sspicli.
  - devenv inline-detours `RegQueryValueExW` (`jmp devenv!…`) for its private registry. secur32 was then invisible as the caller, so KxSChanl was never loaded.
  - Result: NuGet fell back to Vista Schannel and failed against api.nuget.org ("SSL/TLS のセキュリティで保護されているチャネルを作成できませんでした").
  - Now the key path itself (`\REGISTRY\MACHINE\SYSTEM\*\Control\SecurityProviders`) is also recognised.
- **kxnfx**
  - `GetProcAddress` fallback through `KexRewriteDllPath`, for CLR P/Invokes, which bypass the import rewrite.
  - `VerifyVersionInfoW` answers clr with the real version, so the CLR keeps its Vista NLS path (avoids CultureInfo("en") failing).
  - `LoadLibraryExW` retries missing DLL names via the rewrite table.

## Diagnostics tips

- Use `cdb` with `sxe -c ".dump /ma ..." c0000374`, or loader snaps (IFEO `GlobalFlag 0x102`).
  - For an ordinal-import miss, check the IAT slot's descriptor (rewritten name) and its `#ordinal` against the Kx DLL's exports.
- Deploy replacement DLLs over loaded copies by moving the old file to `*.del` and copying, then `fc /b`. A plain copy can fail silently.
- Static import audit: dump every PE's imports on the guest. Resolve each import through the KexDll rewrite table → Kx exports → Vista DLLs. After these fixes, all 32-bit IDE/Shared/MSBuild binaries resolve.
