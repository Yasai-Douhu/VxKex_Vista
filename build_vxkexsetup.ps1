param(
    [string]$Package = '',          # Folder whose contents are installed (default: Installer)
    [string]$OutputDirectory = '',
    [string]$ConfigurationLibrary = ''
)
# Builds VxKexSetup.exe: the GUI installer with the package embedded as a CAB.
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$vc = 'C:\Program Files (x86)\Microsoft Visual Studio 10.0\VC'
$sdk = 'C:\Program Files\Microsoft SDKs\Windows\v7.1'
$release = "$root\x64\Release"
if (!$Package) { $Package = "$root\Installer" }
$Package = [IO.Path]::GetFullPath($Package)
if (!$ConfigurationLibrary) { $ConfigurationLibrary = "$release\KxCfgHlp\KxCfgHlp.lib" }
$out = "$root\audit\VxKexSetup"
if ($OutputDirectory) { $out = [IO.Path]::GetFullPath($OutputDirectory) }
New-Item -ItemType Directory -Force $out | Out-Null
$env:PATH = "$vc\bin\amd64;$vc\bin;$(Split-Path $vc)\Common7\IDE;$sdk\Bin;$env:PATH"
$env:INCLUDE = "$root\00-Common-Headers;$sdk\Include;$vc\include"
$env:LIB = "$sdk\Lib\x64;$vc\lib\amd64;$root\00-Import-Libraries"

# 1. Package CAB. The setup itself is added at install time, never packaged.
$files = Get-ChildItem -LiteralPath $Package -Recurse -File | Where-Object { $_.Name -ne 'VxKexSetup.exe' }
if (!($files | Where-Object { $_.Name -eq 'VxKexLdr.exe' })) { throw "VxKexLdr.exe is missing from $Package" }
$ddf = "$out\payload.ddf"
$lines = @('.OPTION EXPLICIT', '.Set CabinetNameTemplate=payload.cab', ".Set DiskDirectoryTemplate=$out",
    '.Set CompressionType=LZX', '.Set CompressionMemory=21', '.Set Cabinet=on', '.Set Compress=on',
    '.Set MaxDiskSize=0', '.Set UniqueFiles=on', ".Set RptFileName=$out\payload.rpt", ".Set InfFileName=$out\payload.inf")
foreach ($group in ($files | Group-Object { $_.DirectoryName })) {
    $relative = $group.Name.Substring($Package.Length).TrimStart('\')
    $lines += ".Set DestinationDir=$relative"
    foreach ($file in $group.Group) { $lines += '"' + $file.FullName + '"' }
}
Set-Content -LiteralPath $ddf -Value $lines -Encoding ASCII
Remove-Item -LiteralPath "$out\payload.cab" -ErrorAction SilentlyContinue
& makecab.exe /F $ddf | Out-Null
if ($LASTEXITCODE -or !(Test-Path "$out\payload.cab")) { throw 'makecab failed' }
Write-Host ("Payload: {0} files, {1:N0} bytes" -f $files.Count, (Get-Item "$out\payload.cab").Length)

# 2. Setup executable.
$objects = @()
foreach ($source in "$root\VxKexSetup\main.c", "$root\VistaSetup\engine.c") {
    $obj = Join-Path $out ([IO.Path]::GetFileNameWithoutExtension($source) + '.obj')
    & cl.exe /nologo /c /O1 /Gz /GS- /Zl /W3 /DNDEBUG /DUNICODE /D_UNICODE "/I$root\VxKexSetup" "/Fo$obj" $source
    if ($LASTEXITCODE) { throw "Compilation failed: $source" }
    $objects += $obj
}
Copy-Item -Force "$root\VxKexSetup\VxKexSetup.ico", "$root\VxKexSetup\VxKexSetup.manifest" $out
& rc.exe /nologo /i "$root\VxKexSetup" /i $out "/fo$out\VxKexSetup.res" "$root\VxKexSetup\VxKexSetup.rc"
if ($LASTEXITCODE) { throw 'Resource compilation failed' }
& link.exe /nologo /LTCG /NODEFAULTLIB /ENTRY:SetupEntry /MACHINE:X64 /SUBSYSTEM:WINDOWS,6.0 /MANIFEST:NO /OPT:REF /OPT:ICF "/OUT:$out\VxKexSetup.exe" @objects "$out\VxKexSetup.res" $ConfigurationLibrary "$release\KexW32ML\KexW32ML.lib" "$release\KexPathCch\KexPathCch.lib" "$release\KexSmp\KexSmp.lib" "$release\KexMls\KexMls.lib" kernel32.lib user32.lib gdi32.lib comctl32.lib setupapi.lib shell32.lib advapi32.lib ole32.lib oleaut32.lib uuid.lib shlwapi.lib ktmw32.lib version.lib taskschd.lib msvcrt_x64.lib ntdll_x64.lib
if ($LASTEXITCODE) { throw 'Link failed' }
Write-Host "Built $out\VxKexSetup.exe"
