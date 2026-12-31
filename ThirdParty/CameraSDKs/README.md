# そのほかのカメラの SDK（Windows）

[English](#other-camera-sdks-windows--english) | **日本語**

QHY（PoleMaster も）・SVBONY・ToupTek とその系列（Altair・OGMA・RisingCam など）の SDK の、**64 bit 用の DLL** をこのフォルダの中の
`x64` という名前のフォルダに置くと、ビルドのたびに `AstroStudio.exe` の隣にコピーされます。SDK をそのまま展開しても構いません。
これらは git には入れません。

| カメラ | DLL |
|---|---|
| QHY・PoleMaster | `qhyccd.dll`（一緒に入っている DLL も） |
| SVBONY | `SVBCameraSDK.dll` |
| ToupTek 系 | `toupcam.dll`・`altaircam.dll`・`ogmacam.dll`・`nncam.dll` など |

* ビルドに SDK は要りません。`AstroStudio.exe` の隣に手で置くか、ライブスタックの「接続の設定」でフォルダを選んでも同じです
* カメラの USB ドライバー（メーカーのインストーラー）も必要です

---

## Other camera SDKs (Windows) — English

Put the **64-bit DLLs** of the SDKs of QHY (PoleMaster too), SVBONY, ToupTek and its brands (Altair, OGMA, RisingCam …) into a folder
named `x64` in here, and each build copies them next to `AstroStudio.exe`; an SDK may be unzipped here as it is. None of it goes into git.
QHY: `qhyccd.dll` and the DLLs that come with it; SVBONY: `SVBCameraSDK.dll`; ToupTek: `toupcam.dll`, `altaircam.dll`, `ogmacam.dll`,
`nncam.dll` …

The SDKs are not needed to build. The DLLs may also be copied next to `AstroStudio.exe` by hand, or their folder chosen in "Connection
settings" of Live Stack. The maker's USB driver is needed as well.
