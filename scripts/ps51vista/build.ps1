# Builds Installer\PowerShell51: Install-PowerShell51.exe (C# 5 / .NET 4, x64)
# plus the VxKex DLLs it refreshes on the target (kxnfx.dll, KxAdvapi.dll).
# The Microsoft package (KB3191566 MSU) is not included; the user supplies it.
param([string]$OutputDirectory = '')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (!$OutputDirectory) { $OutputDirectory = Join-Path $root 'Installer\PowerShell51' }
$out = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Force "$out\x64", "$out\x86" | Out-Null

$csc = "$env:SystemRoot\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
& $csc /nologo /optimize+ /platform:x64 /target:exe "/win32manifest:$PSScriptRoot\Install-PowerShell51.manifest" `
    "/out:$out\Install-PowerShell51.exe" "$PSScriptRoot\Install-PowerShell51.cs"
if ($LASTEXITCODE) { throw 'Install-PowerShell51.exe build failed' }

# kxnfx.dll: TLS 1.2 (KxSChanl) for .NET processes that run without VxKex.
& (Join-Path $root 'KexNetFx\build.ps1') -OutputDirectory $out | Out-Null

# KxAdvapi.dll: LookupAccount*Local (Win7 fastprox proxy used by the CIM cmdlets).
# Taken from the VxKex payload (build_extended.ps1 / build_extended_x86.ps1 -Only KxAdvapi).
Copy-Item -Force (Join-Path $root 'Installer\KxAdvapi.dll') "$out\x64\KxAdvapi.dll"
Copy-Item -Force (Join-Path $root 'Installer\Kex32\KxAdvapi.dll') "$out\x86\KxAdvapi.dll"
Copy-Item -Force "$PSScriptRoot\README.txt" "$out\README.txt"
Get-ChildItem -Recurse -File $out | ForEach-Object { '{0}  {1}' -f (Get-FileHash $_.FullName -Algorithm SHA256).Hash, $_.FullName.Substring($out.Length + 1) }
