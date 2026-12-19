Windows PowerShell 5.1 for Windows Vista x64 (VxKex_Vista)
==========================================================

必要なもの / Requirements
  - Windows Vista x64 SP2 (Ultimate / Business / Home 等)
  - .NET Framework 4.5 以降 (4.8 推奨)
  - Win7AndW2K8R2-KB3191566-x64.msu (WMF 5.1, Microsoft Update カタログから入手)
    SHA-256 c51abfc65dff5f6858c0b9f6420caa0c166df7a6d8b484f8a3c68ea99f0032b0
  - 推奨: VxKex_Vista (CIM コマンドレット、TLS 1.2 の Invoke-WebRequest に必要)

インストール / Install
  1. この フォルダーに Win7AndW2K8R2-KB3191566-x64.msu を置く
     (または C:\ 直下に置く)
  2. Install-PowerShell51.exe を実行 (UAC で「許可」)
  3. 終了後にログオフ/ログオン (PSModulePath の反映のため)

  コマンドライン: Install-PowerShell51.exe [MSUのパス] [/quiet]

使い方 / Usage
  powershell              -> PowerShell 5.1 (PATH 上の v1.0\powershell.exe も
                             5.1 エンジンで起動します。本体は v5.1 フォルダー)
  32 ビット版             -> %SystemRoot%\SysWOW64\WindowsPowerShell\v1.0\powershell.exe
  powershell -Version 2   -> Vista 標準の PowerShell 2.0
  powershell_ise          -> System32\WindowsPowerShell\v5.1\powershell_ise.exe

アンインストール / Uninstall
  Install-PowerShell51.exe /uninstall
  (Vista 標準の PowerShell 2.0 は残ります)

制限 / Limitations
  - PowerShell Remoting (WinRM/WSMan 3.0)、DSC は未対応
  - powershell.exe / powershell_ise.exe はサブシステムバージョンを 6.0 に
    変更しているため Microsoft の署名は無効になります
  - ログ: %TEMP%\PowerShell51-Vista-Install.log

詳細: docs/powershell51-vista.md (VxKex_Vista リポジトリ)
