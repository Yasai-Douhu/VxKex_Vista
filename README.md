# VxKex_Vista

[![Target OS](https://img.shields.io/badge/Target%20OS-Windows%20Vista%20SP2%20%7C%20Server%202008%20SP2-blue.svg)](https://github.com/Yasai-Douhu/VxKex_Vista)
[![Architecture](https://img.shields.io/badge/Architecture-x64%20%7C%20x86%20(WOW64)-success.svg)](https://github.com/Yasai-Douhu/VxKex_Vista)
[![Based on](https://img.shields.io/badge/Based%20on-VxKex--NEXT-orange.svg)](https://github.com/YuZhouRen86/VxKex-NEXT)
[![License](https://img.shields.io/badge/License-MIT%20%2F%20LGPL-green.svg)](https://github.com/Yasai-Douhu/VxKex_Vista)

**VxKex_Vista** は、[YuZhouRen86 氏による VxKex-NEXT](https://github.com/YuZhouRen86/VxKex-NEXT) をベースとし、**Windows Vista SP2** および **Windows Server 2008 SP2 (NT 6.0)** 向けに特化移植・機能拡張を行った API 拡張・互換性レイヤー (Compatibility Layer) です。

- 本来 Windows 7 / 8 / 8.1 / 10 / 11 専用となっているモダンなアプリケーションを、Windows Vista / Server 2008 環境上で動作可能にします。
- **本プロジェクトは試験段階であるため、安定動作しない可能性があります。インストールは自己責任でお願いします。**
- x64版と、x64 Windows 上で動作する x86/WOW64 版の互換コンポーネントを同梱しています。

---

## 🌟 VxKex_Vista でできること (主な機能)

### 1. 🚀 モダンアプリケーションの実行サポート
- Windows 7 以降で追加された Win32 API / NT Native API をエミュレート・スタブ実装・安全に転送。
- 特定のモダンアプリケーション や Chromium ベースのアプリ、最新のユーティリティなどの動作を可能にします。

### 2. 🎭 柔軟な OS バージョン偽装 (OS Version Spoofing)
- アプリケーションが `GetVersion`, `GetVersionEx`, `RtlGetVersion` を呼び出した際に、任意の OS バージョンとして応答させることができます。
- **偽装対応バージョン**:
  - Windows 7 (NT 6.1)
  - Windows 8 (NT 6.2)
  - Windows 8.1 (NT 6.3)
  - Windows 10 (NT 10.0)
  - Windows 11
- アプリケーション側の OS バージョンチェックによる起動制限を回避できます。

### 3. 🖱️ エクスプローラー右クリック「プロパティ」統合 (KexShlEx)
- 実行ファイル (`.exe`) やショートカット (`.lnk`) の右クリックメニューから「プロパティ」を開くと、専用の **「VxKex」タブ** が追加されます。
- GUI から「VxKex の有効化」「偽装する OS バージョンの選択」「拡張オプションの切り替え」が可能です。

### 4. 🔄 子プロセスへの自動伝播 (Process Propagation)
- 親プロセスから起動された子プロセス（インストーラから起動される本体、ランチャーから起動されるゲーム、ブラウザのマルチプロセスなど）に対しても、自動的に VxKex のフックと互換レイヤーが引き継がれます。
- `NtCreateUserProcess` および `NtOpenKey` のインテリジェントなインターセプトにより、シームレスなマルチプロセス動作を実現しています。

### 5. ⚙️ Windows Vista (NT 6.0) 特化のアーキテクチャ最適化
- **`kernelbase.dll` 不在への完全対応**: Windows 7 以降で導入された `kernelbase.dll` は Vista には存在しません。VxKex_Vista ではエクスポート転送定義を Vista ネイティブの `kernel32.dll` / `advapi32.dll` へ再ルーティングし、クラッシュを防ぎます。
- **x64 / x86 (WOW64) の安定動作**: 64-bit OS 上の 64-bit ネイティブアプリおよび 32-bit (WOW64) アプリの双方で正確なローダーフックと初期化判定を行います。
- **多岐にわたる拡張レイヤー**:
  - `KxBase` (Kernel32 / KernelBase 拡張)
  - `KxNt` (NTDLL / Native API 拡張)
  - `KxUser` (User32 / GDI32 拡張)
  - `KxAdvapi` (Advapi32 拡張)
  - `KxCom` (COM / OLE 拡張)
  - `KxCrt` (C ランタイム拡張)
  - `KxCryp` (暗号化 Bcrypt / Crypt32 拡張)
  - `KxDw` (DirectWrite 拡張)
  - `KxDx` (DirectX / DXGI / D3D11 拡張)
  - `KxMi` (Media Foundation 拡張)
  - `KxNet` (ネットワーク拡張)
  - `KxSChanl` (Schannel 拡張)
  - `KxUia` (UI Automation 拡張)

### 6. 現在動作が確認されているアプリケーション (2026/09/28 時点)
- Sublime Text Build 4213
- Notepad++ (Version 8.9.7)
- Visual Studio Code (Version 1.139.1)
- Obsidian (Version 1.13.7)
- Git (Version version 2.55.0.windows.5)


---

## 💻 動作要件 (System Requirements)

- **対応 OS**:
  - Windows Vista SP2 (x64)
  - Windows Server 2008 SP2 (x64)
- **推奨環境**:
  - Windows Update で提供された最新のサービスパックおよびセキュリティ更新プログラムが適用されていること
  - 管理者権限 (インストールおよび IFEO 設定の変更に必要)

---

## 📦 インストール & 使い方

### インストール方法
1. リリースページから **`VxKexSetup.exe`** をダウンロードして実行します（UAC の確認が表示されます）。
2. インストール先（既定: `C:\Program Files\VxKex`）と「スタート メニューにショートカットを作成」を確認し、**Install** を押します。
   - インストール先に本体、`System32` / `SysWOW64` に `KexDll.dll` などが配置され、シェル拡張と「プログラムと機能」への登録が行われます。
   - 更新・修復も同じ `VxKexSetup.exe` を実行します。旧版の `C:\VxKex` から Program Files への移動にも対応しており、IFEO の起動設定（VistaRun）は新しい場所へ書き換えられます。
3. サイレント実行: `VxKexSetup.exe --silent --install [--target "<フォルダ>"]`

### 基本的な使い方

Java 17 以降の JDK を使う場合は、[Java 17–25 の設定手順](docs/java-17-25-vista.md)を参照してください。

Google Antigravity を使う場合は、[Antigravity 2.42.0 の手順と注意点](docs/antigravity-vista.md)を参照してください（インストールには C: に約 1.6 GB の空きが必要です）。

#### プロパティダイアログから設定する
1. 起動させたいアプリケーションの実行ファイル (`.exe`) またはショートカットを右クリックし、**「プロパティ」** を選択します。
2. **「VxKex」タブ** を開きます。
3. **「Enable VxKex NEXT for this program」** にチェックを入れます。
4. **「Report a different version of Windows」** ドロップダウンから、アプリケーションが要求するバージョン（例: Windows 10）を選択します。
5. 「適用」をクリックしてプロパティを閉じ、アプリケーションを通常通り起動します。

### VxKexLdr で一時的に有効化して起動する
設定を変更せずに 1 回だけ VxKex を有効にして起動したい場合は、スタート メニューの **VxKex Loader** を使うか、次のように実行します。

```
"C:\Program Files\VxKex\VxKexLdr.exe" "C:\path\to\app.exe" [引数...]
```

### アンインストール方法
1. 「コントロール パネル」→「プログラムと機能」で **VxKex NEXT for Windows Vista** を選ぶか、スタート メニューの **Uninstall VxKex** を実行します。
2. 「設定を保持する」を選ぶと、各アプリの VxKex 設定を保存したまま削除できます（再インストール時に復元されます）。
3. サイレント実行: `VxKexSetup.exe --silent --uninstall [--remove-settings]`

---

## 🏗️ モジュール構成

```
VxKex_Vista/
├── 00-Common-Headers/    # 全モジュール共通のヘッダー定義
├── 00-Import-Libraries/  # リンク用インポートライブラリ
├── KexDll/               # コア DLL (フックエンジン、バージョン偽装、ログ記録)
├── KexShlEx/             # シェル拡張 DLL (プロパティダイアログの VxKex タブ)
├── VxKexLdr/             # スタンドアロン・ローダー実行ファイル
├── VxKexSetup/           # GUI インストーラ (ペイロード CAB 内蔵)
├── VistaSetup/           # インストール エンジン (KTM トランザクション) と開発用 CLI
├── KexCfg/               # 設定管理ユーティリティ
├── KexGui/               # GUI コンポーネント用ライブラリ
├── KxBase/               # Kernel32 / KernelBase API エミュレーション
├── KxNt/                 # NTDLL ネイティブ API エミュレーション
├── KxUser/               # User32 / GDI32 拡張
├── KxAdvapi/             # Advapi32 拡張
├── KxCom/                # COM / OLE32 拡張
├── KxCrt/                # C Runtime 拡張
├── KxCryp/               # Bcrypt / Crypt32 拡張
├── KxDw/                 # DirectWrite 拡張
├── KxDx/                 # DXGI / D3D11 拡張
├── KxMi/                 # Media Foundation 拡張
├── KxNet/                # ネットワーク API 拡張
├── KxSChanl/             # Schannel 拡張
├── KxUia/                # UI Automation 拡張
├── Installer/            # 配布用インストーラパッケージ
└── build_all.ps1         # 統合ビルドスクリプト
```

---

## 🛠️ 開発者向け情報 (ビルド方法)

本プロジェクトをソースコードからビルドする場合の要件と手順です。

### ビルド要件
- **開発環境**: Visual Studio 2010 (C++ ツールチェーン / MSVC 10.0)
- **SDK**: Windows SDK 7.1

### ビルド手順
PowerShell を管理者権限で起動し、リポジトリルートで以下のスクリプトを実行します:

```powershell
# 全モジュール (x64) のビルド & インストーラパッケージ生成
powershell -ExecutionPolicy Bypass -File .\build_all.ps1

# 32-bit (x86 / WOW64) モジュールのビルド
powershell -ExecutionPolicy Bypass -File .\build_all_x86.ps1
```

ビルドされた成果物は `x64/Release/` および `Win32/Release/` に出力されます。

---

## 🤝 クレジット & 謝辞 (Credits)

- **[YuZhouRen86 (VxKex-NEXT)](https://github.com/YuZhouRen86/VxKex-NEXT)**:
  Windows 7 向けの素晴らしい機能拡張・多言語対応・VxKex 改善の基盤を提供してくださったことに深く感謝いたします。
- **[vxiiduu (VxKex)](https://github.com/vxiiduu/VxKex)**:
  VxKex のオリジナル作者である vxiiduu 氏の革新的なプロジェクトに敬意を表します。

---

## 📄 ライセンス

本プロジェクトはベースとなる VxKex / VxKex-NEXT のライセンス（LGPL / MIT 等）に準拠します。詳細についてはソースコード各ファイルのライセンスヘッダーをご確認ください。
