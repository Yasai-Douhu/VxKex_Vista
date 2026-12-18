# Google Antigravity 2.42.0 on Vista x64

`Antigravity-x64.exe`（electron-builder / NSIS 3.04, 32-bit PE）とインストール後の
`Antigravity.exe`（Electron, x64）および同梱の `resources\bin\language_server.exe`
（Go 製エージェント バックエンド, x64）を VxKex で動かすための修正と手順。

検証環境: VMware Vista Ultimate x64 SP2 日本語（VistaJaTest）。実機 T480s では未検証。

## 使い方

1. インストーラを VxKex 有効で実行する（32-bit PE なので WOW64 側の IFEO に入る）。

   ```bat
   "C:\Program Files\VxKex\KexCfg.exe" /EXE:"%USERPROFILE%\Downloads\Antigravity-x64.exe" /ENABLE:1 /WINVERSPOOF:4
   ```

   既定のインストール先は `%LOCALAPPDATA%\Programs\antigravity`（ユーザー単位）。
2. インストール後の本体を VxKex 有効にする。

   ```bat
   "C:\Program Files\VxKex\KexCfg.exe" /EXE:"%LOCALAPPDATA%\Programs\antigravity\Antigravity.exe" /ENABLE:1 /WINVERSPOOF:4
   ```

   KexCfg が IFEO `Debugger` に `VistaRun.exe --ifeo` を設定し、VistaRun が Electron 用の
   スイッチ（`--no-sandbox --disable-gpu --disable-gpu-sandbox --disable-software-rasterizer --use-gl=disabled`）を付けて起動する。
   `language_server.exe` は子プロセス伝播で VxKex が適用されるので個別設定は不要。

## 空き容量の注意

インストーラは `%TEMP%\nsXXXX.tmp` に `app-64.7z`（約 194 MB）と展開先 `7z-out`（約 680 MB）を作り、
そこからインストール先へコピーする。**同時に約 1.6 GB の空き**が必要。
コピーに失敗すると electron-builder は「Antigravity が終了できません。手動で閉じて『再試行』を
クリックしてください。」（`appCannotBeClosed`）を表示するが、実際にはアプリは動いておらず空き容量不足が原因。

## 修正内容

### 1. NSIS がプラグイン呼び出しでクラッシュ（KexDll `dllrewrt.c`）

2234 の `KexPatchBoundKernel32NtdllImports` は kernel32 の `LdrGetDllHandle` を
`KexLdrGetDllHandle`（DLL 名を Kx DLL に書き換える）に向けていたため、
`GetModuleHandleA("KERNEL32")` が kxbase、`GetModuleHandleA("SHELL32")` が kxuser を返した。
NSIS は shell32 から序数で `GetProcAddress` するので kxuser の無関係な関数を呼び、ヒープに飛んで落ちた。

kernel32 の `LdrLoadDll` / `LdrGetDllHandle` / `LdrGetDllHandleEx` はまず本物の ntdll 関数を呼び、
`STATUS_DLL_NOT_FOUND` のときだけ Kex の書き換えにフォールバックするラッパーに変更した
（Electron の `bcryptprimitives` 対策はフォールバック側で維持）。

### 2. 動的 `GetProcAddress` の Kx フォールバック（KexDll `kexldr.c`, KxBase `stubs.c`）

1. の結果 `GetModuleHandle("kernel32")` は本物の kernel32 を返すので、Chromium の
`GetProcAddress(kernel32, "SetThreadDescription")` などが失敗するようになった。
`KexLdrGetProcedureAddressEx` に、名前指定の解決が `STATUS_PROCEDURE_NOT_FOUND` /
`STATUS_ENTRYPOINT_NOT_FOUND` で失敗したとき、そのDLL（WinDir 内で書き換えエントリがあるもの）の
Kx DLL（kernel32/api-ms-* → kxbase など）で再解決するフォールバックを追加した。

- 序数指定は対象外（Kx DLL の序数は無関係なので 1. のクラッシュを再発させない）。
- ntdll は対象外。
- アプリ側の呼び出しに限定するため、KxBase の `Stub_GetProcAddress`（アプリの kernel32 import が
  書き換えられた先）が TEB の `KexLdrShouldRewriteDll` を立てた間だけ有効。

### 3. `QueryInterruptTimePrecise` / `QueryInterruptTime`（KxBase `time.c`）

`language_server.exe` の Go ランタイムは起動直後に `QueryInterruptTimePrecise` を必須として解決し、
無いと `fatal error: QueryInterruptTimePrecise not found` で終了コード 2 になる
（Antigravity 側の表示は「Startup failed: Language server exited unexpectedly (code=2)」）。
QPC から 100ns 単位の単調増加値を返す実装を追加した。

### 4. 汎用 Electron 判定（`00-Common-Headers/VistaLaunch.h`, KxCfgHlp `setcfg.c`）

VistaRun が Electron 用スイッチを付けるのは VS Code と Obsidian だけだったため、
Antigravity では GPU プロセスがサンドボックス付きで起動できず（`error_code=17`,
`SBOX_ERROR_CREATE_PROCESS`）「GPU process isn't usable. Goodbye.」で終了した。
exe と同じフォルダに `v8_context_snapshot.bin` と `resources.pak` があり、かつ
`resources\app.asar` または `resources\app\` がある exe を Electron アプリとして扱うようにした。
Chrome 系ブラウザ（Supermium など）はこれらをバージョン フォルダに置き `resources\app` を持たないので該当しない。
KexCfg も同じ判定で VistaRun 起動を設定する。

## 検証結果（VM）

| 対象 | 結果 |
|---|---|
| `Antigravity-x64.exe`（VxKex 無効） | 「Windows 7 以降が必要です」 |
| `Antigravity-x64.exe`（VxKex 有効） | Win7 チェック通過、プラグイン（System/StdUtils/SpiderBanner/nsExec/nsis7z）読み込み、起動中チェック（PowerShell → `tasklist \| findstr`）通過、7z 展開完了（457 ファイル / 680,268,320 バイト、パッケージと一致） |
| インストール先へのコピー | VM の C: 空き容量不足（32 GB ディスク）で未完走。展開済み `7z-out` を同じ場所へ移動して本体を配置 |
| `language_server.exe --stamp` | 修正前 exit 2（上記 fatal error）→ 修正後 exit 0 |
| `Antigravity.exe`（VistaRun 経由） | 「Welcome to Antigravity」（Continue with Google）画面を表示、language_server 常駐。サインイン以降は未検証 |
| VS Code / Obsidian（回帰確認） | 従来どおり表示 |

未検証: インストーラのフル完走（ショートカット・アンインストール登録）、Google サインイン後のエージェント機能、実機 T480s。
