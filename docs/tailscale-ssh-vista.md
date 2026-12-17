# Windows Vista x64 で Tailscale + SSH（VxKex_Vista 拡張）

Windows Vista Ultimate x64 SP2 (6.0.6003) を tailnet に参加させ、tailnet IP 経由で SSH 接続できるようにした記録。
バックポート作業を tailnet 越しの SSH で行うことが目的。

- 検証 VM: VMware `VistaJaTest`（日本語 Vista x64 SP2, 6.0.6003, e1000, NAT）
- 実機 T480s には **未適用**（VM で動くことは実機で動くことの証明にならない）
- VxKex 変更: [Yasai-Douhu/VxKex_Vista](https://github.com/Yasai-Douhu/VxKex_Vista) のブランチ `feat/tailscale-vista`

## 結論

| 項目 | 採用 | 理由 |
|---|---|---|
| Tailscale | **1.42.0**（Go 1.20.3 ビルド, `tailscale-setup-1.42.0.exe` 同梱バイナリを無改変で使用） | Go 1.21 以降は Win7 未満を切り捨て済み。1.42.0 の PE サブシステムは 6.1 なので VxKex の IFEO ランチャーで起動 |
| ネットワーク方式 | `tailscaled --tun=userspace-networking` | wintun（NDIS 6.x / Win7+ 用ドライバー）は不要。tailnet からの着信 TCP は 127.0.0.1 の同じポートに転送される |
| 常駐方式 | SYSTEM のスケジュールタスク `Tailscaled`（起動時, 再起動ループ） | tailscaled 自身のサービス登録は wintun 前提のため使わない |
| SSH サーバー | **Win32-OpenSSH 10.4.0.0p1-Preview** (OpenSSH-Win64.zip) + VxKex | Tailscale SSH は Windows 非対応。sshd は `127.0.0.1:22` のみで待ち受け、LAN には公開しない |

検証結果（VistaJaTest, 2026-12-17）:

- `tailscale up` → ブラウザ承認 → tailnet 参加（ホスト名 `vista-jatest`）。ホストからの `tailscale ping` は DERP(tok) 経由で約 50 ms
- ホストから `ssh -i ~/.ssh/id_ed25519_vista Administrator@<tailnet IP>` で公開鍵認証ログインに成功。`ver` → `Microsoft Windows [Version 6.0.6003]`
- pty 付き対話シェル（ssh-shellhost）と sftp の put/get も成功
- VM を再起動すると、Tailscaled タスクと sshd サービスがどちらも自動で起動し、再ログインなしで SSH 接続できる
- リリースパッケージ 2.0.1.2234 での通し検証:
  2.0.0.2233 から `install.bat` で更新し、`Setup-TailscaleSSH.cmd` を実行して再起動した。
  KexCfg が tailscale と tailscaled に VistaRunCon を自動で設定すること、再起動後に tailnet IP への SSH（コマンド、pty、sftp）が成功することを確認した
- 注意（検証手順側の問題）: vmrun のゲスト操作で `install.bat` を実行すると、Administrator のユーザーハイブが読み込まれていないので VistaSetup が status 2 で失敗する。
  通常の対話ログオンで実行すれば起きない

## 根本原因と対処

### 1. tailscale.exe / tailscaled.exe が起動しない（PE サブシステム 6.1）

Vista の `kernel32!CreateProcessInternalW` は、サブシステムバージョンが 6.0 を超えるイメージを拒否する。
サービス（セッション 0）から起動すると UI0Detect のハードエラーダイアログが出て、そのまま止まる。

- 対処: VxKex 既存の `VistaRun.exe --ifeo`（IFEO Debugger）でチェックを回避して起動。バイナリは無改変
- 追加: **`VistaRunCon.exe`**（新規）。VistaRun は GUI サブシステムなので、CUI プログラムだとコンソールと標準ハンドルが切れて出力が見えない。
  コンソール版はコンソールを共有し、標準ハンドルを継承して、Ctrl+C は子プロセスに任せる
  （`tools/VistaRun/main.c` の `VISTARUN_CONSOLE` 分岐、`build.ps1` で 2 つ目をリンク）
- `KxCfgHlp/setcfg.c`: 対象が `IMAGE_SUBSYSTEM_WINDOWS_CUI` なら `VistaRunCon.exe` を自動で選ぶ（無ければ従来の VistaRun.exe に戻る）。
  判定関数は `00-Common-Headers/VistaLaunch.h` の `VistaIsConsoleSubsystem`
- `KxCfgHlp/setupfile.c`: パッケージの検証と配置の必須ファイルに `VistaRunCon.exe` を追加

### 2. 最初の LocalAPI クライアントが必ずハングする（名前付きパイプ）

go-winio の `ListenPipe` は、パイプ名を確保するために SYNCHRONIZE だけを持つ「最初の」インスタンスを作る。
Win7 以降の NPFS ではこのインスタンスが切断状態で始まるが、Vista では待ち受け状態のまま残る。
そのため、最初のクライアント（`tailscale status` など）が誰も読まないインスタンスに接続して止まる。

- プローブ `npprobe.c` で確認した。何もしないと最初のクライアントはダミーのインスタンスに接続してしまい、`FSCTL_PIPE_DISCONNECT` を発行すると `ERROR_PIPE_BUSY` (231) を返して正しいインスタンスに再試行する
- Go は `LoadLibraryExW` / `GetProcAddress` で ntdll を直接解決するので、VxKex の DLL リライト（KxNt）は効かない
- 対処: **`KexDll/ntpipe.c`**（新規）。NT 6.0 x64 に限り、`ntdll!NtCreateNamedPipeFile` のシステムコールスタブ
  （`4C 8B D1 B8 xx xx xx xx 0F 05 C3`, 16 バイト境界）を検証したうえでインラインフックする。
  データアクセス権（READ/WRITE/GENERIC_*/MAXIMUM_ALLOWED）のないインスタンスは作成直後に `FSCTL_PIPE_DISCONNECT` して、Win7 と同じ状態にする。
  元のスタブは実行専用ページにコピーして呼ぶ。x86 は何もしない

### 3. sshd-session がアクセス違反で落ちる（CRYPT_STRING_STRICT）

OpenSSH は fd 状態の引き継ぎで `CryptStringToBinaryA(..., CRYPT_STRING_BASE64 | CRYPT_STRING_STRICT, ...)` を呼ぶ。
Vista の crypt32 は `CRYPT_STRING_STRICT` (0x20000000, Win7+) を知らないので、エラー 13 で失敗する。
その結果、未初期化の値が fd 番号として使われて 0xC0000005 で落ちる（ダンプ: `fd_decode_state` で fd index 0x502d に書き込み）。

- 対処: `KexDll/redirects.h` に `crypt32 → kxcryp` を追加
- `KxCryp/crypt32.c`（新規）: `CryptStringToBinaryA/W` から `CRYPT_STRING_STRICT` を外して本物を呼ぶ
- `KxCryp/crypt32fw.c`（新規）: Vista 6.0.6003 の crypt32 の残り 273 エクスポートをすべて転送する

### 4. ユーザーセッションを作れない（CreateProcessAsUserW error 1349）

S4U の `LsaLogonUser` が返すトークンは偽装トークン。Win7 の `CreateProcessAsUserW` は偽装トークンを内部でプライマリに変換するが、
Vista は `ERROR_BAD_TOKEN_TYPE` (1349) を返す。そのため `fork of unprivileged child failed` で切断される。

- 対処: **`KxAdvapi/procuser.c`**（新規）。`CreateProcessAsUserA/W` の受け取ったトークンが `TokenImpersonation` なら、
  `DuplicateTokenEx(..., TokenPrimary)` してから本物を呼ぶ（Win7 と同じ動作）。転送定義は `forwards.c` から外した

### 5. 運用上の対処（VxKex の変更ではない）

| 症状 | 原因 | 対処 |
|---|---|---|
| sshd が `UNPROTECTED PRIVATE KEY FILE` / `Bad owner` で止まる | `ssh-keygen -A` で作った鍵の ACL に作成ユーザーが残る | `icacls /inheritance:r`, SYSTEM と Administrators のみ, 所有者は Administrators（セットアップスクリプトで実施） |
| sftp: `cannot stat sftp-server.exe`, 対話シェル: exit 9009 | OpenSSH のディレクトリが PATH に無い | システム PATH に `C:\OpenSSH` を追加し、`Subsystem sftp` を絶対パスにする |
| 対話シェルの画面が U+FFFD で埋まる | Vista の ssh-shellhost（画面スクレイプ方式）が DBCS (cp932) のセルを正しく読めない | `HKLM\Software\Microsoft\Command Processor\AutoRun` = `if defined SSH_CLIENT chcp 437 >nul`（SSH セッションのときだけ） |

### 影響なしと判断したログ

- `wingoes.com.StartRuntime(0) failed`（COM セキュリティ初期化）と winhttp `GetProxyForURL` の `ERROR_INVALID_PARAMETER`: どちらも動作に影響なし
- health 警告 `dns-os: getting OS base config is not supported`: userspace-networking では MagicDNS を OS に設定しないため。IP で接続すれば問題ない

## インストール手順（Vista 側）

前提: 管理者のコマンドプロンプト。VxKex_Vista を `VxKexSetup.exe` でインストール済みであること（2.0.1.2234 以前の `install.bat` 版でも可）。

1. **Tailscale 1.42.0 のバイナリ** を `C:\Tailscale\` に置く（無改変, wintun.dll は不要）。
   公式インストーラー `tailscale-setup-1.42.0.exe`（SHA-256 `5240b5c4f03f6c305f465127b15066c4426df4b223c2c0e94257e2274d20b688`, Tailscale Inc. 署名）は WiX Burn バンドルになっている。
   中の `amd64.msi` を 7-Zip で展開すると、ファイルが内部名で出てくるので名前を変える:

   | MSI 内の名前 | 配置名 | SHA-256 |
   |---|---|---|
   | `ClientCmd` | `tailscale.exe` | `d96f793662ec3a5476114ab71604056b36c52e3e12846bf2ace5ff0ac470ac8c` |
   | `Service` | `tailscaled.exe` | `bc31e3091947ce3d789879d1949b14cf74ceedb43a26843de68ca2896ae3ee40` |

   別のマシンで `tailscale-setup-1.42.0-amd64.msi` を `msiexec /a` で展開してもよい。

2. **Win32-OpenSSH 10.4.0.0p1-Preview** の `OpenSSH-Win64.zip`（PowerShell/Win32-OpenSSH Releases から入手, SHA-256 `b67ff8becd203502190ec42ac7787c24c2cd3325ed7700485fe7a1c83d2a7957`）を展開し、中身を `C:\OpenSSH\` に置く

3. 接続元 PC の公開鍵（例: `id_ed25519.pub`）を Vista にコピーし、次を実行する:

   ```bat
   "C:\Program Files\VxKex\TailscaleSSH\Setup-TailscaleSSH.cmd" C:\path\to\id_ed25519.pub
   ```

   スクリプトが行うこと:
   - 13 個の exe について KexCfg で VxKex を有効化する（CUI なので VistaRunCon が自動で選ばれる）
   - `Tailscaled` 起動時タスクを作る
   - PATH と cmd の AutoRun を設定する
   - ホスト鍵を作り、ACL を設定し、`administrators_authorized_keys` を作る
   - `sshd` サービスを作って起動する

4. tailnet にログインする:

   ```bat
   C:\Tailscale\tailscale.exe up --unattended --hostname=%COMPUTERNAME%
   ```

   表示される URL を任意の端末で開いて承認する。`tailscale ip -4` で tailnet IP を確認できる。

5. 一度再起動する（サービスに新しい PATH を反映させるため）

6. 接続元から接続する:

   ```sh
   ssh Administrator@<tailnet IP>
   ```

   `/C:/...` 形式のパスを使えば sftp もそのまま使える

解除するときは `Uninstall-TailscaleSSH.cmd` を実行する。Tailscale の状態、ホスト鍵、バイナリは残る。

### 実機 T480s に入れる前に

- 実機ではまだ検証していない。VM の NIC は e1000 で、実機の有線 NIC は I219-V。Tailscale は userspace なので NIC ドライバーには依存しないが、ネットワーク接続そのものは必要
- 変更点はユーザーモード DLL、IFEO、タスク、サービスだけで、ブート構成やドライバーには触れない。
  それでも Windows 10 側からオフラインで戻す手順を先に確認しておく:
  - IFEO の `Debugger` / `VerifierDlls` を削除する
  - `Tailscaled` タスクと `sshd` サービスを無効にする
  - System32 の `KexDll.dll` / `KxCryp.dll` / `KxAdvapi.dll` を以前のものに戻す
- `PasswordAuthentication yes` のままなので、tailnet の ACL で接続元を絞るか、公開鍵を入れたあとで `no` に変更することを推奨する

## 検証メモ

- 作業用スクリプトと一時ファイルは `.tmp_tailscale/`（Git 管理外）に置いた。パスワード、Tailscale の状態ファイル、秘密鍵はリポジトリに含めていない
- VM スナップショット: `PreTailscale`（変更前）と `TailscaleSSH-OK`（SSH 動作確認後）
- 参照した OpenSSH ソース（PowerShell/openssh-portable `latestw_all`）: `contrib/win32/win32compat/win32_usertoken_utils.c`, `w32fd.c`, `socketio.c`
