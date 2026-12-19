# Builds the NT 6.0 ConPTY provider (KexConPty.dll) with VS2010 x64 + SDK 7.1.
# Static CRT, no new runtime dependency. Output: Installer\ConPTY (with the
# tested WinPTY 0.4.3 winpty.dll / winpty-agent.exe from Installer\VistaPty).
param([string]$OutputDirectory = '')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (!$OutputDirectory) { $OutputDirectory = Join-Path $root 'Installer\ConPTY' }
$out = [IO.Path]::GetFullPath($OutputDirectory)
$obj = Join-Path $root 'x64\Release\KexConPty'
New-Item -ItemType Directory -Force $out, $obj | Out-Null
$vc = 'C:\Program Files (x86)\Microsoft Visual Studio 10.0\VC'
$sdk = 'C:\Program Files\Microsoft SDKs\Windows\v7.1'
$env:PATH = "$vc\bin\amd64;$(Split-Path $vc)\Common7\IDE;$env:PATH"
$env:INCLUDE = "$sdk\Include;$vc\include"
$env:LIB = "$sdk\Lib\x64;$vc\lib\amd64"
& cl.exe /nologo /LD /MT /EHsc /O2 /W3 /D_WIN32_WINNT=0x0600 /DWINVER=0x0600 "/Fo$obj\KexConPty.obj" "$PSScriptRoot\KexConPty.cpp" /link "/OUT:$out\KexConPty.dll" "/IMPLIB:$obj\KexConPty.lib" /SUBSYSTEM:WINDOWS,6.0 /INCREMENTAL:NO
if ($LASTEXITCODE) { throw 'KexConPty build failed' }
foreach ($f in 'winpty.dll', 'winpty-agent.exe', 'WINPTY-LICENSE') {
    Copy-Item -Force (Join-Path $root "Installer\VistaPty\$f") $out
}
Get-ChildItem $out | ForEach-Object { '{0}  {1}' -f (Get-FileHash $_.FullName -Algorithm SHA256).Hash, $_.Name }
