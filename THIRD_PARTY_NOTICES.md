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

LibRaw is optional (`ASTRO_LIBRAW_*` in `Config/AstroStudio.xcconfig`); without it the app reads FITS and TIFF.

```
LibRaw: Copyright (C) 2008-2025 LibRaw LLC (info@libraw.org)
Based on dcraw by Dave Coffin.
```

## Libraries that are not included (system libraries, or loaded at run time)

| Library | Used for | License | How |
|---|---|---|---|
| [zlib](https://zlib.net/) | compressed FITS / INDI images | zlib license | system library |
| ZWO ASI Camera SDK (`libASICamera2`) | ZWO cameras | ZWO's SDK license | not distributed: loaded at run time when the user has installed it |

INDI is used only as a network protocol (XML over TCP); no INDI code is included.
