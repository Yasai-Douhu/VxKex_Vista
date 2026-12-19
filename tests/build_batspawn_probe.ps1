$vc='C:\Program Files (x86)\Microsoft Visual Studio 10.0\VC'; $sdk='C:\Program Files\Microsoft SDKs\Windows\v7.1'
$env:PATH="$vc\bin\amd64;$(Split-Path $vc)\Common7\IDE;$env:PATH"; $env:INCLUDE="$sdk\Include;$vc\include"; $env:LIB="$sdk\Lib\x64;$vc\lib\amd64"
$out=[IO.Path]::GetFullPath("$PSScriptRoot\..\audit\fix2238\probe"); New-Item -ItemType Directory -Force $out | Out-Null
& cl.exe /nologo /MT /O2 /TP "/Fo$out\" "/Fe$out\vista_batspawn_probe.exe" "$PSScriptRoot\vista_batspawn_probe.c" /link /SUBSYSTEM:CONSOLE,6.0
exit $LASTEXITCODE
