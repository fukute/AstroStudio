# AstroStudio — developer notes

**English** | [日本語](../DEVELOPMENT.md)

The design (processing flow and components), the tests, and the plan for porting to other operating systems.

> Translated from the Japanese version. The texts of the app and the core are written in Japanese in the source
> code (they are the keys of the translation tables), so the examples below contain Japanese strings.

## Design of the processing flow (components)

Every feature (loading, making masters, corrections, saving, and compositing and post-processing) is implemented
as a **component**, and components are put in any order in a **processing flow** and run. Each step can be
disabled with its check box.

* **Context components** (⚙) … run once for the whole job (loading files, making masters, saving, alignment and
  stacking)
* **Transform components** (▦) … process one image. Before stacking they are applied to every light, after stacking
  (or after "Load one image") to the result image. Consecutive transforms are fused, so each frame is read and
  written only once

The user interface is generated from the parameter definitions of the components, so a new feature needs no UI
code.

The standard flow:

```
1. Load files                 ⚙
2. Make master bias           ⚙
3. Make master dark flat      ⚙
4. Make master dark           ⚙
5. Make master flat           ⚙
6. Dark subtraction           ▦  ┐
7. Flat correction            ▦  ├ processed together, one frame at a time
8. Hot / cold pixel removal   ▦  ┘
9. Save masters               ⚙
10. Save frames               ⚙
```

### Formulas

```
master flat     F = combine_i( s_i · (Flat_i − Offset) )  … s_i: factor matching the brightness of each flat
                F ← F / median_c(F)                        … c: per CFA color (R/G/B)
calibrated      L' = (L − k·D + pedestal) / F              … D: master dark (including bias)
                (with "subtract and keep the bias": L − B − k·D)
```

### Data conventions

* Pixels are float32, the full scale of a 16-bit ADC = 1.0 (negative values are kept after calibration; nothing is
  clipped along the way)
* The Bayer pattern name is the order seen from the first row and column of the data (FITS keeps the row order of
  the file, RAW the orientation of the sensor, without rotation)
* What exceeds the memory limit (default: automatic = 60% of the installed memory, leaving at least 4 GB for the
  system) is stored temporarily in `_astrostudio_work/` in the output folder

### Large numbers of frames (200 or more)

Making masters (and stacking lights) collects the frames in a **FrameStack** before combining them.

1. **Parallel decoding**: RAW / FITS are unpacked in several threads at once (LibRaw uses one thread per file)
2. **Memory first**: as many frames as fit in the memory limit are kept in memory. The sensor's 16-bit data is
   **kept as 16-bit, losslessly** (half of float; about 90 MB per 45-megapixel frame)
3. **Temporary files only for the rest**: raw data without headers, written once
4. **Strip combining**: the image is split into horizontal strips, and only the needed rows are read from the
   temporary files (the read buffer is at most 512 MB; memory use stays constant as the frame count grows)
5. The flat offset (dark flat / bias) is subtracted when reading, so flats can stay 16-bit

Lights are corrected one at a time while the next frame is read ahead and decoded in the background; what does not
fit in memory is written in the background. Whether everything is in memory, partly in temporary files or entirely
in temporary files, the results are bit-identical (confirmed by tests).

### Adding a component

```cpp
class MyTransform : public Component {
public:
    using Component::Component;
    void prepare(ProcessContext& ctx) override { /* preparation; active = false when not needed */ }
    void apply(Image& img, ProcessContext& ctx) override { /* process the image */ }
};

void registerMyComponents(Registry& r) {
    ComponentInfo i;
    i.id = "color.debayer";  i.name = "カラー現像";  i.category = "現像";   // Japanese: the keys of the translation
    i.kind = ComponentKind::Transform;
    i.params = { paramEnum("method", "方式", {{"bilinear","バイリニア"},{"vng","VNG"}}, "vng") };
    registerComponent<MyTransform>(r, i);
}
// add registerMyComponents(reg); to Registry::instance() in Registry.cpp
```

Names, labels and descriptions are written in Japanese and translated at run time: add their English to
`tools/i18n/core_en.tsv` and run `python3 tools/i18n_core.py table` (`python3 tools/i18n_core.py check` lists the
missing ones; CI runs it).


## Tests

The core builds and tests with CMake alone (macOS / Linux / Windows).

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/core_tests
```

`Tests/CoreTests/core_tests.cpp` generates synthetic Bayer frames with bias, dark current, amp glow, hot pixels,
vignetting, dust shadows and cosmic rays as 16-bit FITS, runs the standard flow through the C API and checks:

* Vignetting, dust shadows and amp glow are flattened to within 3–4%; with the flat disabled the dust shadow stays
* No hot pixels remain, the master dark rejects cosmic rays, the master flat is 1.0 per color
* In-memory and work-file processing give identical results; FITS round trip, JSON round trip, cancel, the size
  mismatch error
* Detection of isolated points removes hot pixels without removing star cores
* All FrameStack storage modes (float / 16-bit / temporary files / mixed / strips of one row) × all combine methods
  × with and without normalization give identical results
* Zoomed display: 100% rendering matches the pixel values, zoomed parts and the whole view share the same stretch,
  superpixel colors of Bayer images, the Bayer pattern of cut-outs
* Selection masks: only the masked part is processed and everything after "Remove mask" again; the adjustment
  window's preview (with a mask) matches the sequence; full-resolution cut-out + processing matches the sequence;
  processes using statistics use those of the whole image
* Partial runs reuse the stacked image (and save no files); changing a setting before stacking prevents reuse
* TIFF: libtiff LZW + predictor files, our own 8/16-bit files, the tone detection of "Load one image" (318 formats
  were compared with tifffile and Pillow during development)
* Gradient removal (background unevenness 0.066 → 0.0007, nebulae kept), cut-outs of the zoomed view match the
  sequence (gradient removal within 0.0005, LHE identical), arcsinh (color order, monotonic), masked stretch
  (background as targeted, bright pixels 1/27 of an ordinary stretch), LHE (local contrast ×1.6), HDR (core
  0.95 → 0.37, background unchanged, ratios of details kept)
* Group 4: star FWHM 3.56 px → sharpen 2.78, star sharpen 2.72, deconvolution 2.15 (star flux within ±5%, background
  unchanged); wavelet enhancement does not increase noise; faint stars ×2.2, bright stars ×1.0; excess blue of blue
  halos 0.049 → 0.000
* Compositing: lighten, darken, add, average, weighted average (exposure time, given), removing moving objects,
  motion composite, focus stacking (both sides in focus), translation estimate (12.6, 1.5 px → 12.601, 1.500),
  average with alignment, super resolution (error 27% lower than enlarging one frame)
* Step 5: pixel math (detecting errors in expressions, operator precedence, positions and statistics agree between
  cut-outs and the whole image), snapshots and image blend (normal 50%, multiply, screen, difference, luminosity,
  positions in the preview, files, the error for a missing snapshot), smart repair (trail 0.9 → error 0.0002, noise
  0.0098 [0.010 around it], repair inside a mask), pixel mapping (hot pixels and defective columns found from a
  Bayer dark and corrected, saving and loading maps, clicked pixels), channel combination (shifted R, G, B aligned
  with stars, matching backgrounds, LRGB, SHO and HOO mixes)
* Masks: ellipse (inside, outside, feathering, rotation), rectangle (invert, strength), linear gradient, brush (paint,
  erase); cut-outs of the zoomed view and the whole image agree exactly; difference from the preview 0.017;
  +1 EV exposure only inside the mask
* Area masks for compositing: lighten on the sky only (star trails 0.90); on the ground the average of 4 files (car
  lights 0.303 = the average, noise 0.020 → 0.0099) / the first file
* Time-lapse: display tone (18% gray → 0.461; highlights keep their hue without saturating; a second pass changes
  nothing), rendering one frame (crop + 192×108; +1 EV gives ×2.00 brightness), RAW development (black and white
  levels and as-shot white balance give gray 0.400; the size of reduced development recorded; redrawing from a
  developed image), reduction (area average) and enlargement (bicubic), 16-bit input and 8-bit BGRA output, star
  trails (growing, not outside the mask, the last 3 frames, fading by half), brightness per tile (0.1 and 0.4
  without bright points), exposure maps per tile (±1 EV at the tile centers, smooth between)
* Crop and rotate: no change at the defaults, area and size, 90° rotation (pixels identical), flips, straightening
  keeps the center
* Export: FITS 8/16/32/-32/-64-bit round trips, TIFF 32-bit float round trip, saving and loading the AstroStudio
  format (damaged files give errors)
* Layers: lighten takes the brighter, darken 50% gives the expected value, blending images of different sizes,
  cut-outs of the zoomed view overlap pixel for pixel, layer images saved in and read back from AstroStudio files,
  layer masks (inside only, combined with opacity, layers of different sizes)
* Review: RAW black level (black stays black after white balance), FITS black and saturation levels and NaN, zoomed
  view = applied result for 9 processes, display while editing a star mask, preview statistics = the whole image,
  chromatic aberration "no correction", the monochrome message, pixel math on RAW, add-compositing of RAW, blue halo
  removal (bluish sky: sky inside the disk 0.2003 → 0.1996, B/G of a blue star 1.380 → 1.380, around a bright blue
  star B/G 1.31 → 1.29, halo 0.038 → 0.001, sideways bleeding 0.126 → 0.010; before: sky 0.20 → 0.15, blue star
  1.38 → 1.00)
* Every image process applied to images containing NaN (edges after alignment) and to very small images does not
  crash (AddressSanitizer also confirms no out-of-range memory access)
* Basic corrections: no change at 6500 K, direction of color temperature (R/B 0.20 at 3200 K, 1.50 at 9000 K) and
  tint, brightness kept, saturation +50 gives ×1.5, vibrance ×1.38 on pale colors / ×1.01 on vivid ones, dehaze
  (contrast 0.17 → 0.51), clarity, exposure +1 EV doubles, contrast, white, black, highlights, shadows, lens
  correction (identity, direction of barrel correction, vignetting, agreement with cut-outs), automatic lateral
  chromatic aberration correction (R−G shift 0.51 → 0.004 px, B−G 0.34 → 0.009 px), purple fringe removal
* Noise reduction (noise 0.010 → 0.003 with stars nearly kept; color noise 0.028 → 0.011 keeping 103% of star color
  and 99% of brightness), color calibration with stars (R/G 1.30 → 1.00, B/G 0.70 → 1.00), background
  neutralization, SCNR, hue adjustment, Lab (identity, neutral colors), matrix
* Moon and planets: SER and AVI write / read round trips (mono 8-bit, Bayer 12-bit with timestamps, RGB), quality
  ranking (correlation > 0.9), stacked image error below half that of the best frame, placement of alignment points,
  frames supplied by the app (C API callback), wavelets (identity at gain 1, sharper), RGB shift correction
* Live stacking: the synthetic sequence above (darks, flats, rotation, satellites, clouds, wind, sky brightness),
  Bayer, the C API and files, reset while processing
* Cameras: the simulator (capture, darks, tracking, master dark), fake SDKs (`Tests/FakeSdk`: Player One, QHY, SVBONY, ToupTek), a fake Alpaca server, a fake ASCOM driver (Windows CI:
  `install_fake_ascom.ps1`; `ASTRO_TEST_ONLY=cameras` runs only the cameras), a fake INDI server (listing, settings, capture,
  receiving FITS)
* Polar alignment: solving near the pole (unknown field of view, mirrored, narrow fields, pole outside the image,
  southern hemisphere, no false solutions), the RA axis, altitude and azimuth error (with and without refraction),
  drift (meridian and east, refraction)
* Frames of 10-bit video (Y'CbCr round trip within 0.002, black 64 / white 940, chroma 512 for gray, 16-bit ARGB),
  the preview JPEG inside a RAW (DNG) and its orientation
* Adjustment anti-flicker: per-photo measurements recorded (names and counts), drawing with smoothed values cuts
  the flicker to 1/3 or less, both given values and records, photos without measurements use nearby photos'
  values and measurements with different counts are excluded, the C API (JSON), which processes measure the whole
  image (decided on a test image), the same measurements on the GPU (reference device)
* Language: English texts of components, parameters and messages, composed messages (`as_set_language`)

Tests with many frames (N darks, flats and lights + dark flats, run in memory / mixed / temporary files and
compared):

```bash
./build/stack_stress 200 2000 1500      # count width height [work folder]
./build/stack_stress 20 8192 5464       # 45 megapixels
./build/stack_stress stack 200 2000 1500  # alignment + stacking (200 rotated and shifted lights)
```

CI (`.github/workflows/ci.yml`) builds and tests on every push: Linux (core tests, translation checks, the Qt app
started in English and Japanese with screenshots), Windows (Visual Studio 2022, core tests, the Qt app started and
packaged as the artifact **AstroStudio-windows-x64**), macOS (core tests and the Xcode build of the app), Android (the
APK as the artifact **AstroStudio-android-arm64**) and iPhone / iPad (the SwiftUI app built for the simulator and the
devices without signing, its screens photographed in the simulator). On Linux the phone layout of the Qt app is
photographed too.

## Porting plan

The user interface is rebuilt for each OS, and all image processing uses the C++ core as it is
(`Sources/AstroCore`, C API in `include/AstroCore.h`). macOS keeps the SwiftUI version; the other systems share one
interface made with **Qt 6** (C++).

| Order | Target | Work | State |
|---|---|---|---|
| 1 | Intel Mac | LibRaw built from source for both CPUs (`tools/build_libraw.sh`), an app for both CPUs (`tools/build_mac_app.sh`), GPU choice on Intel Macs | Done (2026-12-05) |
| 2 | Windows (Visual Studio) | The core built with MSVC (camera networking with Winsock, the ZWO SDK through LoadLibrary, UTF-8 paths → `_wfopen`), LibRaw and zlib from vcpkg, the Qt 6 interface (`apps/qt`) | In progress: up to the Image Processing screen (2026-12-06) |
| 3 | Linux | The same Qt 6 interface as Windows; build and start checked in CI (Ubuntu 24.04, Qt 6.4) | In progress, together with Windows |
| 4 | The other screens on Windows and Linux | Image Adjustment → Moon & Planets → Time-lapse (video export: Media Foundation / ffmpeg) → Live Stack and Polar Alignment (ZWO's Windows SDK, INDI) | All screens (2026-12-12), layers in Image Adjustment and the map of observing sites (2026-12-19) |
| 5 | iPhone, iPad, Android | iPhone and iPad: the SwiftUI app of the Mac; Android: the Qt 6 interface; adapted to small screens and touch (CI builds the iOS app with simulator screens, and the APK), with a chosen set of features (e.g. polar alignment, live stacking, Moon and planets) | In progress: Image Processing, Image Adjustment (2026-12-19) |

### The Windows and Linux interface (Qt 6, `apps/qt`)

* The top-level `CMakeLists.txt` builds `apps/qt` when it finds Qt 6 (6.4 or later). In Visual Studio use the
  presets of `CMakePresets.json`: **windows** (Ninja for "Open Folder", with Visual Studio 2022 or 2026),
  **windows-vs2026** and **windows-vs2022** (a .sln for that version); on Linux **linux**. vcpkg uses the versions of
  the `builtin-baseline` in `vcpkg.json` (vcpkg 2026.10.16; the vcpkg that comes with Visual Studio requires it)
* The presets set `VSLANG=1033` (English output of the compiler). A Visual Studio in Japanese prints the
  `/showIncludes` lines of cl translated; when Ninja cannot read them, a changed header rebuilds none of the sources
  that use it, old objects stay and the program crashes at start (in `as_pipeline_create` …). Configuring without
  the presets with cl printing another language gives a warning. To repair: **delete the CMake cache and configure
  again** with VSLANG=1033 (Visual Studio: Project > Delete Cache and Reconfigure), then build all
* Dependencies: `vcpkg.json` (LibRaw and zlib, linked statically into the exe with the triplet
  `x64-windows-static-md`); Qt from `QTDIR` (or `CMAKE_PREFIX_PATH`). On Windows every build copies the Qt DLLs next
  to the exe with windeployqt (`ASTRO_WINDEPLOYQT`)
* Compilers at a time: one per 2 GB of memory (at most the logical cores). A source with Qt takes 1-1.5 GB in the
  compiler, and ten at once on an 8 GB PC stop MSVC with C1060 "compiler is out of heap space". Change it with
  `ASTRO_COMPILE_JOBS` (a job pool with Ninja, `/MP<n>` in a .sln); configuring prints "Compilers at a time: …"
* Structure:
  * `src/CoreBridge` … wrappers of the C API (the list of processes `Catalog`; images `ImageHandle`: display stretch
    and reduced overview)
  * `src/ProcessingModel` … the state of the processing screen (behaves like `StudioModel` of the macOS app; runs in
    another thread, progress every 50 ms, settings saved in QSettings). `Studio` in QML
  * `src/ImageView` … a zoomable image view (draws the reduced image at once; when zoomed in, renders only the
    visible part with `as_image_render_region` in another thread and draws it on top). `AstroImageView` in QML
  * `src/I18n` … the language (Japanese texts are the keys, as in the macOS app; English in `Localization_en.inc`).
    `I18n.t("…")` in QML, `L("…")` in C++
  * `src/AdjustModel` … Image Adjustment (behaves like `WorkspaceModel` on macOS: the history is a tree in which a
    mask holds its processes; a chosen process becomes the "active process" that is applied, cancelled or readjusted;
    documents and process sets are the same JSON as on macOS). `Adjust` in QML
  * `src/Icon` … line icons (24-unit SVG path strings read by its own parser and drawn with QPainter, in any color,
    without extra Qt modules). The icon of each process is chosen as by `componentIcon` on macOS
  * `src/ParamStore` … settings outside the history (the composite and channel dialogs); `ParamEditor` works with it
  * `src/TimelapseCore` … the time-lapse project (a port of `TimelapseProject.swift` on macOS: the .astrotl JSON,
    interpolation between keyframes, the brightness computations (Holy Grail, Auto Transition, deflicker), the size and
    length of the video). `src/TimelapseModel` holds the screen's state (measuring, previews, the video preview and the
    export run on other threads; the smoothing of adjustments ports `TimelapseAdaptive.swift`). QML: `Timelapse`
  * `src/VideoWriter` … video export: Media Foundation on Windows (`IMFSinkWriter`, H.264, HEVC, HEVC 10 bit as P010),
    ffmpeg for MOV / ProRes and on Linux (raw pixels on its standard input), 16-bit TIFF, PNG and JPEG sequences.
    `src/Exif` … the capture data of photos (exposure, time)
  * `src/Camera` … cameras (the core's ZWO, INDI and simulator: listing, connecting, settings, exposures), used by
    `src/LiveStackModel` (QML: `Live`) and `src/PolarAlignModel` (`Polar`, the picture as `image://polar/…`).
    `src/Sites` … observing sites (`Sites`, kept in the settings)
  * `qml/` … the screens (Fusion style, the macOS colors). `Main` (screen switcher on the left), `ProcessingPage`
    (sequence, settings and preview in three columns), `AdjustPage` (`ToolRail`, `FunctionPanel`, `ImageOverlays`
    (crop frame, mask shapes, brush), `HistoryPanel`), `PlanetaryPage`, `TimelapsePage` (`TLFrameTable`, `TLGraph`, `TLPreview` and a `TL…Panel` per tab), `LivePage` (`LiveSettingsPanel`, `LiveCameraPanel`, `LiveResultsPanel`, `LiveDisplayPanel`), `PolarPage` (`PolarImageArea` and a `Polar…Panel` per method), `ParamEditor` (inputs per parameter type:
    number, choice, check box, path, file list, tone curve), `CurvesEditor`, `LevelsEditor`, `TransferCurve` (the
    editors of the macOS app)
* Texts: `python3 tools/i18n_qt.py check` finds missing English, `table` rebuilds `Localization_en.inc`. Texts shared
  with the macOS app take their English from `app_en.tsv`; texts of the Qt app only go to `tools/i18n/qt_en.tsv`
* Environment variables for checks: `ASTRO_SCREENSHOT=file.png[:milliseconds]` (saves the window at that time and
  quits), `ASTRO_AUTORUN=1` (runs the processing at start), `ASTRO_EVAL="Studio.selected = 9"` (runs JavaScript after
  start). With `QT_QPA_PLATFORM=offscreen` they work without a display; CI takes English and Japanese screenshots
  this way (artifacts screenshots-*, checked by `tools/check_screenshot.py`)
* The map of observing sites (`MapService`, `SiteMap.qml`): GSI Tiles laid out in Web Mercator; a missing tile is
  replaced by an enlarged tile of a smaller scale. The network of QML has the app's User-Agent and a disk cache
  (`AstroNetworkFactory`). Without a network, `ASTRO_MAP_TILES=http://127.0.0.1:8765/{z}/{x}/{y}.png` and
  `ASTRO_MAP_SEARCH=http://127.0.0.1:8765/search` point it at a local server (the search returns GSI's GeoJSON array)
* To run with Qt 6.4 (Ubuntu 24.04), features of Qt 6.5 and later (`loadFromModule` …) are not used

### iPhone and iPad (SwiftUI)

The SwiftUI app of the Mac (`Sources/AstroStudioApp`) is built with the target "AstroStudio iOS" of
`AstroStudio.xcodeproj` (made by `tools/generate_xcodeproj.py`; iOS / iPadOS 16 or later, iPhone and iPad). It has the
files of all the Mac's screens: the Mac's windows are the tabs of `MobileRootView`, the columns of the tool screens are
`ToolColumns` (Mac: HSplitView; iPad: side by side; iPhone: one at a time). Cameras: INDI and the simulator (ZWO's SDK
does not exist for iOS, so that driver finds none). The Info.plist explains the local network (INDI) and adding to
Photos (time-lapse videos).

```bash
tools/build_libraw.sh --ios      # ThirdParty/LibRaw-iOS (devices arm64, simulator arm64 and x86_64)
echo 'ASTRO_IOS_TEAM = ABCDE12345' > Config/AstroStudio.local.xcconfig   # your Team ID (not in Git)
open AstroStudio.xcodeproj       # choose the scheme "AstroStudio iOS" and the device, run
# a build without signing (as in CI)
xcodebuild -project AstroStudio.xcodeproj -scheme "AstroStudio iOS" -sdk iphoneos CODE_SIGNING_ALLOWED=NO build
```

* LibRaw is linked by its full path, `ThirdParty/LibRaw-iOS/$(PLATFORM_NAME)/lib/libraw_r.a` (so the Mac's one in
  `ThirdParty/LibRaw` is never taken). The first build phase, "Check LibRaw (iPhone / iPad)" (`tools/check_ios_libraw.sh`),
  stops with the reason and `tools/build_libraw.sh --ios` when it is missing or built for the Mac. In another working copy,
  build it again after `git pull`
* A device that Xcode does not offer as a run destination (Xcode 27 and an iPad on iOS 16, say): `tools/ios_device_install.sh`
  builds and signs for devices, makes `build/AstroStudio.ipa` and installs it with `ios-deploy` (`brew install ios-deploy`)
  when that is there; otherwise drag the ipa onto the device in the Finder (the device's page, General) or Apple
  Configurator. The device has to be in the team (run once from Xcode, or added on developer.apple.com). Apps built with
  Xcode 27 can close right at launch before iOS 17 (they refer to iOS 17 parts of the Swift runtime, which no project
  setting avoids); the device's crash report (Settings → Privacy & Security → Analytics & Improvements → Analytics Data →
  AstroStudio-…) shows it as "Symbol not found"

* The scheme "AstroStudio" is the Mac only (`SUPPORTED_PLATFORMS = macosx`); iPhone and iPad are always built with
  "AstroStudio iOS". Choosing the team in Xcode's Signing & Capabilities changes `project.pbxproj`, which then collides
  with a regenerated project on `git pull`, so put the Team ID (and the bundle ID) in `Config/AstroStudio.local.xcconfig`
* What differs from the Mac is in `Core/Platform.swift`; the other files call it (on the Mac each is the AppKit call
  it replaced):
  - `FilePanel.open`: NSOpenPanel on the Mac, UIDocumentPickerViewController on iPhone / iPad (no copies). The files
    and folders chosen stay accessed (security-scoped) and are kept as bookmarks, so they can be read again after the
    next start (`SecurityScopes`)
  - `FilePanel.save`: NSSavePanel on the Mac. iPhone / iPad write into the app's Documents and `finish()` offers "Save
    to Files" (the exporting picker). Documents is shown in the Files app (`UIFileSharingEnabled`,
    `LSSupportsOpeningDocumentsInPlace`)
  - `showWindow`: `openWindow` on the Mac; `AppScreens` on iPhone / iPad (the tabs; the adjustment window of a step over
    the whole screen)
  - colors (`Color.astroWindowBackground` …), cursors and modifier keys (`PlatformCursor`, `PlatformModifiers`), styles
    only the Mac has (`checkboxToggleStyle()`, `radioGroupPickerStyle()` …), alerts (`PlatformAlert`), JPEG and BMP
    (`ImageEncoding`)
* The image viewer: `ZoomableImageView.swift` (NSScrollView) on the Mac, `ZoomableImageViewIOS.swift` on iPhone / iPad.
  Both use the same `ViewerContent`, `DetailTile`, `ViewerController` and `CanvasTool`; a UIScrollView zooms and
  moves, the pictures are layers inside it (overview, full-resolution part, mask; the comparison is cut with mask
  layers), the divider and the tools are drawn in image pixels in a UIView on top. A finger on the divider or used by
  the tool does not move the picture
* Layout: iPad as on the Mac (the NavigationSplitView of `ContentView`, the HStack of `WorkspaceView`). In a narrow
  width (iPhone) `CompactProcessingView` (processing flow / settings / preview), and `WorkspaceView` and
  `StepEditorView` arrange the same parts one above the other (across: side by side) (`MobileRootView.swift`)
* Core: Metal uses the GPU of the iPhone / iPad (`MTLCopyAllDevices` is the Mac's only). Memory is measured from what
  the app may still use (`os_proc_available_memory`); the automatic memory limit is half of what the app may use
  (`SystemInfo.cpp`)
* CI (job `ios`): builds LibRaw, builds for the simulator and the devices (not signed) and photographs the screens on an
  iPhone and an iPad simulator (`tools/ios_screenshots.py`, artifact screenshots-ios). The screens are opened with
  launch arguments of the app: `-AstroDemoOpen file` (opens it in Image Adjustment), `-AstroDemoScreen workspace`,
  `-AstroDemoPart 0…2` (the part of Image Processing on an iPhone), `-AstroDemoPanel effects`, `-AstroDemoEditor 1`
  (`DemoLaunch`)

### Android (Qt 6)

The same `apps/qt` as on Windows and Linux, configured with `qt-cmake` of Qt for Android (6.8). The screens
are the same (cameras: INDI and the simulator; the USB SDKs of the camera makers are not used).

```bash
# Android (Qt 6.8 android_arm64_v8a and the desktop Qt, Android SDK, NDK 26, JDK 17)
$QT_ANDROID/bin/qt-cmake -S . -B build/android -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DANDROID_SDK_ROOT=$ANDROID_SDK_ROOT -DANDROID_NDK_ROOT=$ANDROID_NDK_ROOT -DQT_HOST_PATH=$QT_DESKTOP
cmake --build build/android --target apk      # build/android/apps/qt/android-build/…/*.apk (not signed)
```

* CI (job `android`) builds the same way. The APK is signed with a test key (made by the job each time) and uploaded
  as the artifact **AstroStudio-android-arm64**
* On phones `ASTRO_MOBILE`: LibRaw from source (`ASTRO_LIBRAW_FROM_SOURCE`, FetchContent of `ASTRO_LIBRAW_VERSION`), no
  core tests, no GPU (computed on the CPU; `GpuStub`)
* Files (`src/FileAccess`, `Files` in QML): the core reads and writes by path, so
  - the picker of Android gives `content://` documents. `FileAccess::readable` copies one into the app's cache
    (`imported/<hash of URL, size, time>/<display name>`, the same document is reused); `importImages` does this in a
    thread with progress (`Files.busyText`). Folders (tree URIs) are listed with Qt's `QDir`. At the start, imports that
    no saved setting (`QSettings`) mentions are deleted (`cleanImports`)
  - saving writes to the path of `FileAccess::output` and `finish` copies it into the document chosen (and cuts the
    length when writing over)
  - the pickers get no `nameFilters` on phones (pickers that do not know FITS or RAW would not let them be chosen); the
    extensions are checked when the files are read
  - the outputs of Image Processing go to `Processing` in the app's folder (`Android/data/<package>/files/Documents`)
  - the photos of a time-lapse folder are all copied to `timelapse/` before they are read; the watched folder of Live
    Stack is copied one file at a time to `live/` and deleted once stacked (both are emptied at the start, `cleanArea`)
* Video export: `MediaCodecWriter` in `VideoWriter` (AMediaCodec and AMediaMuxer of the NDK, NV12, BT.709).
  `KeepAwake` keeps the screen on during long work
* Look: the controls are `apps/qt/style/AstroStyle` (a Qt Quick Controls style, Fusion for the controls it lacks), colors
  and sizes in `src/Theme`. `AdaptivePanes` switches between left, center and right on computers and the picture with
  the settings below it (across: beside it) on phones
* Layout: `compact` in `Main.qml` (phones, tablets upright) replaces the menu bar with a tool bar and a "…" menu (the
  same `Action`s); the screens are tabs at the bottom (across: at the top). `ProcessingPage` has tabs (a `Loader` of
  each arrangement), `AdjustPage` changes the rows and columns of its `GridLayout` to arrange the same parts.
  `ImageView` handles touch itself (one finger: move, tap, double tap; two: zoom and move)
* Checks on a computer: `ASTRO_FILES_TEST=android` behaves like an Android phone. URLs `astrotest:///path` stand for
  documents of other apps (they go through the copies of importing and saving), `ASTRO_FILES_DOCS=folder` is the
  app's folder (`ASTRO_FILES_TEST=ios` checks a picker without a save dialog). `ASTRO_EVAL="width = 412; height = 860"`
  gives the size of a phone (CI takes linux-phone-*.png)

### GPU

The GPU processing (`Sources/AstroCore/gpu`) runs the same text of computations (`GpuKernels.inc`) through Metal on
macOS (`GpuMetal.mm`) and through OpenCL on Windows and Linux (`GpuOpenCL.cpp`: NVIDIA, AMD and Intel GPUs). The text
stays within C (pointers instead of references, casts of the form `(int)x`) so that all three (Metal, OpenCL C and C++
on the CPU) use it as it is. OpenCL is the library that comes with the graphics driver (`OpenCL.dll`,
`libOpenCL.so.1`), loaded at run time, so nothing is added to the build or the package. With OpenCL's separate GPU
memory, a buffer copied to the CPU by `data()` goes back to the GPU before a kernel uses it again. The app first checks
the real GPU (`selfTest`) and uses it only when it passes. Tests: `ASTRO_TEST_GPU=1` requires the check to pass, and
`ASTRO_OPENCL_CPU=1` runs the whole OpenCL program on a CPU implementation of OpenCL (pocl) without a GPU (Linux CI).
Environment: `ASTRO_OPENCL=off` (not used), `ASTRO_OPENCL_DEVICE=part of the name` (choose the GPU),
`ASTRO_OPENCL_MEMORY=MB` (behave like a GPU with only that much memory: tests of a small GPU, with `ASTRO_OPENCL_CPU=1`).

**Tests of a computer with little memory**: time-lapse frames go through `tl::FrameMemory` (`as_tl_render`): a frame starts when
the free memory can take it, and a frame that runs out of memory (`std::bad_alloc`, LibRaw's `LIBRAW_UNSUFFICIENT_MEMORY`) is done
again alone once the others have finished (from then on one frame fewer at a time). Two ways to check it:

* Exceptions do not end the program: one thrown in a thread of `parallelFor` is thrown again on the calling thread (left in
  the thread it would call `std::terminate`). No exception leaves a function of the C API: it returns its failure value
  (`nullptr`, 0, -1, `AS_RUN_ERROR`; functions with an error text say "Not enough memory" and the like). The core tests
  "parallel loop" and "out of memory in the C API" check it. `as_last_out_of_memory()` tells whether a process failed
  for lack of memory (Image Adjustment then lets its kept intermediate images go and tries once more). The frames a
  processing run keeps in memory are let go with `as_pipeline_frames_memory_kb` / `as_pipeline_release_frames` (Qt:
  when another screen is shown and less than half the physical memory is free)
* `ASTRO_FAIL_ALLOC=n` (or `as_test_fail_allocations(n)`): every n-th picture of 1 MB or more fails to be allocated (not in a
  frame done again alone). The core test "time-lapse frames out of memory" renders 12 frames on 4 threads with it and checks
  they are all the same. The apps take it too (Qt: exporting with `ASTRO_FAIL_ALLOC=25`, the report shows "Done again (out of memory)")
* Linux `prlimit --as=bytes`: limits the address space of the process so that allocations themselves fail as on Windows (Linux
  normally lets them through and kills the process when memory runs out). `memoryForWork` takes the limit into account. Example:
  a 12 MP Bayer FITS to 4K on 4 threads (`as_tl_render`, an estimate of 1 MB passed to make it really run out): at 2.0 GB, 3 frames
  ran out, were done again, and all 8 came out the same

On Intel Macs, a GPU that shares memory with the CPU (integrated GPU) is preferred when there is one (the buffers
are in shared memory, so with a discrete GPU [AMD] every access crosses the bus). Macs with only discrete GPUs (Mac
Pro …) use them.

## Documentation

The documents are written in Japanese (`README.md`, `docs/*.md`) and translated into English (`README.en.md`,
`docs/en/*.md`). When a document changes, change both.

## Open issues

* Moon and planets: tuning with real planetary videos (SER, AVI) (size of alignment points, default quality
  settings), automatic cropping (planets), ProRes / HEVC video export (e.g. a video of rotating Jupiter)
* Moon and planets: tune the edge strength after stacking and similar, with RegiStax and PIPP as references
* Live stacking and polar alignment: checks and tuning with real cameras (ZWO, INDI) under the real sky, direct
  connection of digital cameras (ImageCaptureCore)

### Signed distribution (Apple Developer Program)

* **Mac (Developer ID, notarized)**: with these five Actions secrets the Mac app of a release is signed and notarized
  (without them it is not signed): `MAC_CERT_P12_BASE64` (the "Developer ID Application" certificate with its key as .p12,
  base64), `MAC_CERT_PASSWORD`, and an App Store Connect API team key: `NOTARY_KEY_P8_BASE64`, `NOTARY_KEY_ID`, `NOTARY_ISSUER`.
  On your own Mac: see the top of `tools/build_mac_app.sh`
* **iPhone / iPad (TestFlight)**: put `ASTRO_IOS_TEAM` and your own `ASTRO_IOS_BUNDLE_ID` into
  `Config/AstroStudio.local.xcconfig`, make the app with that Bundle ID in App Store Connect, then Product → Archive →
  Distribute App → TestFlight in Xcode. The declared API uses are in `Resources/PrivacyInfo.xcprivacy`
