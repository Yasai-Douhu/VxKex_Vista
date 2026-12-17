# VxKex Vista 2.0.1.2234

Windows Vista x64 で Tailscale 1.42.0（userspace networking）と Win32-OpenSSH 10.4 を動かし、tailnet IP 経由で SSH 接続できるようにしました。

## 主な変更

- **VistaRunCon.exe**（新規）: VistaRun のコンソール版。PE サブシステム 6.1 以降の CUI プログラムをコンソールと標準ハンドルを保ったまま起動します。KexCfg は CUI の対象に自動でこちらを選びます。
- **KexDll**: go-winio が作る名前付きパイプのダミーインスタンスを、作成直後に切断します（NT 6.0 x64 のみ, `ntdll!NtCreateNamedPipeFile` をフック）。Win7 と同じ動作になり、Tailscale LocalAPI の最初の接続がハングしなくなります。
- **KxCryp**: crypt32 をリダイレクト対象に追加しました。`CryptStringToBinaryA/W` は `CRYPT_STRING_STRICT`（Win7+）を無視します。残りの crypt32 エクスポートはすべて転送します。
- **KxAdvapi**: `CreateProcessAsUserA/W` が偽装トークンを受け取ったら、プライマリトークンに複製してから呼び出します（Win7 と同じ動作）。
- **TailscaleSSH**（同梱, 任意）: Tailscale と OpenSSH を構成するセットアップ / アンインストールスクリプトと `sshd_config`。Tailscale と OpenSSH 本体は同梱していません。

## 検証範囲

- VMware の Windows Vista Ultimate x64 SP2（6.0.6003, 日本語）。2.0.0.2233 からの更新インストール、`Setup-TailscaleSSH.cmd`、再起動の順に確認しました。
- 再起動後に Tailscaled タスクと sshd サービスが自動で起動することを確認しました。
- 別の tailnet 端末から tailnet IP へ公開鍵認証で SSH ログインできることを確認しました（コマンド実行、pty 付き対話シェル、sftp の put/get）。
- `tailscale up` によるログイン（ブラウザ承認）、`tailscale status`、`tailscale ip`、DERP 経由の `tailscale ping` を確認しました。
- 実機（ThinkPad T480s など）と Server 2008 は未検証です。x86 側は、変更したモジュールをビルドし、エクスポートを確認したところまでです。

詳細な原因の解析と手順は [tailscale-ssh-vista.md](tailscale-ssh-vista.md) にまとめています。

## 既知の制限

- Tailscale は 1.42.0（Go 1.20 ビルド）までが対象です。Go 1.21 以降のビルドは Vista をサポートしていません。
- wintun（TUN モード）は使えません。userspace networking のため、MagicDNS は OS に設定されません。接続には tailnet IP を使ってください。
- ssh-shellhost は DBCS コードページのコンソールを正しく描画できません。セットアップスクリプトが SSH セッションのときだけ `chcp 437` を設定します。
- Tailscale SSH（`tailscale up --ssh`）は Windows では使えません。

## インストール

ZIP を展開し、同梱の `install.bat` を実行してください。Tailscale と SSH の構成手順は `C:\VxKex\TailscaleSSH\README.md` を参照してください。

タグと配布版番号は `v2.0.1.2234` / `2.0.1.2234` です。ZIP の SHA256 は同梱するチェックサムファイルで確認できます。
