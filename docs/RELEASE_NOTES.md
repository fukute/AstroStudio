天体写真の画像処理アプリです。変更点は [変更履歴](https://github.com/fukute/AstroStudio/blob/main/docs/CHANGELOG.md)、使い方は [マニュアル](https://github.com/fukute/AstroStudio/blob/main/docs/MANUAL.md) をご覧ください。

| ファイル | 対象 | 使い方 |
|---|---|---|
| `…-windows-x64.zip` | Windows 10・11（64 ビット） | 展開して `AstroStudio.exe` を実行。署名がないため警告が出たら「詳細情報」→「実行」 |
| `…-macos-universal.zip` | macOS 12 以降（Apple シリコン・Intel） | 展開して「アプリケーション」へ。公証していないため、一度開こうとしたあと システム設定 → プライバシーとセキュリティ →「このまま開く」 |
| `…-linux-x86_64.AppImage` | Linux（x86_64、Ubuntu 22.04 以降の世代） | `chmod +x` して実行（FUSE がないときは `--appimage-extract-and-run`） |
| `…-android-arm64.apk` | Android 9 以降（64 ビット ARM） | 「提供元不明のアプリ」を許可してインストール。すべての画面が使えます。署名の鍵が前の版と違って入らないときは、古い版を削除してから |
| `…-ios-unsigned.ipa` | iPhone・iPad（iOS 16 以降） | **署名なし。そのままでは入りません**。自分の Apple ID で署名して入れるツールを使うか、ソースから Xcode でビルドします |

`SHA256SUMS.txt` でダウンロードしたファイルを確かめられます。iOS 16 では起動しないことがあります。

カメラ（ZWO・Player One・QHY・SVBONY・ToupTek 系・ASCOM・Alpaca・INDI）は模擬の SDK・ドライバーで試したもので、実際のカメラではまだ確かめていません。

---

An image processing app for astrophotography ([changes](https://github.com/fukute/AstroStudio/blob/main/docs/en/CHANGELOG.md), [manual](https://github.com/fukute/AstroStudio/blob/main/docs/en/MANUAL.md)).

* **Windows** (10 / 11, 64-bit): unzip and run `AstroStudio.exe`. Not signed: "More info" → "Run anyway".
* **macOS** (12 or later, Apple silicon and Intel): unzip into Applications. Not notarized: try to open it once, then System Settings → Privacy & Security → Open Anyway.
* **Linux** (x86_64): `chmod +x` and run the AppImage.
* **Android** (9 or later, arm64): install the APK (allow unknown apps); all screens. If it does not install over an older version, remove that one first.
* **iPhone / iPad** (iOS 16 or later): the IPA is **not signed and does not install as it is**; sign it with your own Apple ID, or build it with Xcode. It may not start on iOS 16.

Cameras (ZWO, Player One, QHY, SVBONY, ToupTek brands, ASCOM, Alpaca, INDI) were tested with simulated SDKs and drivers only, not yet with real cameras.
