# LibRaw（ソースからビルドしたもの）

[English](#libraw-built-from-source--english) | **日本語**

`tools/build_libraw.sh` を実行すると、ここに LibRaw の静的ライブラリとヘッダーができます
（`lib/libraw_r.a`、`include/libraw/`、ライセンスファイル）。これらは git には入れません。

* macOS：Apple silicon と Intel の両対応（arm64＋x86_64）、macOS 13 以降用
* Linux：その環境の CPU 用（CMakeLists.txt が使います）

ここにライブラリがあると、Xcode（`Config/AstroStudio.xcconfig`）・`Package.swift`・`CMakeLists.txt` は
Homebrew の LibRaw より先にこちらを使います。アプリは Homebrew のない Mac でも動きます。

LibRaw は LGPL 2.1 と CDDL 1.0 のデュアルライセンスです。AstroStudio は改変せずに CDDL 1.0 で使い、
静的にリンクします。ソースは https://github.com/LibRaw/LibRaw （スクリプトが使うタグ：0.22.3）。

---

## LibRaw (built from source) — English

Running `tools/build_libraw.sh` puts a static LibRaw library and its headers here (`lib/libraw_r.a`,
`include/libraw/`, the license files). They are not committed to git.

* macOS: for Apple silicon and Intel (arm64 + x86_64), macOS 13 or later
* Linux: for the CPU of that machine (used by CMakeLists.txt)

When the library is here, Xcode (`Config/AstroStudio.xcconfig`), `Package.swift` and `CMakeLists.txt` use it before
Homebrew's LibRaw, and the app runs on Macs without Homebrew.

LibRaw is dual licensed under the LGPL 2.1 and the CDDL 1.0. AstroStudio uses it unmodified under the CDDL 1.0 and
links it statically. Source: https://github.com/LibRaw/LibRaw (the tag the script uses: 0.22.3).
