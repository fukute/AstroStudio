# ZWO ASI Camera SDK（Windows）

[English](#zwo-asi-camera-sdk-windows--english) | **日本語**

ZWO の「ASI Camera SDK」の Windows 版（ZWO のサイトの「Developers」→ SDK）を、このフォルダに展開してください。
フォルダの名前や深さはそのままで構いません（例：`ThirdParty/ZWO/ASI SDK/lib/x64/ASICamera2.dll`）。
これらは git には入れません。

* ビルドのたびに、64 bit 用の `…/x64/ASICamera2.dll` が `AstroStudio.exe` の隣にコピーされます（CMake が自動で探します。
  SDK を入れた後の最初のビルドで CMake の構成がやり直されます）
* ビルドに SDK は要りません。アプリは起動後に `AstroStudio.exe` の隣（なければ PATH）の `ASICamera2.dll` を読み込みます。
  手で `ASICamera2.dll` を `AstroStudio.exe` の隣に置いても同じです
* カメラを USB で使うには、ZWO の「ASI カメラドライバー」（Windows 用のインストーラー）も入れてください
* 32 bit 用（`x86`）の DLL は使えません

SDK のライセンスは ZWO のものです（SDK に付いている文書を見てください）。

---

## ZWO ASI Camera SDK (Windows) — English

Unzip ZWO's "ASI Camera SDK" for Windows (ZWO's site, "Developers" → SDK) into this folder. The names and depth of
the folders do not matter (e.g. `ThirdParty/ZWO/ASI SDK/lib/x64/ASICamera2.dll`). None of it goes into git.

* Each build copies the 64-bit `…/x64/ASICamera2.dll` next to `AstroStudio.exe` (CMake finds it; the first build
  after adding the SDK reconfigures CMake)
* The SDK is not needed to build. The app loads `ASICamera2.dll` next to `AstroStudio.exe` (or from the PATH) when it
  runs; copying `ASICamera2.dll` there by hand works the same
* To use the camera over USB, also install ZWO's "ASI camera driver" (the Windows installer)
* The 32-bit (`x86`) DLL cannot be used

The SDK is licensed by ZWO (see the documents in the SDK).
