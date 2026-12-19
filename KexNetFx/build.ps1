# Builds kxnfx.dll (x64 -> System32, x86 -> SysWOW64) with VS2010 + SDK 7.1.
# No CRT dependency. Output: Installer\NetFx48\{x64,x86}\kxnfx.dll
param([string]$OutputDirectory = '')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (!$OutputDirectory) { $OutputDirectory = Join-Path $root 'Installer\NetFx48' }
$out = [IO.Path]::GetFullPath($OutputDirectory)
$vc = 'C:\Program Files (x86)\Microsoft Visual Studio 10.0\VC'
$sdk = 'C:\Program Files\Microsoft SDKs\Windows\v7.1'
$saved = $env:PATH
foreach ($a in @(
    @{ Arch = 'x64'; Bin = "$vc\bin\amd64"; Lib = "$sdk\Lib\x64;$vc\lib\amd64"; Machine = 'X64' },
    @{ Arch = 'x86'; Bin = "$vc\bin";       Lib = "$sdk\Lib;$vc\lib";             Machine = 'X86' })) {
    $obj = Join-Path $root ("{0}\Release\KexNetFx" -f $(if ($a.Arch -eq 'x64') { 'x64' } else { 'Win32' }))
    $dst = Join-Path $out $a.Arch
    New-Item -ItemType Directory -Force $obj, $dst | Out-Null
    $env:PATH = "$($a.Bin);$(Split-Path $vc)\Common7\IDE;$saved"
    $env:INCLUDE = "$sdk\Include;$vc\include"
    $env:LIB = $a.Lib
    foreach ($m in 'kernel32', 'ole32') {
        & lib.exe /nologo "/DEF:$PSScriptRoot\$($m)_vista_$($a.Arch).def" "/MACHINE:$($a.Machine)" "/OUT:$obj\$($m)_vista.lib" | Out-Null
        if ($LASTEXITCODE) { throw "$m import library ($($a.Arch)) failed" }
    }
    & cl.exe /nologo /c /O1 /W3 /GS- /Zl /TC "/Fo$obj\kxnfx.obj" "$PSScriptRoot\kxnfx.c"
    if ($LASTEXITCODE) { throw "kxnfx $($a.Arch) compile failed" }
    & link.exe /nologo /DLL /NODEFAULTLIB /ENTRY:DllMain "/MACHINE:$($a.Machine)" /SUBSYSTEM:WINDOWS,6.0 /RELEASE /INCREMENTAL:NO `
        "@$PSScriptRoot\kxnfx_$($a.Arch).rsp" "/OUT:$dst\kxnfx.dll" "/IMPLIB:$obj\kxnfx.lib" `
        "$obj\kxnfx.obj" "$obj\kernel32_vista.lib" "$obj\ole32_vista.lib" "$root\00-Import-Libraries\ntdll_$($a.Arch).lib"
    if ($LASTEXITCODE) { throw "kxnfx $($a.Arch) link failed" }
}
$env:PATH = $saved
Get-ChildItem -Recurse -File $out -Filter kxnfx.dll | ForEach-Object { '{0}  {1}' -f (Get-FileHash $_.FullName -Algorithm SHA256).Hash, $_.FullName.Substring($out.Length + 1) }
