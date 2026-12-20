# Third-party notices

AstroStudio contains or uses the following third-party material.

## d3-celestial (star data of the polar alignment)

`Sources/AstroCore/polar/PoleCatalog.cpp` is generated from `stars.14.json` of
[d3-celestial](https://github.com/ofrohn/d3-celestial) (stars of the Hipparcos catalogue, ESA 1997):
only the stars with |declination| ≥ 70° down to magnitude 10.5, and the names of some of them.

```
Copyright (c) 2015, Olaf Frohn
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

* Redistributions of source code must retain the above copyright notice, this
  list of conditions and the following disclaimer.

* Redistributions in binary form must reproduce the above copyright notice,
  this list of conditions and the following disclaimer in the documentation
  and/or other materials provided with the distribution.

* Neither the name of the copyright holder nor the names of its
  contributors may be used to endorse or promote products derived from
  this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

## LibRaw (camera RAW / DNG files)

[LibRaw](https://www.libraw.org/) is dual licensed under the LGPL 2.1 and the CDDL 1.0. Its source is not
in this repository. It is used in one of two ways:

* `tools/build_libraw.sh` downloads the unmodified source (https://github.com/LibRaw/LibRaw, tag 0.22.3)
  and builds a static library that is linked into the app, used under the **CDDL 1.0**. The app built by
  `tools/build_mac_app.sh` carries LibRaw's licence files (`Contents/Resources/Licenses`). The source of
  LibRaw is available at the address above.
* Homebrew's `libraw`, linked dynamically (development builds on one Mac).
* Windows (`vcpkg.json`): vcpkg builds the unmodified LibRaw 0.22 from source and it is linked statically
  into `AstroStudio.exe`, used under the **CDDL 1.0**, with its dependencies Jasper (JasPer License),
  Little CMS (MIT) and zlib (zlib license). Linux: the distribution's `libraw` (linked dynamically).

LibRaw is optional (`ASTRO_LIBRAW_*` in `Config/AstroStudio.xcconfig`); without it the app reads FITS and TIFF.

```
LibRaw: Copyright (C) 2008-2025 LibRaw LLC (info@libraw.org)
Based on dcraw by Dave Coffin.
```

## stb_image (JPEG and PNG files)

[stb_image](https://github.com/nothings/stb) by Sean Barrett is in `ThirdParty/stb/stb_image.h` (v2.34, unchanged) and
is compiled into the core (`Sources/AstroCore/io/JpegIO.cpp`). It is in the public domain, or under the MIT licence,
whichever you prefer (`ThirdParty/stb/LICENSE`).

```
Copyright (c) 2017 Sean Barrett
Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
of the Software, and to permit persons to whom the Software is furnished to do
so, subject to the following conditions:
The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.
THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Qt 6 (the Windows / Linux app, apps/qt)

The app for Windows and Linux uses [Qt 6](https://www.qt.io/) (Qt Core, Gui, Qml, Quick, Quick Controls,
Quick Dialogs, Concurrent) under the **GNU LGPL version 3**. Qt is linked dynamically: the Windows package
carries the unmodified Qt DLLs, which can be replaced by other builds of the same Qt version. The source of
Qt is available at https://download.qt.io/official_releases/qt/ and https://code.qt.io/.

```
Qt: Copyright (C) The Qt Company Ltd. and other contributors.
Licensed under the GNU Lesser General Public License version 3 (https://www.gnu.org/licenses/lgpl-3.0.html).
```

## Libraries that are not included (system libraries, or loaded at run time)

| Library | Used for | License | How |
|---|---|---|---|
| [zlib](https://zlib.net/) | compressed FITS / INDI images | zlib license | system library (Windows: static, from vcpkg) |
| Microsoft Visual C++ runtime | the Windows app | Microsoft's redistribution terms | the DLLs next to `AstroStudio.exe` (redistributable files of Visual Studio) |
| ZWO ASI Camera SDK (`libASICamera2`) | ZWO cameras | ZWO's SDK license | not distributed: loaded at run time when the user has installed it |

INDI is used only as a network protocol (XML over TCP); no INDI code is included.
