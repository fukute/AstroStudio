# Player One Camera SDK（Windows）

[English](#player-one-camera-sdk-windows--english) | **日本語**

Player One Astronomy の「Camera SDK」の Windows 版（Player One のサイトのソフトウェアのページ）を、このフォルダに展開してください。
フォルダの名前や深さはそのままで構いません（例：`ThirdParty/PlayerOne/PlayerOne_Camera_SDK/lib/x64/PlayerOneCamera.dll`）。
これらは git には入れません。

* ビルドのたびに、64 bit 用の `…/x64/PlayerOneCamera.dll` が `AstroStudio.exe` の隣にコピーされます
* ビルドに SDK は要りません。アプリは起動後に `AstroStudio.exe` の隣（なければ PATH）の `PlayerOneCamera.dll` を読み込みます。
  手で `AstroStudio.exe` の隣に置いても同じです
* カメラを USB で使うには、Player One のカメラドライバー（Windows 用のインストーラー）も入れてください
* 32 bit 用（`x86`）の DLL は使えません

SDK のライセンスは Player One のものです（SDK に付いている文書を見てください）。

---

## Player One Camera SDK (Windows) — English

Unzip Player One Astronomy's "Camera SDK" for Windows (the software page of Player One's site) into this folder. The
names and depth of the folders do not matter (e.g. `ThirdParty/PlayerOne/PlayerOne_Camera_SDK/lib/x64/PlayerOneCamera.dll`).
None of it goes into git.

* Each build copies the 64-bit `…/x64/PlayerOneCamera.dll` next to `AstroStudio.exe`
* The SDK is not needed to build. The app loads `PlayerOneCamera.dll` next to `AstroStudio.exe` (or from the PATH)
  when it runs; copying it there by hand works the same
* To use the camera over USB, also install Player One's camera driver (the Windows installer)
* The 32-bit (`x86`) DLL cannot be used

The SDK is licensed by Player One (see the documents in the SDK).
