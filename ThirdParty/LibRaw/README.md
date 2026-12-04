# LibRaw（ソースからビルドしたもの）

`tools/build_libraw.sh` を実行すると、ここに LibRaw の静的ライブラリとヘッダーができます
（`lib/libraw_r.a`、`include/libraw/`、ライセンスファイル）。これらは git には入れません。

* macOS：Apple silicon と Intel の両対応（arm64＋x86_64）、macOS 13 以降用
* Linux：その環境の CPU 用（CMakeLists.txt が使います）

ここにライブラリがあると、Xcode（`Config/AstroStudio.xcconfig`）・`Package.swift`・`CMakeLists.txt` は
Homebrew の LibRaw より先にこちらを使います。アプリは Homebrew のない Mac でも動きます。

LibRaw は LGPL 2.1 と CDDL 1.0 のデュアルライセンスです。AstroStudio は改変せずに CDDL 1.0 で使い、
静的にリンクします。ソースは https://github.com/LibRaw/LibRaw （スクリプトが使うタグ：0.22.3）。
