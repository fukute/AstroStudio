# AstroStudio

[English](README.en.md) | **日本語**

天体写真の処理アプリです。デジタルカメラ・天体用カメラの RAW / DNG / FITS をキャリブレーション・
位置合わせ・コンポジットし、画像の調整・タイムラプス・月と惑星のラッキーイメージング・ライブスタック・
極軸合わせまでを 1 つのアプリで行います。

> **AI による生成について**　このリポジトリのソースコード・テスト・ドキュメントは、AI（Anthropic の Claude）が
> 生成したものです。作者は機能の指示と、実際の機材・撮影データでの動作確認を行っています。

画像処理はすべて移植できる C++17 のコア（`Sources/AstroCore`）にあり、画面は C API
（`Sources/AstroCore/include/AstroCore.h`）を呼ぶだけです。macOS と iPhone・iPad の画面は SwiftUI（同じソース）、
Windows・Linux・Android の画面は Qt 6（`apps/qt`）です（iPhone・iPad・Android は今は「画像処理」と「画像の調整」。
[移植の計画](docs/DEVELOPMENT.md#移植の計画)）。

## 主な機能

| 機能 | 内容 |
|---|---|
| キャリブレーション | ダーク・フラット・バイアス・ダークフラット、マスターの作成（シグマクリップほか）、ホット／クールピクセル |
| カラー現像 | RCD・バイリニア・スーパーピクセル、撮影時のホワイトバランス、カメラのカラーマトリクス |
| 位置合わせ・スタック | 星の三角形パターンで回転・移動・子午線反転に対応、外れ値の除外、ベイヤーのままのスタック、数百枚でも一時ファイルで処理 |
| 画像の調整 | ストレッチ・カブリ補正・ノイズ低減・シャープ・デコンボリューション・色の調整・マスク・レイヤーなど |
| 合成 | 比較明・比較暗・加算平均・動体除去・超解像、チャンネル合成（LRGB・SHO・HOO） |
| タイムラプス | RAW の現像、キーフレームでの調整、光跡、H.264・HEVC・ProRes の書き出し |
| 月・惑星 | SER・AVI（OpenDML の 4 GB 超も）・MP4・MOV、良いフレームの選択、合わせる点ごとの位置合わせ、壊れたフレームの除外 |
| ライブスタック | 撮りながら重ねる（フォルダ監視、ZWO・INDI のカメラ、シミュレーター） |
| 極軸合わせ | 天の極付近の写真の解析（プレートソルブ）、回転・レチクル・ドリフトの 3 方式、大気差の補正 |

詳しくは [機能と使い方](docs/MANUAL.md) を見てください。

### 言語 / Language

画面は日本語と英語です。OS の言語が日本語なら日本語、それ以外は英語で表示します。
メニューの **Language / 言語** で切り替えられます（再起動すると切り替わります）。

翻訳を直す・増やすときは `tools/i18n/core_en.tsv`（コア）、`tools/i18n/app_en.tsv`（アプリ、Windows・Linux と共通）、
`tools/i18n/qt_en.tsv`（Windows・Linux だけの文字列）を編集し、`python3 tools/i18n_core.py table`・
`python3 tools/i18n_app.py table`・`python3 tools/i18n_qt.py table` で表を作り直します
（新しい文字列は `wrap` で翻訳の対象にし、`check` で漏れを確認します）。

## ダウンロード

[Releases](https://github.com/fukute/AstroStudio/releases/latest) に Windows・macOS・Linux・Android の実行ファイルと、iPhone・iPad の署名なし IPA があります
（入れ方は各リリースの説明に）。

## 動作環境

* macOS 13 以降、Apple silicon と Intel の Mac（ビルドに Xcode 15 以降）
* Windows 10・11（64 ビット）（ビルドに Visual Studio 2022 または 2026、Qt 6.8 以降、vcpkg）
* Linux（Qt 6.4 以降。Ubuntu 24.04 で確認）
* iPhone・iPad（iOS・iPadOS 16 以降。ビルドに Xcode 15 以降）
* Android 9 以降（64 ビットの ARM。ビルドに Qt 6.8 for Android）

Windows・Linux 版はすべての画面（画像処理・画像の調整・月・惑星・タイムラプス・ライブスタック・極軸合わせ）が使えます。
iPhone・iPad・Android は移植の途中で、今は「画像処理」と「画像の調整」です（[使い方](docs/MANUAL.md#スマートフォンタブレットandroidiphoneipad)、
ビルドは開発者向けメモの [iPhone・iPad](docs/DEVELOPMENT.md#iphoneipadswiftui)・[Android](docs/DEVELOPMENT.md#androidqt-6)）。

## ビルド（macOS）

### 自分の Mac で使う

```bash
git clone <このリポジトリの URL>
cd AstroStudio
tools/build_libraw.sh          # カメラ RAW・DNG の読み込み（LibRaw をソースから作る：初回だけ、1〜2 分）
open AstroStudio.xcodeproj
```

Xcode でスキーム **AstroStudio**、実行先 **My Mac** を選んで ⌘R。

* `tools/build_libraw.sh` の代わりに `brew install libraw` でも動きます（その Mac 用だけ）
* LibRaw がなくても FITS・TIFF だけでビルドできます（`Config/AstroStudio.xcconfig` の LibRaw の 4 行を
  コメントにする）

### 配布用（Apple silicon と Intel の両対応）

```bash
tools/build_mac_app.sh
```

`build/AstroStudio.app` と `build/AstroStudio-<バージョン>-macOS.zip` ができます（Xcode が必要です。
`xcode-select` が Command Line Tools を指していても、入っている Xcode を自動で使います）。両方の CPU 用で、LibRaw を
アプリに組み込んでいるので、Homebrew のない Mac でもそのまま動きます。Intel の Mac の上でも同じように実行できます。

Developer ID の署名をしていないため、ほかの Mac で初めて開くときは macOS に止められます。
一度開こうとしたあと、システム設定 ＞ プライバシーとセキュリティ ＞「このまま開く」で開けます。

Xcode で両対応にするときは、`tools/build_libraw.sh` のあと `Config/AstroStudio.xcconfig` の
`ASTRO_ARCHS` を `arm64 x86_64` にしてください（Release が両対応になります）。

### ビルドの設定

* ターゲット：`AstroStudio`（アプリ）、`core_tests`（コアのテスト）、`stack_stress`（大量フレームのテスト）
* C++ は Debug でも最適化（-O2）しています（画像処理が実用的な速さで動くように）
* 署名は「Sign to Run Locally」、App Sandbox と Hardened Runtime は無効です
* `PRODUCT_BUNDLE_IDENTIFIER` は `com.example.AstroStudio` です。必要に応じて変えてください
* ソースファイルを追加したときは Xcode で追加するか、`python3 tools/generate_xcodeproj.py` で
  プロジェクトを作り直します（設定はこのスクリプトにあります）
* `Package.swift`（Swift Package として Xcode で開く方法）も使えます（Mac だけ。iPhone・iPad は `AstroStudio.xcodeproj` の
  スキーム「AstroStudio iOS」。フォルダーごと Xcode で開くと Package.swift として開かれることがあるので、`AstroStudio.xcodeproj` を開きます）

## ビルド（Windows・Visual Studio）

Visual Studio のプロジェクトとして開けます（CMake のプロジェクトです）。用意するもの：

* Visual Studio 2022 または 2026（「C++ によるデスクトップ開発」。vcpkg と CMake も一緒に入ります）
* Qt 6.8 以降の **MSVC 版**（[Qt のインストーラー](https://www.qt.io/download-qt-installer-oss) で「MSVC 2022 64-bit」。
  **MinGW 版は Visual Studio では使えません**）。`C:\Qt` に入れれば自動で見つかります。ほかの場所なら環境変数 `QTDIR` を
  そのフォルダ（例 `C:\Qt\6.12.1\msvc2022_64`）にし、Visual Studio を開き直します
* LibRaw と zlib は `vcpkg.json` から自動で入ります（初回の構成で数分）

**Visual Studio で開く（おすすめ）**：「ローカル フォルダーを開く」でこのフォルダを開き、上の構成で **windows** を選んで
（Visual Studio 2022・2026 のどちらでも使えます）、スタートアップ項目 **AstroStudio.exe** を実行します。
最初の構成で vcpkg が LibRaw をビルドするので数分かかります。

**ソリューション（.sln）を作る**：「x64 Native Tools Command Prompt」で

```bat
cmake --preset windows-vs2026
start build\windows-vs2026\AstroStudio.sln
```

（Visual Studio 2022 は `windows-vs2022`。スタートアップ プロジェクトは AstroStudio になっています。構成を Release にして F5。）
コマンドだけでビルドするときは `cmake --build --preset windows-vs2026`、テストは `ctest --preset windows-vs2026`。

うまくいかないとき：

* **「Qt 6 … was not found, so AstroStudio.exe cannot be built」で構成が止まる**：Qt が見つかっていません。メッセージに
  探した場所と理由が出ます。「QTDIR is Qt for MinGW」なら、入っているのは MinGW 版で、Visual Studio では使えません。
  Qt のメンテナンス ツールで同じ版に「MSVC 2022 64-bit」を足すか、環境変数 `QTDIR` をそのフォルダ
  （`bin\windeployqt.exe` があるフォルダ）にして Visual Studio を開き直し、「プロジェクト → キャッシュを削除して再構成」。
  `C:\Qt` に入れた Qt は `QTDIR` がなくても自動で探します（いちばん新しい版）。コアとテストだけをビルドするときは
  `-DASTRO_BUILD_APP=OFF`
* `MSB8020`（Visual Studio 2022 (v143) のビルド ツールが見つからない）：Visual Studio のバージョンと違う構成を選んでいます。
  「フォルダーを開く」では **windows**、.sln では入っている Visual Studio の版の構成を使ってください
* `vcpkg install failed`：`build\<構成>\vcpkg-manifest-install.log` に理由があります
* 構成を変えたあとに「generator … does not match」と出たら、`build\<構成>` フォルダを消すか、メニュー
  「プロジェクト → キャッシュを削除して再構成」

ビルドすると `AstroStudio.exe`（例 `build\windows\apps\qt\AstroStudio.exe`）の隣に Qt の DLL がコピーされるので、ダブルクリックでも起動できます。
配布用のフォルダは、空のフォルダに exe をコピーして `windeployqt --release --qmldir apps\qt\qml <そのフォルダ>\AstroStudio.exe` で作ります。
GitHub Actions でも毎回ビルドしていて、各実行の Artifacts の **AstroStudio-windows-x64** をそのまま使えます。

## ビルド（Linux）

```bash
sudo apt install cmake ninja-build libraw-dev zlib1g-dev pkg-config qt6-base-dev qt6-declarative-dev \
  qml6-module-qtquick-controls qml6-module-qtquick-layouts qml6-module-qtquick-dialogs \
  qml6-module-qtquick-templates qml6-module-qtquick-window qml6-module-qtqml-workerscript qml6-module-qtcore
cmake --preset linux && cmake --build --preset linux
build/linux/apps/qt/AstroStudio
```

## コアだけのビルドとテスト（macOS・Linux・Windows）

```bash
cmake -S . -B build/cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build/cmake -j
ctest --test-dir build/cmake --output-on-failure
```

LibRaw は `tools/build_libraw.sh` で作ったもの（`ThirdParty/LibRaw`）、なければ pkg-config（Linux：
`libraw-dev`）や vcpkg（Windows：`vcpkg.json`）のものを使います。Qt 6 が見つかると Qt の画面（`apps/qt`）も作ります
（`-DASTRO_BUILD_APP=OFF` で作りません）。テストの内容は [開発者向けメモ](docs/DEVELOPMENT.md#テスト) にあります。

## ドキュメント

* [機能と使い方](docs/MANUAL.md)
* [開発者向けメモ](docs/DEVELOPMENT.md)（設計・コンポーネントの追加方法・テスト・移植の計画）
* [変更履歴](docs/CHANGELOG.md)

英語版：[README](README.en.md)・[Features and usage](docs/en/MANUAL.md)・[Developer notes](docs/en/DEVELOPMENT.md)・
[Changelog](docs/en/CHANGELOG.md)（日本語版から訳したものです。ドキュメントを直すときは両方を直します）

## ライセンス

[MIT License](LICENSE)。使っているほかのソフトウェア（LibRaw、d3-celestial の星のデータなど）については
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) を見てください。
