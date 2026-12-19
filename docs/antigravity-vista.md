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

### 5. ワークスペース作成エラー `GetFileInformationByHandleEx ... The parameter is incorrect`（KxBase `file.c`, KexDll `kexldr.c`）

Go の `os.ReadDir` は、ボリュームが `FILE_SUPPORTS_OPEN_BY_FILE_ID` を持たない場合（Vista の NTFS が該当）
`GetFileInformationByHandleEx(FileFullDirectoryRestartInfo / FileFullDirectoryInfo)` を使う。Vista の kernel32 は
このクラスを ERROR_INVALID_PARAMETER で拒否するため、`.gemini\config\projects` などの列挙が失敗していた。
KxBase の `Ext_GetFileInformationByHandleEx` が、クラス 14/15 を `NtQueryDirectoryFile(FileFullDirectoryInformation)` に、
16/17/18（Storage / Alignment / Id）を NT の問い合わせに変換し、それ以外のクラスは native に渡す。
Go は kernel32 を動的に `GetProcAddress` するため、KexDll は名前による `GetProcAddress` を Kx DLL 側から先に解決するように変えた
（序数では行わない）。これをしないと、Vista に既にある API の Kx 版が動的解決では使われない。

### 6. ブラウザ機能でクラッシュ（verifier stop 0x616, NULL 呼び出し）（KxCom `rofactry.c`）

KD で調べると、Chromium が `RoActivateInstance("Windows.Devices.Geolocation.Geolocator")` を呼び、
KxCom が**どのクラス名にも**汎用の activation factory（vtable 7 要素）を返していた。
Chromium はそれを `IGeolocator` として vtable[9]（`put_MovementThreshold`）を呼び、NULL へ飛んでいた。
KxCom が実装しているクラス（GlobalizationPreferences / UIViewSettings / UISettings / Uri / Launcher）以外は
`REGDB_E_CLASSNOTREG` を返すようにした。Windows 7 と同じ失敗の仕方なので、呼び出し側は既存のフォールバックを使う。

### 7. 汎用 ConPTY 互換レイヤー（KxBase `conpty.c`, `KexConPty\`, `Installer\ConPTY\`）

VS Code 専用の `VistaPty`（`conpty.node` 差し替え）とは別に、ConPTY API そのものを提供する。
対象は特定のアプリではなく、Go / node-pty / Rust など ConPTY を使うプロセス全般。

- KxBase が `CreatePseudoConsole` / `ResizePseudoConsole` / `ClosePseudoConsole`
  と Windows Terminal の `conpty.dll` 名（`Conpty*`）をエクスポートする。
- `PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE`（0x20016）は `Ext_UpdateProcThreadAttribute` が横取りして記録する。
  その属性リストでの `CreateProcessW` は WinPTY エージェントが子プロセスを起動する。
  `CREATE_SUSPENDED` は起動後に suspend し、呼び出し側の `ResumeThread` / Job 割り当てに対応する。
  ANSI 版と、トークン付きの `CreateProcessAsUserW` は明示的に ERROR_NOT_SUPPORTED にする。
- 実体は `%KexDir%\ConPTY\KexConPty.dll`（Win8.1ExKernelProject の NT 6.3 版を移植。
  ConDrv 経路は削除。`AddDllDirectory` の代わりにフルパスと `LOAD_WITH_ALTERED_SEARCH_PATH` で読み込む）と、
  `Installer\VistaPty` と同じ WinPTY 0.4.3 の `winpty.dll` / `winpty-agent.exe`。x64 のみ。
  ビルドは `KexConPty\build.ps1`（VS2010 x64、静的 CRT）。
- provider が無い場合、各 API は ERROR_NOT_SUPPORTED を返す（Windows 7 と同じ）。成功の偽装はしない。
- `KEX_CONPTY_TRACE=<ファイル>` を設定すると、provider が ID・サイズ・結果だけを記録する（コマンドや環境変数は記録しない）。

あわせて、NT 6.0 の console 疑似ハンドルを含む `PROC_THREAD_ATTRIBUTE_HANDLE_LIST` の扱いを変えた。
以前は拒否して Git のフォールバックに任せていた（`docs/git-console-clone.md`）。Go / Python などフォールバックの無い呼び出し側は、
それで "The parameter is incorrect" になる。現在は、console ハンドルを除いたコピーを native に渡す
（呼び出し側の配列は変更しない。コピーは `DeleteProcThreadAttributeList` で解放する）。
console ハンドルは STARTUPINFO 経由で同じ console の子に届く。pipe だけのリストは正しく継承される（同 doc の probe 結果）。

**ターミナル / sidecar の "The parameter is incorrect" の本当の原因（KxBase `conpty.c`）:**
NT 6.0 の `InitializeProcThreadAttributeList` が受け付ける属性数は最大 3。4 以上はサイズ問い合わせ（リスト NULL）でも
ERROR_INVALID_PARAMETER になる（`tests\vista_attrlist_probe.c`: count 0〜3 → 122、4 以上 → 87）。
Antigravity の language server（Go）はプロセス起動時に 10 枠を要求するため、ターミナル（"failed to start PTY command via exebox"）も
`agy-node.cmd` sidecar も CreateProcess の前で失敗していた。
NT 6.0 では `Ext_InitializeProcThreadAttributeList` が native へ渡す数を 3 に丸める。Vista が知っている属性は 3 種類（親プロセス / 拡張フラグ / ハンドル リスト）で、
各種類は 1 回しか設定できない。擬似 console 属性は provider 側の表で管理し、未対応の属性は `UpdateProcThreadAttribute` が捨てる。
そのため丸めても枠は足りる。ConPTY provider の追跡には、呼び出し側が要求した数をそのまま使う。

診断用トレース: `KEX_CONPTY_TRACE=<ファイル>`、または `%KexDir%\Logs\proctrace.log` が存在する場合に、
KxBase が属性リスト / `UpdateProcThreadAttribute` / `CreateProcess*` の引数の種類と結果を追記する（コマンド行・パス・環境変数は記録しない）。
Electron は子の環境変数を作り直すことがあり、そのとき変数は language server に届かない。後者は、その状況のための手段である。
UAC で制限されたプロセスは Program Files に書けない。このファイルを使うときは、Users に変更権限を付与しておく。

確認用 probe: `tests\vista_conpty_probe.c`。kernel32 から `GetProcAddress` で ConPTY を解決し、
`CREATE_SUSPENDED` の子を擬似 console 上で起動する。`tests\vista_batspawn_probe.c` は .cmd の起動を確認する。

**ビルド時の注意:** `KxBase\forwards.c` などは BOM 無し UTF-8 の日本語コメントを含む。
VS2010 はこれを CP932 として読むため、行末が LF だとコメント末尾の lead byte が改行を飲み込み、次行の
`#pragma comment(linker, "/EXPORT:...")` が消える（今回 `GetLongPathNameA` などが消え、Antigravity が 0xC0000139 で起動しなかった）。
作業ツリーは CRLF のまま編集すること（`sed -i` は LF にする）。ビルド後はエクスポート数を旧版と比較する。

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

### 2026-12-18 追加検証（Windows Vista x64 Edition VM, 256 GB）

| 対象 | 結果 |
|---|---|
| language_server.log の `GetFileInformationByHandleEx` エラー | 修正前: skills / plugins / config / projects で発生 → 修正後: 0 件 |
| ブラウザ機能クラッシュの原因 | KD で `Geolocator` の vtable[9]=NULL 呼び出しを特定。KxCom 修正を配置済み。ブラウザ操作での再確認はユーザー操作待ち |
| ConPTY probe（VxKex 有効） | `CreatePseudoConsole` が KxBase から解決され、`CREATE_SUSPENDED`→`ResumeThread` した `cmd /c echo` / `dir` の出力（VT 付き）を受信。exit 0 |
| console ハンドル入り HANDLE_LIST | 修正前: ERROR_INVALID_PARAMETER → 修正後: 受理 |
| Antigravity 起動（新 KxBase / KxCom / KexDll） | Hub 画面表示、language_server 常駐 |
| `agy-node.cmd` sidecar（swarm/swarm_board） | 修正前: "fork/exec ... The parameter is incorrect"（属性数 10 → Vista 上限 3 を超過）→ 修正後: 起動成功、エラー 0 件 |

ユーザー確認済み: ワークスペース作成、ブラウザ機能、ターミナル（属性数修正後）。
未検証: run_command（エージェントからのコマンド実行）、VS Code / Obsidian の回帰、x86 アプリの ConPTY（provider は x64 のみ）、実機 T480s。
