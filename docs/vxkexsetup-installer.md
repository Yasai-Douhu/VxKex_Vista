# VxKexSetup（GUI インストーラ）と 2234 以降の修正

## 概要

`install.bat` / `Run-VxKexSetup.cmd` / `VistaSetup.exe` によるバッチ式インストーラを廃止し、
VxKex NEXT の KexSetup と同じ形の単一 exe の GUI インストーラ `VxKexSetup.exe` に置き換えた。

- 既定のインストール先は `C:\Program Files\VxKex`（`CSIDL_PROGRAM_FILES\VxKex`）。
- ペイロード（`Installer\` の中身）は CAB として exe のリソースに埋め込む。
- インストール処理は `VistaSetup\engine.c`（KxCfgHlp の `KxCfgpStageSetup`）で行い、
  KTM トランザクション（TxF + TxR）でまとめて確定またはロールバックする。
- インストール後は `VxKexSetup.exe` 自身もインストール先にコピーされ、
  「プログラムと機能」（`Uninstall\VxKexVista`）とスタート メニュー
  （VxKex Configuration / VxKex Loader / VxKex Log Viewer / Uninstall VxKex）に登録される。
- `VxKexLdr.exe` をパッケージに含めた。Vista にない `ChangeWindowMessageFilterEx` を
  `ChangeWindowMessageFilter` に置き換え、TaskDialog 用に Common Controls v6 マニフェストを付けた。

## 画面と引数

| 状況 | 画面 |
|---|---|
| 未インストール | インストール先・スタート メニュー作成の選択 → Install |
| インストール済み | 更新/修復（旧 `C:\VxKex` などからの移動チェック付き）または アンインストール（設定保持の選択） |

```text
VxKexSetup.exe [--install | --uninstall | /uninstall] [--silent | /S]
               [--target "<フォルダ>"] [--remove-settings] [--user-sid SID]
```

- 非昇格で起動すると、呼び出し元ユーザーの SID を取得してから `runas` で再起動する。
- インストール先の中から起動された場合（ARP からのアンインストールなど）は、
  保護された一時フォルダへ自身をコピーして `--relocated` で再起動する。
- VxKex の DLL を使っているプロセスがあると、GUI では「キャンセル / 再試行 / 続行」を表示する。
  サイレント実行では続行し、ファイルが使用中ならエンジンがロールバックして 32 / 5 で終了する。
- ログ: `%windir%\Temp\VxKexSetup.log`（UTF-16）。

## 移動（`C:\VxKex` → Program Files）と Vista TxR の制限

最初の実装は「旧フォルダの設定保持アンインストール」と「新フォルダへのインストール」を
1 つのトランザクションで行っていたが、Vista の VM で `configure-shell-extension` が
`ERROR_INVALID_HANDLE`（6）で失敗した。

再現結果（`HKLM\Software\Classes`、同一トランザクション）:

1. `exefile\shellex\PropertySheetHandlers\VxKex` と `lnkfile\...\VxKex` を削除
2. 同じキーを `RegCreateKeyTransacted` で作り直す → 1 つ目は成功、2 つ目が 6 で失敗

同一トランザクション内で削除したキーを作り直すと、Vista の TxR はこのように失敗する。
新規キーの作成・値の設定・別キーのオープンだけなら問題ない。
（途中のプローブで「値を 1 つ書くとトランザクションが壊れる」ように見えた結果は、
`printf` の引数評価順（右から左）で `RollbackTransaction` が先に実行されていた誤りだった。）

そのため移動は 3 段階・別トランザクションにした（`engine.c` の `RunPhase`）:

1. 旧フォルダを設定保持でアンインストールして確定
2. 新フォルダへインストール、IFEO の `Debugger` / `KEX_VistaDebugger`（`"<旧>\VistaRun*.exe" --ifeo`）を
   新パスへ書き換え、ARP を登録して確定
3. 2 が失敗した場合は、同じパッケージを旧フォルダへ再インストールして元に戻す

## Vista の verifier.dll 終了時クラッシュ（VS Code の inno_updater）

VS Code は起動時に 32 ビットの `tools\inno_updater.exe --gc <Code.exe> <commit> Code.exe` を実行する。
このプロセスは VxKex の子プロセス伝播（verifier プロバイダー）で起動されるため、
終了時に「VSCode Inno Updater は動作を停止しました」になっていた。

- ExitProcess 中、ローダーは verifier.dll に `DLL_PROCESS_DETACH` を送り、
  verifier はプライベート ヒープとトラッカーを破棄する。
- その後に exe の TLS コールバック（Rust のスレッドローカル デストラクタ）が `HeapFree` を呼ぶ。
  verifier のヒープ フックは残っているので、`verifier!AVrfLogInTracker` が解放済みのトラッカーを読んで落ちる。
  verifier 自身の例外ハンドラーでも同じ例外が再発してスタック オーバーフロー（0xC00000FD）になる。

Vista では verifier を DETACH せずに残す方針（`Ext_NtContinue` のコメント）なので、
`KexKeepAVrfAliveUntilExit`（`KexDll\avrf.c`）で verifier.dll のローダー エントリ ポイントを差し替え、
`DLL_PROCESS_DETACH` だけを無視して他の通知は転送するようにした。
旧 DLL では `--gc` でクラッシュが再現し、新 DLL では再現しないことを確認した。

## VS Code / Obsidian / Git インストーラーの修正（同じ作業での変更）

- `KexPatchBoundKernel32NtdllImports`（`dllrewrt.c`）: NT 6.0 では kernel32 が KexDll より先に
  バインドされるため、kernel32 の ntdll インポート（`LdrLoadDll` など）を KexDll 版へ差し替えた。
  Electron の `bcryptprimitives` / `ProcessPrng` の動的ロードが KexLdr のリダイレクトを通るようになった。
- KxUser: `GetPointerDevice` と Win7 の user32 関数 11 個を追加した（`win7user.c`）。
- KxCryp: `LogonUserExExW` を advapi32 へ転送する export を追加した（sshd 用）。
- Inno Setup x64（Git 2.56.1.2）: AVX 初期化の判定を無効化し、x86 と同じ Common Controls v6 の
  プロファイルを x64 にも適用した（`ash.c`）。ウィザードの表示と動作を確認した。

## 検証（VistaJaTest VM, Vista x64 SP2）

| 項目 | 結果 |
|---|---|
| `C:\VxKex` → `C:\Program Files\VxKex` の移動（サイレント, SYSTEM） | 成功。ファイル、KexDir/LogDir、シェル拡張、.vxl 関連付け、ARP、ショートカット、IFEO 6 件を新パスで確認 |
| 移動後の VS Code / Obsidian 起動（IFEO 経由） | 表示 OK |
| 修復（同じ場所へ上書き） | 成功（VxKex 使用中のプロセスがある場合は 32 でロールバック） |
| インストール先からの設定保持アンインストール | ファイル・ショートカット・ARP を削除、設定と IFEO プロファイルは保存 |
| 再インストール | 保存したプロファイルを復元、System32 / SysWOW64 の KexDll が新ビルド |
| `VxKexLdr.exe notepad.exe` | KexDll がロードされて起動 |
| GUI | UAC 昇格要求と、メンテナンス画面の表示を確認（ボタン操作は手動確認が必要） |

VM での成功であり、実機（T480s）では未確認。
