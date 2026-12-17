param(
    [string]$OutputDirectory = '',
    [string]$KexDllLibrary = ''
)
# VxKexLdr: Explorer/GUI launcher that runs a program with VxKex propagation.
# Vista x64 only (the installer ships a single x64 launcher).
$ErrorActionPreference = 'Stop'
$vcRoot = 'C:\Program Files (x86)\Microsoft Visual Studio 10.0\VC'
$sdkRoot = 'C:\Program Files\Microsoft SDKs\Windows\v7.1'
$releaseDir = "$PSScriptRoot\x64\Release"
$env:PATH = "$vcRoot\bin\amd64;$vcRoot\bin;$(Split-Path $vcRoot)\Common7\IDE;$sdkRoot\Bin;$env:PATH"
$env:INCLUDE = "$PSScriptRoot\00-Common-Headers;$sdkRoot\Include;$vcRoot\include"
$env:LIB = "$sdkRoot\Lib\x64;$vcRoot\lib\amd64;$PSScriptRoot\00-Import-Libraries"
$out = Join-Path $releaseDir 'VxKexLdr'
if ($OutputDirectory) { $out = [IO.Path]::GetFullPath($OutputDirectory) }
if (!$KexDllLibrary) { $KexDllLibrary = "$releaseDir\KexDll\KexDll.lib" }
New-Item -ItemType Directory -Force $out | Out-Null
$objects = @()
foreach ($name in 'main','gui','creaproc') {
    & cl.exe /nologo /c /O1 /GS- /Zl /Gz /W3 /DUNICODE /D_UNICODE /DNDEBUG /DKEX_ARCH_X64 "/Fo$out\$name.obj" "$PSScriptRoot\VxKexLdr\$name.c"
    if ($LASTEXITCODE) { throw "VxKexLdr $name compilation failed" }
    $objects += "$out\$name.obj"
}
& rc.exe /nologo /i "$PSScriptRoot\VxKexLdr" /i "$PSScriptRoot\00-Common-Headers" "/fo$out\VxKexLdr.res" "$PSScriptRoot\VxKexLdr\VxKexLdr.rc"
if ($LASTEXITCODE) { throw 'VxKexLdr resource compilation failed' }
& link.exe /nologo /NODEFAULTLIB /ENTRY:EntryPoint /MACHINE:X64 /SUBSYSTEM:WINDOWS,6.0 /LTCG /OPT:REF /OPT:ICF "/OUT:$out\VxKexLdr.exe" @objects "$out\VxKexLdr.res" $KexDllLibrary "$releaseDir\KexGui\KexGui.lib" "$releaseDir\KexW32ML\KexW32ML.lib" "$releaseDir\KexPathCch\KexPathCch.lib" "$releaseDir\KexSmp\KexSmp.lib" "$releaseDir\KexMls\KexMls.lib" comctl32.lib comdlg32.lib uxtheme.lib gdi32.lib kernel32.lib user32.lib shell32.lib advapi32.lib ole32.lib oleaut32.lib uuid.lib shlwapi.lib version.lib "msvcrt_x64.lib" "ntdll_x64.lib"
if ($LASTEXITCODE) { throw 'VxKexLdr link failed' }
