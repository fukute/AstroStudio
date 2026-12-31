# Changelog

**English** | [日本語](../CHANGELOG.md)

## 2027-01-01 (0.5.7)

* **Lattice in time-lapses** (all versions): when the video is only a little smaller than the photo (or the photo with 2x2 pixels in one), the noise of a
  dark sky showed a lattice every 9 to 13 pixels. The downscale kept more of the noise at some places of the pixels than at others; now it is even (test
  picture: unevenness of the noise 44% → 6%)
* **Colour noise** (RAW in the time-lapse, all versions): the development averages the colour with the pixels around it and keeps the detail of the
  brightness (test picture: less than half). Bright stars and lights keep their own colour
* **Speed of the export**: star enhance takes about 40% less time (with many stars, looking for stars found twice took long). The wide blurs of dehaze, tone
  and clarity are made on a smaller picture. The memory estimated for a photo is closer to what it takes, so that computers with little memory wait less.
  The log on Windows and Linux also has the memory of the app at the start of an export

## 2026-12-31 (0.5.6)

* **Crop / rotate** in the Image Adjustment on Android, Windows and Linux works as on iPhone and Mac: corners and sides resize, the curved arrows at
  the corners turn. On phones a scale below the picture turns it finely, and two fingers always zoom the picture. The picture and the frame no longer
  change their size by themselves
* Crop in the Image Adjustment (all versions): an undeveloped RAW could not be cropped, and iPhone kept waiting for the preview. カラー現像 (develop) is
  now added first. On iPhone and Mac the result follows the frame while it is dragged; when there is none, the reason is shown
* Time-lapse on iPhone: the before / both / after icons are buttons with a larger area (touched while a preview was finishing they sometimes did
  nothing)
* More export formats on Android, Windows and Linux: PNG 16 bit, TIFF 8 bit, FITS 8 / 16 / 32 bit integer and 64 bit, the JPEG quality, a smaller size.
  Time-lapse on Android: MOV (HEVC), and HEVC 10 bit on phones that can make it
* Star enhance is about 20% faster on the CPU (same result)

## 2026-12-31 (0.5.5)

* **Tone curve** (time-lapse, all versions): the histogram behind the curve is now that of the picture **before** the curve, not after it. It stays while
  the curve is moved, so the curve can be matched to it
* The photo list of the time-lapse (all versions): the **filter mark** in its title shows the keyframes only. On Windows, Linux and Android the amount
  shown can be chosen too (file names only, two lines, all columns)
* **Star enhance**: the glow of towns or twilight above a ridge is no longer strengthened with the stars (test picture: +2.1% → +0.02% on average; the
  stars are enhanced as before)
* Time-lapse on Android: the controls are one row of icons and the picture is larger; drag the line below the picture to change its size (kept for the
  next time). While the ground mask or the crop is edited the picture has the whole screen. A button at the right shows and hides the histogram. The
  whole tone curve fits on one screen
* Windows, Linux, Android: photos and unfinished results of the project before no longer mix with a time-lapse project being opened. Closing the app
  while a preview was worked on ended it with an error; fixed. Unexpected exceptions are written to `logs/errors.log` and the app goes on

## 2026-12-31 (0.5.4)

* More cameras for Live Stack and Polar Alignment: **QHY (the PoleMaster polar scope too)**, **SVBONY**, **ToupTek and its brands** (Altair, OGMA,
  RisingCam, Omegon …), each through its maker's SDK library when that is there
* **ASCOM** (Windows): the installed ASCOM camera drivers appear in the list, and the driver's settings window can be opened. The driver must
  work in 64-bit programs
* **ASCOM Alpaca** (network) on every platform: with ASCOM Remote running on a Windows PC, its cameras can be used from a Mac, iPhone, Android …
* Mac: `tools/install_camera_sdks.sh` installs the SDKs of ZWO, Player One, QHY and SVBONY together. Player One cameras work on the Mac too
* Android: the app had Qt's standard icon instead of its own. The app's id is right now too, so remove the earlier version before installing
* The new cameras were tested with stand-in SDKs, servers and drivers, not yet with real cameras

## 2026-12-31 (0.5.3)

* Time-lapse: with light trails, the lights and the noise of the frames before piled up on the ground as well, so the **ground mask** seemed to
  work on the first frame only. The masked ground gets no trails now
* Android: choosing a folder for a time-lapse could end the app. The folder is read without holding up the screen, and opening a large photo takes
  about 40 % less memory (50 MP: 1.3 GB -> 0.8 GB). After an interruption the same folder goes on with the photos already copied
* iPhone: Moon & Planets, Live Stack and Polar Alignment show a **small picture above the settings** (as in Time-lapse: the line below it changes its
  size, the button at the right hides it). The buttons over the picture no longer reach beyond the screen (Moon & Planets: "Compare", "Finished")

## 2026-12-31 (0.5.2)

* New on every platform, in Image Adjustment and the sequence: **noise reduction** (luminance, detail, color) and **self flat** (corrects
  vignetting and unevenness with a flat made from the image itself)
* Runs on **macOS 12** (building it needs Xcode 15 or later)
* Multi-file composites: "Add folder…" adds all images of a folder
* Android, from reports of its use:
  * Files of Google Drive and other clouds can be opened and added to composites. When one cannot be opened, the reason is shown
  * Crop: the frame no longer leaves the picture, the rotation handle is always in sight, and there is a slider for the angle
  * The preview is larger, and the line between it and the controls can be dragged
  * The small window of the result comes back with a button after it was closed
  * Points of curves and levels at the edge are easier to hold

## 2026-12-31 (0.5.1)

* Android, from reports of its use with fingers:
  * **Scrolling no longer changes adjustments**: sliders and levels follow only a sideways move, curves only a point that is held
  * **Smart repair** can be painted (it only moved the image; Windows and Linux too). Two fingers zoom and move
  * Image Adjustment: buttons on the image hide the small result of the crop and the mask. The histogram folds, the history list is larger
  * Image Processing: the preview is larger, its controls and the log are smaller, and there is a zoom slider (Windows and Linux too)
  * Importing files (from a cloud …) shows the name, the progress and "Cancel". Moon & Planets says in a window why a file cannot be opened
* **Multi-file composites**: photos of different sizes and orientations are fitted to the first one. A failure is shown in a window

## 2026-12-30

* New: **all screens on Android** (Moon & Planets, Time-lapse, Live Stack, Polar Alignment). The picture is above the
  settings and its size changes by dragging the line between them. Folders and files of other apps can be opened. The
  time-lapse makes MP4 (H.264, HEVC) with the encoder of the device (not tried on a device yet). USB cameras cannot be
  used (INDI, a watched folder, the simulator)
* Windows, Linux and Android have a **new look**: buttons, sliders, tabs, menus and dialogs are closer to the Mac and
  iPhone, and the screens are chosen with icons
* New: **Player One cameras** (Windows and Linux, through Player One's SDK; not tried with a camera yet)

## 2026-12-28

* Time-lapse export on the CPU: the development (demosaic) and the downscale are done together in bands of rows instead of the whole photo
  at a time. The result is the same and much less memory is needed (36 MP: about 1.0 GB → about 0.4 GB). On an iPhone with little
  memory the rest was worked on in the storage, 40 s a photo
* A number field of the settings that scrolls out of sight no longer writes a value nobody changed (in a time-lapse this could make a
  keyframe of a photo that was none)

## 2026-12-27

* The warning during a time-lapse export names the photo and the stage that held it up (such as 20 s to read the file); it used to name
  whatever photo was in work at that moment. It no longer appears when every photo simply takes long. On iPhone "Why?" shows all of it.
  The report of an export has the photos that took 5 s or longer to read, and the temperature of the device

* Time-lapse on iPhone: a small preview above the settings (the result is in sight while adjusting). Drag the line under it up or down
  to change its size; the button at the right hides it. With the phone on its side it is at the left of the settings. The previous and
  the next keyframe can be chosen there too
* iPhone / iPad: scrolling the settings no longer changes the values of the sliders and of the tone curve that the finger touches. A
  slider follows only a finger moving sideways, by as much as it moves (no jump to where it is touched). A curve moves only when one of
  its points is held; a tap on an empty place adds a point
* iPhone / iPad: coming back to the settings from another part of the screen, they are where they were scrolled to, with the same
  processes folded (time-lapse, Moon / planets, live stacking, polar alignment)
* Time-lapse on iPhone: the switch before / both / after has icons (○ before, ◑ side by side, ● after). The controls of the video preview
  are in two rows, with the slider of the position over the whole width

* Image Adjustment on iPhone: the histogram moved from above the history to right below the picture. Small icons or a
  flick switch between the image's information and the histogram (and the one inside the mask); the chevron hides them

* Crop / rotate and masks (iPhone, iPad): larger handles that are caught when touched nearby, without jumping under the
  finger; while cropping there is a margin around the picture, so the corners at the screen's edge can be caught
* The tilt is written over the picture (crop / rotate; ellipse, rectangle and linear masks). "Keep level" for masks, and
  a tilt slider for the linear one
* iPhone, iPad: a file in iCloud is downloaded before Image Adjustment and others read it; an original RAW that is only
  in iCloud Photos is fetched. A ProRAW compressed with JPEG XL says why it cannot be read

* Crop / rotate: dragging a corner or a side past the edge of the picture made the whole frame suddenly smaller; it now
  stops at the edge. Curved arrows outside the four corners turn the frame (on iPhone and iPad only they do)
* Photos on iPhone and iPad: the download of an original in iCloud Photos shows its progress and can be cancelled, and a
  picture that cannot be read says why

* Crop / rotate (iPhone, iPad): the picture stays large; a rotate arrow without room outside its corner is drawn inside.
  On iPhone a scale below the picture turns it in steps of 0.1°
* RAW on iPhone and iPad: the app asks to read Photos and takes the original from iCloud Photos; a RAW that LibRaw cannot
  read is opened with the development of iOS
* Programs for Windows, macOS, Linux, Android and iPhone / iPad on GitHub Releases

* Time-lapse on iPhone and iPad: the keyframe wizard, copying adjustments and the range of the trails fit the screen

## 2026-12-26

* GPU (Metal): the first iPad Pro (A9X) and others crashed in the GPU check at launch ("Dispatch Threads with
  Non-Uniform Threadgroup Size is only supported on MTLGPUFamilyApple4 and later"). The GPU work is now sent in whole
  threadgroups (the threads past the size do nothing, as in OpenCL), which every Mac, iPhone and iPad can do. Beyond
  the GPU's largest buffer (much smaller on older iPhones and iPads) the work is done on the CPU
* Smoother screens (old iPads): the polar alignment's clock ticked every second from launch and each tick worked out
  the whole app's views again. The clock now runs only while its screen is shown, and the app's root (all the Mac's
  windows, all the iPhone / iPad tabs) is no longer worked out again for each change of the data (each screen
  updates from what it shows). On iPhones and iPads with a GPU before the A11, and with Reduce Transparency, the small
  panels over the picture get a plain see-through background instead of the blurred one
* iPad: the widths of the columns (Image Processing, Time-lapse and the others) change by dragging the grip between
  them (on letting go; kept for the next start; a double tap: the default). A narrow list of the time-lapse's photos
  shows the two-line rows of the iPhone
* Dotted lines between the groups of settings, the results and the steps of Moon & Planets, Live Stacking and Polar
  Alignment (where one ended and the next began was hard to see)
* App icon: a spiral galaxy inside a lens ring, a bright star on the ring. In the Mac, iPhone and iPad apps (Xcode's
  asset catalog), Windows (AstroStudio.exe and its windows), Linux (the windows) and Android (an adaptive icon, with
  Qt 6.9 and later). `tools/icon/make_icons.py` draws it again

## 2026-12-25

* RAW display: a camera RAW (a single one) shown with "Auto" got the astronomical stretch (the background lifted), and
  looked veiled in white compared with the camera's or Preview's development. With "Auto" a RAW now looks close to the
  camera's rendering (the black level black, the saturation white, the as-shot white balance and colour matrix, a
  camera-like tone curve, sRGB). The before and after of the adjustment windows and TIFF / JPEG exports with "Auto" look
  the same. Stacked images and linear FITS are stretched as before. Choose "Stretch (keep colours)" for the astronomical
  stretch (the values are not changed: only the look of the display and of the export)
* iPhone / iPad build: LibRaw is linked from `ThirdParty/LibRaw-iOS` by its full path (the Mac's
  `ThirdParty/LibRaw/lib/libraw_r.a` could be linked, giving "Building for 'iOS', but linking in object file … built for
  'macOS'"). The build checks LibRaw first and stops with how to fix it when it is missing, built for the Mac, or when the
  target's settings (search paths set in Xcode, say) bring in the Mac's LibRaw
* `Package.swift` is for the Mac: building it in Xcode (the folder or Package.swift opened) for iPhone / iPad tried to
  link the Mac's LibRaw and failed; for iOS it now stops at once, saying to build the scheme "AstroStudio iOS" of
  AstroStudio.xcodeproj. CI also builds with Xcode 16.2 (macOS Sonoma, the last Xcode of Intel Macs)
* `tools/ios_device_install.sh`: for a device that Xcode does not offer as a run destination (Xcode 27 and an iPad on
  iOS 16, say), builds and signs in the terminal, makes an ipa and installs it with `ios-deploy`

## 2026-12-24

* Tone curve: adding a point on an iPhone could replace the top-right end point with it, so only one point could be
  used (when the finger moved faster than the screen updated). While a point is moved, the points from the start of the
  drag are used now. A finger also reaches a point from further away. The triangles of Levels use the values of the drag
* iPhone: the result of Crop & Rotate is no longer drawn over the picture (it hid the frame); it is shown under
  "Preview of the result" in the settings. iPad and the Mac choose it with "Show the result at the bottom right" as before
* Memory on iPhone and iPad (36 MP RAWs ran out of memory on a 4 GB iPhone):
  * the per-frame steps size the frames read ahead, the frames waiting to be written and the frames kept in memory by
    what the app has left of its share (36 MP colour frames go to the work folder)
  * temporary files standing in for memory were never used on an iPhone (the address space was overestimated); the
    space is now tried for real. When they cannot be used, the out-of-memory message says why (storage, address space)
  * the time-lapse screen turned the GPU on even on iPhones that do not use it (its buffers took memory)
  * when the temporary work files would not fit in the storage, the run says so at its start
  * the start line of the operation log gives the model, the address space and the free storage

## 2026-12-20

* iPhone and iPad: Time-lapse, Moon & Planets, Live Stack and Polar Alignment (the screens of the Mac; tabs at the
  bottom, under "More" on an iPhone). An iPad held across has the columns of the Mac, upright the left column stays and
  the others are switched; an iPhone shows one column at a time (the buttons at the top or a sideways flick). On an
  iPhone the photos of a time-lapse are listed in two lines each
  * Cameras through an INDI server (a Raspberry Pi …) over Wi-Fi (USB cameras cannot be used on an iPhone or iPad), or
    the simulator. Frames go to Captures in the app's folder unless a folder is chosen
  * Time-lapse opens a folder in the Files app (a card reader too) or photos chosen in Photos; Moon & Planets also opens
    videos from Photos. A time-lapse video can be saved to Photos from the share sheet after the export (no ProRes)
  * The screen stays on during a capture, a live stack, polar alignment and an export. How many photos of a time-lapse
    are worked on at once follows the memory the app has left
* Fixed: saving FITS and TIFF made a copy of the whole picture to write (FITS made it again at double size at the end),
  so "Save Image" of a stack ran out of memory on an iPhone XS. They are written a part at a time (the same content)
* iPhone and iPad: a file of iCloud Drive not yet on the device failed with "Input/output error"; such files are
  downloaded before a run ("Downloading from iCloud…")
* JPEG and PNG can be read (not developed: the values of the file as they are; a JPEG turned upright by EXIF, with the
  camera, exposure, ISO and date; a 16-bit PNG as 16 bit; stb_image added in `ThirdParty/stb`). JPEG and PNG from Photos
  are used as they are, not turned into TIFF
* iPhone: the three parts of Processing (flow, settings, preview) also change with a sideways flick (not while a finger
  moves the compare divider or a brush on the picture)
* iPhone and iPad: "Open from Photos…" in the Open menu of Image Adjustment
* Fixed (iPhone): in Image Adjustment a setting with its name, value and slider side by side was wider than the screen and
  pushed the whole screen sideways. The slider is now below the name and value, and the parts of the screen never get
  wider than it. The graphs of Tone Curve and Levels are smaller (a finger on a graph moves its points; scroll beside it)
* Fixed: on iPhone and iPad the settings of many functions of Image Adjustment (white balance and others) were not shown
  (the Mac's settings form got no height there). The same rows in a box for iPhone, with names beside the menus
* iPhone and iPad (narrow): while a function is open in Image Adjustment, "Settings | History" at the top switches to the
  history to see and select applied processes. The histogram can be put away by its heading (on the Mac too)
* iPhone and iPad: "Add…" and "Open" can choose from Photos too (a RAW as its original file; HEIC, JPEG and others as TIFF,
  copied into the app's folder, Photos)
* iPhone and iPad: when the app's memory share runs short, large working blocks go to files in the app's temporary folder
  (disk as memory: slower, the work goes on). The operation log shows the temporary files and the address space
* Improved: RCD colour development (in bands of rows) and the alignment of Bayer frames stacked as Bayer (developed,
  then moved; in tiles of 1,024 pixels) work on parts of the image. The result is the same (tested: not one pixel
  differs), and a 36 MP frame needs about 0.26 GB more (0.14 GB of it the result) instead of about 1.6 GB. Stacking
  Nikon D810A RAW files on an iPhone ran out of memory
* iPhone and iPad: on devices where the app may use less than 3 GB (a 4 GB iPhone, for one) the CPU does the work,
  not the GPU (its working memory counts in the same limit). GPU buffers kept for reuse: 64 MB at most. The
  operation log shows the GPU's memory too
* Fixed: on iPhone and iPad the system could stop the app beyond its memory limit (about 2 GB on a 4 GB iPhone).
  Memory is now reckoned from what the app may use, not what the device has free (frames kept in memory, frames read
  at the same time, a set memory limit). The cache of intermediate results in Image Adjustment (1.6 GB on the Mac) is a
  quarter of the app's share, only the latest result when little is left. GPU buffers kept for reuse: 256 MB at most,
  and the CPU does the work when the memory is short
* On iPhone and iPad a large block (a picture) that would go beyond what is left is refused at once, so the app says
  "out of memory" instead of being stopped by the system. When reading frames runs out of memory, the rest are read
  one at a time and the work goes on (on the Mac, Windows and Linux too). On the system's memory warning, what can be
  made again (intermediate adjustment results, thumbnails) is let go. Every line of the operation log shows the
  memory used and what is left
* Fixed: in Xcode 27 the Mac's scheme "AstroStudio" also offered iPhone, and building it for an iPhone failed with
  "No such module 'AppKit'". "AstroStudio" is the Mac only now (iPhone and iPad: "AstroStudio iOS")
* The Team ID for signing on iPhone and iPad can go in `Config/AstroStudio.local.xcconfig` (not in Git), because
  choosing the team in Xcode changes the project file, which collides on `git pull`

## 2026-12-19

* Changed: **iPhone and iPad use the SwiftUI app of the Mac** (the Qt version for iPhone / iPad is dropped; Android
  stays Qt). The same sources as the Mac, with its screens and controls (Image Processing and Image Adjustment for
  now). Xcode scheme "AstroStudio iOS" (after building LibRaw with `tools/build_libraw.sh --ios`)
  - iPad has the layout of the Mac; iPhone arranges the same parts for its screen (Image Processing: Processing flow,
    Settings, Preview; Image Adjustment: the image above, the rail and the panel below, side by side when held across).
    The two windows of the Mac are tabs at the bottom, the adjustment window of a step opens over the whole screen
  - The image viewer for touch (two fingers zoom, one moves, a double tap for 100% / whole image, a tap shows the
    pixel values; the divider of the comparison, the brush and shapes of masks and the crop frame with a finger)
  - Files are chosen in the Files app (read where they are, also after the next start); saving writes into the app's
    folder, then "Save to Files". The outputs of Image Processing are in the app's folder (Files app: AstroStudio →
    Processing)
  - The GPU (Metal) is used on iPhone / iPad too; memory is measured from what the app may use
  - The Mac app does not change (what differs from the Mac — choosing and saving files, colors, cursors … — is in one
    place)
  - CI builds the iPhone / iPad app and photographs its screens in the simulator (screenshots-ios)

* New: **Android** can use Image Processing and Image Adjustment (the same Qt interface as Windows and Linux; the
  screens with cameras follow). CI makes the APK (artifact **AstroStudio-android-arm64**, signed for testing)
  - On phones (and tablets upright) Image Processing has the tabs Steps, Settings and Preview (choosing a step opens its
    settings, a run shows the preview and the log), and Image Adjustment has the image above and the rail with the
    panel (or, when nothing is chosen, the history and the histogram) below. Held across, the rail, the panel and the
    image are side by side. The screens are tabs at the bottom (across: at the top), the menus are behind "…" at the top right
  - Touch: one finger moves, two fingers zoom, a double tap switches between 100% and the whole image, a tap shows the
    values of that pixel (also on touch screens of Windows and Linux)
  - Files: chosen with the system's picker (the device, SD cards, Google Drive …, also folders; several files at once).
    Documents of other apps are first copied into the app (with progress; copies no longer used go at the next start).
    Exports and saves use the system's dialog to choose the place. The outputs of Image Processing are in the app's
    folder (on a computer connected with USB, Android/data/io.github.fukute.astrostudio/files/Documents)
  - The back button of Android goes back: the tabs of Image Processing, the panel of Image Adjustment, the first screen
* Improved: the buttons above the image of Image Adjustment and the row of view settings scroll sideways in a narrow
  window (the parts that did not fit can be used)

* New: **layers** in Image Adjustment on Windows and Linux (as on the Mac). A copy of the current image or an image
  file (FITS, TIFF, camera RAW, DNG; a RAW gets its Debayer first) is blended onto the image below with a blend mode
  (lighten, darken, screen …) and an opacity. Processes chosen on the left then apply to the layer's image only, and
  the preview shows the result with the layer blended.
  - A layer mask (ellipse, radial gradient, rectangle, linear gradient, brush, star mask, brightness range) limits
    where the layer is blended. Star and brightness masks are made from the layer's own image. On / off, another kind
    and removing it from the history rows and menus
  - History: a layer is shown / hidden with the eye, its mask is the row below it, and processes can be dragged into
    a layer. The layer list (Layers on the rail) chooses the layer for new processes, its mask and its settings
  - AstroStudio files are the same as on the Mac and keep the images of file layers inside them (the same result
    when the files move). Sets of the library can hold layers; "add the enabled processes to the end of the
    sequence" turns a layer into snapshots and Image Blend (except layers of RAW files)
* New: a **map** and a **place search** when editing observing sites on Windows and Linux (used as on the Mac).
  A click on the map moves the site there; drag to pan, wheel or buttons to zoom. The map is GSI Tiles (standard,
  pale, photo; with the credit) and the search is GSI's place name and address search (Japan). Coordinates
  ("35.36, 138.73") move the site there
* Improved: while Image Adjustment computes the full-size image, the process being computed and the seconds so far
  are shown ("Computing at full size: Star enhance (12 s)"): a long process can be told from a hang
* Fix (building on Windows): with a Japanese Visual Studio and "Open Folder" (Ninja), an update that changed a header
  did not rebuild the sources using it, and the app could crash at start (an access violation in
  `as_pipeline_create`). The presets now make the compiler print English (`VSLANG=1033`). Delete the CMake cache and
  configure again once, then build all
* Improved: Image Adjustment after Image Processing could run out of memory (star enhance and the like on an 8 GB
  computer).
  - A processing run keeps its processed frames in memory to show them (up to about half the memory). On Windows and
    Linux they are let go when another screen is shown and free memory is short (the result stays; run again to see a
    processed light; the log says so)
  - Image Adjustment keeps intermediate images up to a third of the free memory, and when memory still runs out it lets
    them go and tries once more. If that is not enough the process says "Not enough memory" (no crash)
* Fix: the app could **crash** ("Fatal program exit requested"), for example when memory ran out. An error in a thread
  of the parallel processing (out of memory, a GPU error …) did not leave that thread and ended the program. Such
  errors now go back to the caller, and only that process fails (with a message). No function of the core (C API)
  lets an error out either; the threads of the time-lapse export likewise. The map of observing sites loads nothing
  until it is opened
* Fix: on Windows / Linux the result of Moon & Planets opened in Image Adjustment ("Open in Image Adjustment")
  was shown **saturated white** (the "Auto" display stretched it like a deep sky image). As on the Mac, a stacked
  planet is now shown with its values. The original image in the history is named after the video and the number
  of stacked frames ("jupiter (result of 1147 stacked frames)")
* Fix: AstroStudio files and library sets saved on Windows / Linux could not be read on the Mac (the name of the
  process was stored as `componentId`; now `component` as on the Mac; older files are still read)

## 2026-12-18

* Improved: the video encoder (ffmpeg) on Windows and Linux uses less memory. With ffmpeg's defaults (threads from the cores,
  40 frames looked ahead), 4K H.264 (x264) took 2.3 GB on 8 threads (HEVC, x265: 1.4 GB). Four threads and 10 frames looked
  ahead: 1.0 GB (HEVC 1.2 GB), as fast (the processing of the photos sets the pace). More photos can be processed at a time
  (on Windows with 8 GB, "Waiting for free memory" was 3.8 s per photo)
* Improved: the export report gives the free memory (at the start and at its lowest, the video encoder and other programs
  included) and the most memory this app used

* Fixed: when the GPU was short of memory at the start of an export, after three tries **photos of that size stayed on the CPU**
  for good (Windows, 1 GB GeForce GT 650M: all 291 on the CPU, 1175 s). The screen and other apps may just be using the GPU's
  memory: the GPU is never given up; each time it is short, 2, 4, 8, 16, 32 photos are done on the CPU before it is tried again,
  and a photo that fits ends it (test: a GPU with its memory taken until photo 12 is used again from photo 17). When the GPU was
  short of memory, the report says that closing other apps that use the GPU may let it do the work

* Fixed: **time-lapses go on when the memory runs out** (Windows: "bad allocation").
  - A photo starts when the memory free now (Windows: free RAM and commit, Linux: MemAvailable, Mac: free, inactive and
    purgeable pages) can take its estimate, half of the estimates of the photos in work and a reserve (1/16 of the memory,
    at least 512 MB). One photo always runs (exports, video previews, brightness measurements; Mac, Windows and Linux)
  - A photo that still runs out of memory is done again alone once the others have finished, and from then on one photo
    fewer runs at a time (until the app is started again): slower, but the export goes on. The same for LibRaw running out
    of memory while unpacking a RAW
  - The report shows "Waiting for free memory", "Done again (out of memory)" and how many photos were done again
  - Tests: `ASTRO_FAIL_ALLOC` makes allocations fail and Linux `prlimit` limits the address space, to reproduce a computer with
    little memory (12 MP to 4K on 4 threads, limited to 2.0 GB: 3 photos ran out, were done again, all the same)

* Improved: in a time-lapse, a photo moved to the CPU (star enhance done on the CPU because the GPU was busy …) does
  the rest of its adjustments on the CPU while other photos wait for the GPU. Before, it went back to the GPU for the
  next adjustment (a dehaze …): waiting for the GPU, sent again and received again (1 GB GeForce GT 650M, three
  photos at a time: about 0.6 s of waiting and transfers for 0.3 s on the GPU, using the busy GPU's time too)

## 2026-12-17

* Improved: the reports of time-lapse exports are **kept in a log and can be copied**. Windows and Linux:
  `timelapse.log` (Windows: `%LOCALAPPDATA%\AstroStudio\AstroStudio\logs`), Mac: the operation log. "Copy Report"
  copies it with the computer (OS, CPU, memory, GPU), the sizes of the photos and the video, the photos processed at a
  time and the list of adjustments; "Open Log Folder" opens the log. Parts split between the GPU and the CPU also give
  the number of photos of each
* Fixed: single jobs (one blur, a resampling … of a CPU step sent to the GPU) are not sent while frames of a time-lapse
  are on the GPU or wait for it. Star enhance, done on the CPU because the GPU was busy, sent its ten blurs back to the
  busy GPU (with the transfers 6.5 s per photo; GeForce GT 650M, 4K)
* Improved: whether star enhance runs on the GPU or the CPU is also decided by the speeds measured during the export.
  Where the CPU is faster (a small GPU) the CPU does it even when no photo waits (every 24th photo measures the GPU again)
* Improved: on Windows and Linux, when the GPU develops, a photo's memory is estimated closer to what is used (the
  CPU holds only the RAW file and its unpacked data). With 8 GB, 12 MP to 4K: 1121 MB estimated (about 600 MB used)
  gave two photos at a time; now three, and the GPU and the CPU wait less (with two, the length of one photo's way
  through set the pace)
* Improved: the horizontal passes of wide CPU blurs (σ 6 and more) run four rows side by side (the same additions in
  the same order: the same result bit for bit). Star enhance at 4K on 2 cores: 1.6 s → 1.35 s (wide blurs 0.69 →
  0.48 s). It helps every process with wide blurs (dehaze …)

## 2026-12-15

* Improved: **star enhance runs on the GPU** in time-lapses. Only finding the stars (in the mean of the colours, one
  plane) and painting the gain of each star are done on the CPU; the blurs and openings for the background and the
  lifting are done with the photo staying on the GPU. When other photos wait for the GPU (a small GPU that holds one
  photo at a time), it is done on the CPU as before and the GPU goes to them, so that the CPU and the GPU work at the
  same time (with a 1 GB GeForce GT 650M, star enhance always on the GPU took 1278 s instead of 906 s). In the report
  "GPU/CPU (GPU …, CPU …)" gives the seconds per photo done on the GPU and on the CPU
* Fixed: a working plane let go of on the GPU is freed only after the computations queued before it ran, so more
  memory was used than estimated (star enhance at 4K: up to 1.1 GB for 253 MB estimated; colour interpolation of
  12 MP: 641 MB for 321 MB). On a 1 GB GPU it ran out of memory (OpenCL -4) or got slow. Working planes are used
  again, and new ones are made after the queued computations ran: the estimate holds
* Improved: wide blurs on the GPU (σ 6 and more: the transmission of dehaze, the background of star enhance …) use
  running sums like the CPU: the same work per pixel whatever the width (it grew with the width before)

## 2026-12-12

* New: the **Live Stack** screen in the Windows and Linux versions, laid out like the macOS app. Frames taken with a
  camera (ZWO ASI, INDI, the simulator) or saved into a folder by a capture program are aligned on the stars and
  stacked. On the left: camera or folder, the camera list and connecting, exposure, gain and the other settings, the
  simulator, capturing (saved as 16-bit FITS), alignment, frames left out, stacking, calibration (masters taken with
  the camera: dark, flat with automatic exposure, bias) and the stack (auto save, save, open in Image Adjustment). In
  the middle the stack (or the last frame); on the right the counts, total exposure and elapsed time, the histogram,
  FWHM and stars of every frame, the frame list and the display adjustments (black, mid, white, each of R, G, B, tone
  curve). Files and folders can be dropped
* New: the **Polar Alignment** screen in the Windows and Linux versions, laid out like the macOS app. Observing sites
  (list and editing; no map), the camera, plate solving (field of view, refraction). Rotation (record a position →
  turn the RA axis → the altitude / azimuth error as numbers, a target plot and its history; a saved axis), polar
  scope (the pole star's hour angle and its place on the reticle) and drift (measure the directions → the drift in
  declination → altitude / azimuth, results kept and combined). Practice with the simulator
* Improved: on Windows ZWO's SDK (`ASICamera2.dll`) is loaded from next to `AstroStudio.exe`; unzip the SDK into
  `ThirdParty/ZWO` and each build copies it there. The message when it is missing now fits Windows and Linux
* Fixed: the live stack's auto save happened before the frames still waiting were stacked (macOS too)
* Fixed: on Windows stacking large RAW files (NEF and others) could stop with "bad allocation". The number of
  frames read at the same time now follows the memory free at the moment, and the memory used for frames stays within
  what is free (the rest goes to temporary files). The previous preview is let go when processing starts. If memory
  still runs out, the message says in which process, how much was free and what to do
* Fixed: in the time-lapse, with little GPU memory (e.g. GeForce GT 650M) the photos on the GPU at the same time ran
  out of memory and most photos were quietly done on the CPU. The number of photos on the GPU at once now follows its
  memory (what one needs is measured on the first photo), and a photo that runs out is done again alone. When photos
  were done on the CPU, the export report gives how many and why, and the GPU status is updated. The GPU name shows
  its memory (OpenCL)
* Fixed: with OpenCL (Windows, Linux) computations over images of uneven sizes, such as the colour interpolation,
  were very slow on NVIDIA GPUs (e.g. 6.6 s a photo on a GeForce GT 650M). They are now sent in groups of 256
* Improved: a time-lapse photo needs about two thirds of the GPU memory it did (12 MP RAW to 4K: 504 MB to 321 MB).
  The colour interpolation keeps its working planes only while they are needed, and the resize lets the photo go
  half way
* Fixed: when a photo of a size that had fitted on the GPU ran out of memory once (the screen or other apps), all
  the remaining photos were done on the CPU. Now that photo and the next 2 are, then the GPU again. Parts of the
  report done on the GPU for some photos and on the CPU for others also give the seconds of each
* Improved: an adjustment the GPU does not have (star enhance and others) in a time-lapse recipe sent everything
  after it to the CPU, and the photo kept the GPU meanwhile. Now only that adjustment runs on the CPU, the rest goes
  back to the GPU, and other photos use the GPU while it is on the CPU
* Fixed: star enhance made the sky just above a mountain ridge or a tree line brighter, like a band (the background
  was blurred together with the dark ground, so the sky above the ridge was taken for star light). The background is
  now also found with a method that keeps shapes larger than stars up to their edges (an opening), and the higher
  one is used. Stars in the open sky are enhanced as before
* Improved: the minimum and maximum filters (star enhance, the reduction of ringing) are faster (about 2.4x at 4K)
* Fixed: on a PC with about 1 GB of GPU memory (Windows) all the photos of a time-lapse could be done on the CPU.
  Blurs and other GPU work inside CPU processes (star enhance …) used GPU memory next to the photos on the GPU
  without being counted. They count now, and when they do not fit the CPU does them without waiting. When the first
  photo did not fit even alone, the GPU is tried again 2 photos later (up to 3 times) instead of giving up
* Added: **Measure every** for the adjustment anti-flicker of the time-lapse ("Brightness" tab): how often the
  photos are measured before an export (automatic by default: every 3rd photo for a width of 31). The photos
  between take the values on the line between their neighbours before smoothing, so there are no steps
* Improved: the settings on the right of the time-lapse (adjustments, brightness, trails, output) always show
  their scroll bar
* Added: a **ground mask** for the time-lapse. Trace the ridge of the mountains on the photo, and star enhance and
  gradient removal leave the ground below the line alone (macOS, Windows, Linux). Saved in the project
* Fixed: gradient removal (automatic), divide (vignetting), uses one factor for all colours. A factor per colour
  made the corners and the ground magenta or green where there are no samples
* Fixed: gradient removal (automatic) on photos with ground (landscapes) took cells of the ground and across the ridge
  as background samples, and the surface fell far on the ground: divide (vignetting) gave very large values and a
  rainbow band, subtract made the ground brighter. Very dark cells (ground), bright cells (trees) and cells with two
  levels in them (the ridge) are no samples, and where there are none the surface stays within its range over the
  sky samples (synthetic landscape: unevenness of the sky 49 % -> 13 %, the largest value with divide 998 -> 0.47)
* Fixed: star enhance enhanced small bright points along a ridge and leaves as stars (a row of dots along the
  ridge). "Stars" whose background a little way off is much darker or brighter (the edge of the ground or of
  trees) are not enhanced
* Fixed: rebuilding everything on a PC with little memory stopped MSVC with C1060 "compiler is out of heap space".
  One compiler runs per 2 GB of memory (change it with `ASTRO_COMPILE_JOBS`)
* Improved: with about 1 GB of GPU memory, 512 MB is left for the screen and the photos go to the GPU one at a time.
  A photo that ran out of memory next to others and was then done alone is not shown as the GPU's last problem

## 2026-12-11

* New: the **Time-lapse** screen in the Windows and Linux versions, laid out like the macOS app. Open a folder of photos
  (RAW, JPEG, TIFF, FITS …): on the left the list of photos (keyframe, time, exposure, measured brightness, Holy Grail,
  transition, deflicker and the result in EV) and the brightness graph; in the middle the preview (after, split, before;
  the corrections shown; the "Video area" frame for crop and tilt) and the **video preview** (all frames made small and
  played; before, after, split, side by side); on the right four tabs: Adjust (the recipe, development, values at
  keyframes, adding processes), Brightness (measuring, Holy Grail, Auto Transition, deflicker with areas, smoothing of
  adjustments that measure every photo, visual deflicker, the apply buttons), Light trails (growing, fixed length,
  fading; limited by a mask) and Output. Make keyframes (where the brightness changes or evenly), copy adjustments to
  keyframes, projects (.astrotl, the same format as on macOS). Export: MP4 (H.264, HEVC, HEVC 10 bit) through Media
  Foundation (the graphics card) on Windows, MOV / ProRes and video on Linux through ffmpeg, and 16-bit TIFF, PNG and
  JPEG sequences directly
* Improved: long check box texts in the settings of the Windows and Linux versions wrap instead of running past the panel

## 2026-12-07

* Changed: **Image Adjustment in the Windows and Linux versions is now the same screen as on macOS**. The icons on
  the left (effects, library, crop, masks, layers, the categories of processes, channel combination, multi-file
  composites) open their list; choosing a process shows its settings with Cancel, Defaults and Apply (until it is
  applied it is checked before / after / compared; double-click a history item to readjust it). Above: Open, Save,
  Export, Combine multiple files, Channel combination, the display (automatic, stretched, as is; camera colors; mask
  display) and the zoom; on the right the histogram (with peaks) and the history (the processes of a mask listed
  under it, drag the left end of a row to reorder, ＋ to add to that mask). The **tone curve** (one frame switching
  RGB / R / G / B, with the histogram of the input, points added and removed) and **levels** (drag the triangles
  under the histogram, automatic keeping or balancing colors) work as on macOS, and pinpoint stretch, digital
  development etc. show their transfer curves. **Masks** (ellipse, radial gradient, rectangle, linear gradient,
  brush, star mask, brightness range) are drawn on the image (move, size, rotate; paint or erase with the brush) and
  shown in red. **Crop** is a frame on the image (move, corners for the size, rotate; aspect ratio, 90° left /
  right, flips; the result shown at the bottom right). **Effects** (Vivid, Warm …), the **library** (process sets
  saved, applied, exported to and imported from files; the macOS format), **AstroStudio files** (.astrostudio, the
  same format as on macOS: they open in either version), **multi-file composites** and **channel combination** are
  there too. The tone curve and levels of the processing sequence use the same editors. Layers will follow
* Changed: Moon & Planets in the Windows and Linux versions has the macOS layout (the settings on the left under
  headings and separators; frames / result, display and comparison above; the frame scrubber (better / worse frame,
  best) and the quality graph below; the wavelets with the gain and the noise of each layer on two lines)
* Fixed: AstroStudio files (.astrostudio) recorded the size of the zip directory 12 bytes too large, so other zip
  tools warned about them (the app still opens the older files)
* New: **Image Adjustment** in the Windows and Linux versions. Processes are applied to an image (a file, a dropped
  file or the result of Image Processing) and checked before / after / compared (drag the white line). The settings
  of the selected process are on the left; the histogram (R, G, B, luminance, log) and the history (on / off,
  reorder, delete; processes inside a selection mask are indented) on the right. The preview is computed on a
  reduced image at once and then replaced by the whole image, so zooming in shows real pixels (intermediate results
  are kept within a memory budget: changing a late process does not recompute the early ones). Export (TIFF 16 / 32
  bit, FITS, PNG, JPEG) and "Add to the Sequence". A RAW gets debayering first
* New: **Moon & Planets** in the Windows and Linux versions. Opens SER, uncompressed AVI and bursts of images, grades
  every frame (a quality graph; click to show a frame), stacks the best frames aligned at alignment points, and
  finishes with the RGB shift correction and wavelets (before / after / compare; display as is, brighter or
  stretched). Saves TIFF and FITS, "Open in Image Adjustment". MP4 and MOV cannot be opened on Windows / Linux yet

## 2026-12-06

* New: **the GPU on Windows and Linux (OpenCL)**. On NVIDIA, AMD and Intel GPUs, debayering (RCD), blurs and
  resampling run on the GPU (the same text of computations as Metal on the Mac). The GPU is checked first and used
  only when it passes. "Process with the GPU" in the common settings turns it on or off and shows its state
* Improved: the Windows and Linux versions now have the colors of the Mac version: macOS's light and dark colors,
  following the system setting (Windows' "app mode"; the "View" menu can fix one). The process boxes are as on the
  Mac too, with the color stripe and number of each process and the state as color
* Fixed: **the build failed with Visual Studio 2026**. The .sln configuration (windows) was tied to Visual Studio
  2022, so with only VS 2026 installed it stopped with `MSB8020` (no v143 build tools), and the vcpkg that comes with
  Visual Studio cannot install LibRaw without a version baseline (`builtin-baseline`) in `vcpkg.json`. The
  configurations are now **windows** ("Open Folder", with VS 2022 or 2026), **windows-vs2026** and **windows-vs2022**
  (.sln), and the vcpkg baseline is pinned to 2026.10.16
* Improved: on Windows, when Qt was not found, only the core and the tests were built, silently, without the app
  (AstroStudio.exe). Configuring now stops with where it looked and why (`-DASTRO_BUILD_APP=OFF` builds only the core
  and the tests), and Qt for MSVC in `C:\Qt` (the newest version) is used automatically when `QTDIR` is not set.
  `QTDIR` may point to `…\bin`, and Qt for MinGW, which Visual Studio cannot use, is reported as such. In the
  solution the app's project is now "AstroStudio" and the tests are in a "Tests" folder
* New: **English documentation** — `README.en.md` and `docs/en/` (features and usage, developer notes, this
  changelog), with links between the English and Japanese versions
* New: **Windows and Linux versions (Qt 6)**. `apps/qt` has a Qt Quick interface; the first screen ported is Image
  Processing (the sequence of processes, the settings of each, running, preview of the results, log). It uses the
  same core and the same processing flow files as the macOS app, and switches between English and Japanese the same
  way (menu "Language / 言語"). The other screens (Image Adjustment, Moon & Planets, Time-lapse, Live Stack, Polar
  Alignment) say "not ready yet" and will be ported in turn
* Visual Studio: `CMakePresets.json` (configurations that generate a .sln, and one for "Open Folder") and `vcpkg.json` (LibRaw, zlib). Every build puts the Qt DLLs next to the exe, so the app starts directly
  with F5 or a double-click
* GitHub Actions: on Windows (Visual Studio 2022, Qt 6.8) the core tests run and the app is built, started and
  packaged (AstroStudio-windows-x64). On Linux (Qt 6.4) the app is built too, and English and Japanese screenshots
  are taken and checked
* Fixed: on Windows, images from INDI cameras could not be saved to paths containing Japanese (the files are now
  opened with UTF-8 paths); the core did not build in the Debug configuration of Visual Studio (`/O2` with `/RTC1`)

## 2026-12-05

* Improved: **English** (screens, menus, messages, names and settings of processes, errors). English when the first
  language of macOS is not Japanese; switch with the menu "Language / 言語" (after a restart). The core (C++) uses
  `as_set_language`, the app `L()` and English tables (`tools/i18n_core.py`, `tools/i18n_app.py`; CI checks for
  missing translations)
* Improved: ZWO cameras on Apple silicon: `tools/install_zwo_sdk.sh` installs the libraries for both Apple silicon
  and Intel (those ZWO provides to INDI) and prepares libusb. When the library cannot be loaded, the reason is shown
  (an Intel-only library, no libusb …)
* Fixed: **polar alignment sometimes "solved" skies that were not near the pole**. In photos with many stars (up to
  250 detected), about 8 random stars fall within the tolerance of catalog stars anyway, so fields far from the pole,
  or solutions with a wrong field of view, could pass (found by the macOS tests on GitHub; 1 in 3–4 of 120 varied
  photos). The probability of the number of matched stars arising by chance is now computed from the star density,
  and a solution is accepted only when it is below 10⁻¹² (random skies are at least about 10⁻⁷, correct solutions
  below 10⁻¹⁷). The search continues past wrong candidates, so correct solutions are found more often
* Fixed: the Release build in Xcode 16 stopped because the type of an expression in the time-lapse brightness
  computation could not be inferred; the expression was split
* Improved: polar alignment with narrow fields (2° and the like) now solves even when many faint stars missing from
  the catalog are in the image (patterns are matched with only as many of the brightest stars as the catalog has
  there). 2° images with 190 added faint stars: before, 7 of 8 did not solve; now all do
* Improved: **Intel Macs**. `tools/build_libraw.sh` builds LibRaw from source as a static library for both CPUs
  (arm64 + x86_64), and `tools/build_mac_app.sh` makes an app that runs on Apple silicon and Intel (no Homebrew
  needed) and a zip for distribution. In Xcode, `ASTRO_ARCHS` in `Config/AstroStudio.xcconfig` builds for both too
* Improved: GPU on Intel Macs: an integrated GPU (shared memory) is preferred when there is one (access to shared
  memory is slow from a discrete GPU)
* For publishing on GitHub: MIT License, a note that the code was generated by AI (Claude), a shorter README with
  the details moved to docs/. GitHub Actions run the core tests (Linux, macOS) and build the app
* Fixed: the height of the status line at the bottom of Polar Alignment, Live Stack, Moon & Planets and Time-lapse
  is now fixed. It changed whenever the exposure progress or the analysis indicator appeared or disappeared, moving
  the image above up and down every few seconds

## 2026-12-04

* Improved: time-lapse H.264 / HEVC now use no B-frames, a keyframe every 2 seconds and a slightly higher bit rate
  (H.264 about 66 Mbps for 4K 30p at quality 80). With the earlier settings (B-frames, keyframes every second), the
  size and shape of stars changed from frame to frame (sharp and long at keyframes, soft in B-frames) and seemed to
  pulse. For the best quality use ProRes 422 (every frame independent, without this wobble)
* Improved: the number of time-lapse photos processed at once is decided from the currently free memory as well as
  the installed memory (with large images held by other screens it was swapping and running at half speed)

## 2026-12-03

* Fixed: **damaged frames are removed automatically**. Frames with bands of rows shifted horizontally or vertically
  by transfer errors during capture, or with bands of mixed color order (Bayer), have sharp edges, so they were picked
  as "the best frames" and distorted the stacked image (about 25 of the 4,617 frames of a Jupiter video). Frames
  whose row steps, pixel-level patterns or disk shape (a spread unaffected by moons) stand out from the other frames
  of the same video are removed, and the quality section shows "N damaged frames excluded"
* Improved: the white comparison line can be grabbed in a wider band (±12 pt around the line and the round handle in
  the middle), and in the whole view (which cannot be moved) dragging anywhere moves the line. When zoomed in, drag
  on the line, or anywhere with ⌥. Before, a drag slightly off the line moved the picture instead, so the line (fixed
  to the screen) seemed not to move
* Improved: the conversion of MP4 / MOV frames (8-bit → 16-bit, square pixels) moved to the core (C++). Run in Debug
  from Xcode, Swift is not optimized and this conversion took a long time per frame (the core's C++ is optimized
  even in Debug)
* Fixed: OpenDML AVI files where the position of the next part differs from the written size (FireCapture and
  others, over 4 GB). All frames are read from the indexes (indx, ix00) (e.g. 909 → 4,617 frames)

## 2026-11-30

* Fixed: SER and AVI frames and results were shown with the automatic stretch for faint objects, so planets clipped
  to white and the background looked bluish gray (MP4 was shown correctly). They are now shown "As is"
* Fixed: **videos with non-square pixels** (DV / DVD 720×480 with a pixel aspect ratio of 40:33 and the like) are read
  in the shape a player shows (square pixels, e.g. 873×480). Before, the width was squeezed and the Moon was stretched
  vertically
* Fixed: **AVI over 4 GB**: files where the size of one RIFF overflows 32 bits (the declared end falls in the middle
  of a frame) and padding between parts are read to the end, through the OpenDML indexes (indx, ix00, 64-bit) or by
  walking the frames in order
* Fixed: the shifts of alignment points stopped abruptly at the border with places without points (the sky around a
  planet), bulging the edge or leaving streaks. They now return smoothly to the global shift toward the border, and
  points that disagree with their neighbors (points that locked onto the limb or noise) are not used

## 2026-11-28 (fixes from a review of all features)

All features were reviewed, and what was found by a check that automatically compares every process along the
app's paths (whole image, cut-outs of the zoomed view, reduced preview, masks, monochrome, RAW)
(`build/consistency_check [process ID]`, Tests/CoreTests/consistency_check.cpp) was fixed (the main items were added
to the tests as well).

* **Differences between preview / zoomed view and the applied result**: values decided from the whole image
  (black points from statistics, the star list, the background gradient model, measured star colors, the haze color,
  the chromatic aberration estimate, the LHE tiles, the PSF, saturation detection and noise level of deconvolution,
  the noise level of noise reduction) are now **measured on the whole original image** also for reduced previews and
  cut-outs of the zoomed view (a measured value is remembered). The zoomed view now matches the applied result for
  almost every process (deconvolution: largest difference 0.47 → 0.0000; display while editing a star mask: mean
  difference 0.11 → 0.002; previews of gradient removal, background neutralization and color calibration: identical;
  LHE preview: difference 1/40)
* **RAW black level**: a RAW opened directly in Image Adjustment (and RAW layers) got its colors from white balance
  without the sensor's black level subtracted (magenta shadows). It is now subtracted once, before debayering, white
  balance, the color matrix and flat correction (recorded in the image)
* AstroStudio files and FITS store the RAW black and saturation levels (the same development after reopening).
  "No data" (NaN) in floating-point FITS is no longer turned into 0
* **Add compositing** (RAW): the black level accumulated once per frame; now only one is kept
* **Blue halo removal**: on images with a bluish sky (after a stretch …), blue was removed from the sky around stars
  too, leaving dark disks (greenish shadows), blue stars turned white, and blue bleeding shifted sideways became
  crescents darker than the sky. Now **only the blue added by the star** is removed, relative to the sky color around
  the star (the median of a ring outside the halo) (decided from averages over small areas, so noise leaves no disk;
  the color of the star's center is kept). The blue reference follows the sequence of star colors (B/G = G/R) rather
  than green, so blue stars do not get cyan (greenish) surroundings
* Fixed: **changing a layer's settings removed its layer mask** (applying a change of blend mode, opacity and so on
  lost the mask settings)
* The display row of Image Adjustment: "Camera colors" and "Show mask" no longer wrap to two lines (when narrow, the
  zoom slider is left out)
* Fixed: "No correction" in chromatic aberration correction applied the given R and B values
* Pixel math works on RAW (Bayer) data as well (before, it was listed as usable but stopped). "No data" is kept
* The message when a color process is used on a monochrome image ("cannot be used on monochrome images" instead of
  "after debayering")
* Deleting the whole history also deletes the snapshots
