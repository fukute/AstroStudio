# AstroStudio — features and usage

**English** | [日本語](../MANUAL.md)

This is a description of each feature, for after you have built the app as described under "Building" in the
[README](../../README.en.md). The design and tests for developers are in [DEVELOPMENT.md](DEVELOPMENT.md), the
record of changes in [CHANGELOG.md](CHANGELOG.md). Names of menus, buttons and settings are those of the English
user interface.

> This manual was translated from the Japanese version. Some screenshots and labels may lag behind the app.

## Contents

* [Getting started](#getting-started)
* [Step 1: Calibration](#step-1-calibration)
* [Step 2: Color development](#step-2-color-development)
* [Step 3: Alignment and stacking](#step-3-alignment-and-stacking)
* [Image processing (post-processing)](#image-processing-post-processing)
  * [The adjustment window of each process](#the-adjustment-window-of-each-process)
  * [Display brightness (result preview, adjustment windows, saved images)](#display-brightness-result-preview-adjustment-windows-saved-images)
  * [Histogram (below the middle column)](#histogram-below-the-middle-column)
  * [Reading TIFF](#reading-tiff)
  * [Zooming (result preview and adjustment windows)](#zooming-result-preview-and-adjustment-windows)
  * [Tone](#tone)
  * [Masks, noise, color](#masks-noise-color)
  * [Background and tone (group 3)](#background-and-tone-group-3)
  * [Sharpening and stars (group 4)](#sharpening-and-stars-group-4)
  * [Basic and lens corrections](#basic-and-lens-corrections)
  * [Image Adjustment (its own screen)](#image-adjustment-its-own-screen)
  * [Masks](#masks)
  * [Layers](#layers)
  * [Crop and rotate](#crop-and-rotate)
  * [Effects and library](#effects-and-library)
  * [Saving and exporting](#saving-and-exporting)
  * [Combining files](#combining-files)
  * [Step 5: Combination, arithmetic and repair](#step-5-combination-arithmetic-and-repair)
  * [Time-lapse (its own screen)](#time-lapse-its-own-screen)
  * [Moon and planets (its own screen)](#moon-and-planets-its-own-screen)
  * [Live stacking (its own screen)](#live-stacking-its-own-screen)
  * [Polar alignment (its own screen)](#polar-alignment-its-own-screen)
* [Phones and tablets (Android, iPhone, iPad)](#phones-and-tablets-android-iphone-ipad)
* [Operation log](#operation-log)
* [Known limitations](#known-limitations)

## Getting started

1. Choose where to save with "Output folder" in the toolbar
2. Select "Load files" in the processing flow and drop files on the Light, Dark, Flat … tabs
   (selecting a file shows its preview and header information)
3. ⌘R (Run). The log shows the statistics and warnings of each stage
4. Switch between "Processed lights", "Master dark" and so on with the menu above the preview to check them
5. `calibrated/cal_*.fits` and `masters/master_*.fits` are saved in the output folder

**Files of the same name** (chosen above the Run button)

* Add a number (default): every output of the run gets the same number (`stack_linear_0003.fits`,
  `result_0003.tif`, `registration_0003.csv`, folders `calibrated_0003/`, `masters_0003/`). The number is the
  largest one in the output folder + 1
* Ask before running: lists the outputs that already exist and lets you choose "Save with a number",
  "Overwrite" or "Cancel"
* Overwrite: the same names every time (the earlier behavior)

The processing flow is saved automatically and restored at the next start. File > Save Processing Flow… writes it
as JSON.


## Step 1: Calibration

| Feature | Details |
|---|---|
| Reading | FITS (BITPIX 8/16/32/64/-32/-64, BAYERPAT and XBAYROFF/YBAYROFF), camera RAW and DNG (LibRaw) |
| Frames | Light / dark / flat / bias / dark flat; drag and drop or a folder |
| Consistency checks | Different sizes or Bayer patterns are errors; different exposure times, temperatures (3 °C or more), ISO or gain are warnings |
| Master frames | Average / median / sigma clipping / winsorized sigma clipping (default) |
| Dark subtraction | On the Bayer data; dark scaling and pedestal. Without darks, the bias or the black level |
| Flat correction | Subtracts the offset (dark flat → bias → black level), matches the brightness and combines; normalized to 1.0 per CFA color |
| Hot / cold pixels | A map from the local residuals of the master dark + (optional) detection of isolated points in each frame; filled from neighbors of the same color |
| Output | Calibrated frames and masters as FITS (32-bit float / 16-bit) |
| Preview | Bayer mosaic or simple color display, STF-style auto stretch, statistics |

## Step 2: Color development

| Component | Details |
|---|---|
| Debayer | RCD (recommended) / bilinear / superpixel (half size). Values stay linear and are not clipped; negative values are kept |
| White balance | As shot (RAW metadata) / automatic (matches the medians of the colors) / manual. Works on Bayer data (before debayering) and on RGB |
| Color matrix | The camera's own color conversion recorded in the RAW (camera RGB → linear sRGB). Strength 0–1 |
| Save TIFF | 16/8-bit, linear or auto-stretched. The result image, or each frame before stacking |

* These processes work on one image at a time, so they can be used on a stacked image ("Load one image") and on
  each frame before stacking
* The as-shot white balance and the color matrix are also recorded in intermediate files and FITS output
  (keywords `CAMWB_R/G/B`, `CCM11`–`CCM33`)
* Presets (… at the top right of the sequence): calibration only / calibration + color development / color
  development of one image

On fine point-like stars RCD has about half the error of bilinear interpolation (tested on synthetic star fields).
For one 45-megapixel image on a 2-core test machine: RCD 3.7 s, bilinear 0.8 s, superpixel 0.1 s.

## Step 3: Alignment and stacking

| Component | Details |
|---|---|
| Alignment (stars) | Detects stars (background mesh, centroid, FWHM, roundness), matches triangle patterns of bright stars with the reference frame and solves "rotation + translation" (scale and affine can be chosen) with RANSAC + least squares. Handles meridian flips (180°). The reference frame is chosen automatically (the frame with the smallest stars). Frames that lost stars to clouds, or with large stars, can be excluded. Results in `registration.csv` |
| Stacking (composite) | Transforms each frame onto the reference frame and combines them, rejecting outliers (satellites, airplanes, cosmic rays) with sigma clipping and others. Background normalization; cropping to the area covered by all frames |

* **Stacking the Bayer data**: the result is still a Bayer image (colors are not mixed). Memory is 1/3 of RGB, and
  color development runs once at the end
  * Interpolation "RCD interpolation (high quality)" (default): each frame is RCD-interpolated internally, and
    only the needed color is taken back into the Bayer pattern
  * Interpolation "Same-color pixel interpolation (fast, slightly softer)": interpolates from pixels of the same
    color only. Faster, but stars get a little larger (about +25% in tests)
* **No intermediate files**: dark subtraction, flat correction and hot pixel removal are applied when alignment
  and stacking read each frame (calibrated frames are not saved). Decoded RAW data is kept in memory as 16-bit and
  not decoded again
* **Half precision**: transformed frames are kept as half floats (16-bit). The error is below 1/100 of the noise
  of one frame, and memory is halved
* Temporary files are used only for what does not fit in memory, and the result is bit-identical to an in-memory
  run (confirmed by tests)
* To develop first and then stack, just put color development before alignment

Tests (synthetic star field, rotation ±2°, translation ±25 px, with noise): rotation error 0.015°, translation
error 0.04 px, star position error after stacking 0.07 px, star size +5%, noise 1/√frames, satellite trails
removed.

## Image processing (post-processing)

### The adjustment window of each process

* **Double-click** a process box (or right-click → "Open the adjustment window", or the "Adjustment window" button
  on the right) to open a window for that process. Windows of several processes can be open at once
* The window previews **the image just before this process**: before / after / side-by-side comparison (drag the
  white line). The preview image is kept reduced at run time (1600 px by default). If there is none yet, use
  "Run up to this process"
* Processes applied to each frame before stacking (those after "Load files", calibration and so on) are previewed
  on **the first light frame** (also when only one light is loaded)
* Values set in the window become the settings of the sequence, and are included in a saved processing flow
* **The same process can be inserted any number of times**, at different places with different values (e.g. a
  tone curve right after the stretch, and another one for finishing)

### Display brightness (result preview, adjustment windows, saved images)

* The display is **"Auto"** by default: linear images (right after stacking …) are stretched for display, and
  tone-processed images (auto stretch, digital development, tone curve, levels with a moved midtone, pinpoint)
  are shown **as their values**
* A camera RAW (a single one, also the frames before stacking) gets, with "Auto", a look close to the camera, Preview
  and Photos (the black level black, the saturation white, a camera-like tone curve and sRGB): an astronomical
  stretch makes the night sky look veiled in grey. Choose "Stretch (keep colours)" for the astronomical stretch.
  TIFF and JPEG exports with "Auto" look the same
* The brightness of saved TIFF is also "Auto" by default, so **the result preview looks like the saved TIFF**
  (difference 0/255 in tests)
* With "Auto", the adjustment window shows before and after with the same stretch (so the change made by the
  process is visible as it is), and shows the after image as its values when the process made it tone-processed
* The stretch is the same for R, G and B (the color balance is that of the saved image). "Stretch (per channel)"
  shows the image with the color cast removed
* The display state is shown below the preview (at the bottom in the adjustment window)
* RGB TIFF files carry an embedded sRGB ICC profile (other apps show the same colors)
* Whether an image is tone-processed is also saved in FITS as `STRETCHD`

### Histogram (below the middle column)

* Shows the histogram of the image in the preview. Check R, G, B and luminance; "Log" makes the vertical axis
  logarithmic, and "Peak" marks the most frequent brightness (usually the sky background) with a line and a value
* Hovering shows the value at that position (0–1 and as 16-bit) and the pixel count of each channel

### Reading TIFF

* "Load one image" and "Load files" read TIFF (.tif / .tiff): 8/16/32-bit integer and 16/32/64-bit float,
  gray / RGB / RGBA, strips / tiles, uncompressed, LZW, ZIP (Deflate) and PackBits, with predictors (horizontal,
  floating point)
* "Tone": automatic (8-bit images and images with a bright background count as tone-processed) / linear /
  tone-processed. This affects "Auto" of the display and of TIFF saving

### Reading JPEG and PNG

* JPEG (.jpg / .jpeg) and PNG (.png) can be read too: "Load files", "Load one image", and in Image Adjustment Open, layers
  and multi-file composites. Unlike RAW they are **not developed**: the values of the file are used as they are (0–1)
  and shown as a tone-mapped picture
* A JPEG is turned upright by its EXIF orientation; the camera, exposure time, ISO and date come from EXIF. A 16-bit
  PNG is read as 16 bit
* They are read with stb_image (public domain / MIT, `ThirdParty/stb`)

### Zooming (result preview and adjustment windows)

| Action | |
|---|---|
| Zoom in / out | The bar at the top (whole / 100% / − / slider / +), pinch, ⌘ (or ⌥) + scroll, double-click (whole ⇔ 100%) |
| Move | Drag the image, scroll bars, trackpad / wheel scrolling |
| 100% | One image pixel = one screen pixel (also on Retina). At up to 3200% the pixels show as squares |

* The whole view is shown at once from a reduced image; when zoomed in, **only the visible part is redrawn at full
  resolution** (the display stretch is decided once for the whole image, so the brightness does not change with
  zoom)
* The result preview shows the value of the pixel under the mouse (RGB; color and value for Bayer images)
* Processes with an open adjustment window **keep the image before them at full resolution** when run. When zoomed
  in, the visible part is cut out at full resolution, processed with the current settings and shown (with a margin
  around it for blurs and wavelets). Processes that use statistics such as averages or the background (auto
  stretch, digital development, background neutralization, color calibration) use the statistics of the whole
  image, not of the cut-out part, so the whole view and the zoomed view agree
* When there is no full-resolution image yet, press "Run up to this process". **If no setting before stacking has
  changed, the last stacked image is reused**, so only the processes after stacking are redone, quickly. A partial
  run does not save files

### Tone

| Process | Details | Adjustment window |
|---|---|---|
| Levels | Black point, midtone, white point (RGB together + R, G, B separately for color balance) | Drag the triangles on the histogram; automatic (keep colors / per channel) |
| Curves | A curve through control points (RGB together + R, G, B separately); can be applied to luminance to keep hues | Edit the curve directly (click to add a point, drag it out of the frame to remove it) |
| Pinpoint curve | Stretches only around a chosen level (to bring out faint nebulae) | Click on the preview to pick the brightness of that place |
| Digital development | y = k·x / (blur(x) + a). Compresses bright areas while lifting faint ones, and enhances edges | Shows the transfer curve |
| Auto stretch | Decides the black point and midtone from the background statistics (like STF) | Shows the transfer curve |

### Masks, noise, color

| Process | Details |
|---|---|
| Selection mask | A star mask (detected stars as circles sized by FWHM and brightness) or a brightness range. Invert, blur, strength. **The following processes apply only to the masked part**, until "Remove mask" or the next mask. The adjustment window shows the selection in red |
| Remove mask | The following processes apply to the whole image again |
| Luminance and color noise reduction | Splits luminance and chroma and damps each wavelet (à trous) layer according to its noise. Luminance: the smaller the value (the closer to noise), the stronger (star cores are kept); color: removes background blotches strongly. "Keep the color of stars and details" (on by default) keeps the color of stars and fine structures |
| Noise reduction | A quick noise reduction, for ordinary photos too: one control for the grain in brightness, one for blotches of color, and "detail", which keeps more fine lines and stars the higher it is |
| Background neutralization | Takes the dark pixels (40% by default) as background and makes the R, G and B background equally bright |
| Color calibration (stars) | Measures many stars (up to 3000, saturated ones excluded) and sets the R and B factors so that the average star is white (also neutralizes the background). Works on stretched images too by converting back to light (most accurate at the linear stage). When too few usable stars are found, the reason is shown |
| SCNR (green removal) | Lowers green to the average (or maximum) of R and B. Optionally keeps the brightness |
| Hue adjustment | Changes the hue shift, saturation and brightness of a chosen range of hues only |
| Lab color adjustment | Adjusts the overall saturation in CIE Lab, and the saturation of red, yellow, green, cyan, blue and magenta separately |
| Color matrix | A saturation matrix that keeps brightness, or a 3×3 matrix given directly |

Example: Auto stretch → Selection mask (star mask, inverted = background) → Luminance and color noise reduction →
Remove mask → Lab color adjustment

### Background and tone (group 3)

| Process | Details |
|---|---|
| Gradient removal (automatic) | Divides the image into a grid, fits a surface of degree 1–4 to the background without stars and nebulae, and subtracts it (light pollution, gradients) or divides by it (vignetting). The "Background model" output shows what is removed. In photos with ground (landscapes) the ground (very dark cells), bright trees and cells across the ridge are no samples, and on the ground, where there are none, the surface stays within its range over the sky. For linear images |
| Self flat | Without flat frames: corrects vignetting and slow unevenness by dividing the image by a flat made from the image itself. The size is what counts as unevenness: too small, and the faint extent of nebulae and galaxies is flattened too. Bright objects can be kept out of the flat, and the output can show the flat. Small marks such as the shadows of dust need real flat frames |
| Arcsinh stretch | y = asinh(β·x)/asinh(β). Applied to luminance, keeping the color ratios, so stars keep their color even with a strong stretch |
| Masked stretch | Stretches in small repeated steps with the image itself as the mask, until the background reaches the target brightness. Bright stars are hardly stretched and do not bloat |
| Local histogram equalization (LHE) | Redistributes brightness with the histogram of each tile to bring out faint structures (with a contrast limit; four tiles are interpolated for smoothness) |
| HDR compression | Narrows the brightness range of large structures such as the cores of galaxies, keeping the fine structures |

* When zoomed in (adjustment window), each process cuts out the part with the margin it needs (blur radius, tile
  size …), and processes whose result depends on the position (the surface of gradient removal, the tiles of LHE)
  compute in the coordinates of the whole image, so the result matches the sequence

### Sharpening and stars (group 4)

| Process | Details |
|---|---|
| Sharpen (unsharp mask) | Radius, amount, threshold (noise is not enhanced). Suppresses dark rings around stars |
| Multiscale sharpen (wavelets) | Enhances or suppresses structures of 1–32 px separately with wavelets. Components at the size of the noise are not enhanced |
| Star sharpen | Sharpens only the detected stars to tighten them (suppresses dark rings) |
| Star enhance (faint stars) | Lifts fainter stars more to bring out faint stars (bright stars stay nearly as they are). Points on the edge of the ground or of bright trees (small bright points along a ridge, leaves) are not taken for stars and not enhanced |
| Blue halo removal | Suppresses the blue (purple) fringes around bright stars, only around the stars. Relative to the sky color around each star, it removes only the blue beyond the natural sequence of star colors (bluer stars bluer, redder stars redder: B/G = G/R), so the sky and star colors stay and blue stars do not turn cyan. Colors are judged as seen (with the camera white balance and color matrix of the RAW applied) |
| Deconvolution | Richardson-Lucy (Gaussian PSF, automatically from the stars' FWHM). With noise suppression and suppression of dark rings around stars (never darker than the local sky). Saturated stars (with flat tops) are left as they are |

* On a RAW opened as is (still a Bayer pattern), neighboring pixels are different colors, so sharpening, stars,
  noise, color, tone and similar processes cannot be used. Choosing one of them in the Image Adjustment screen
  first inserts "Debayer" automatically (its method can be changed from the history). Processes that work on Bayer
  data are calibration, debayering, white balance, gradient removal, masks, crop (without rotation), pixel math,
  pixel mapping and snapshots. Placed before debayering in a pipeline, the others stop with a message saying what
  to do
* With "Brightness only" on a RAW that is only debayered (camera white balance not applied yet), brightness is
  changed in the white-balanced colors, so the colors do not shift on screen

### Basic and lens corrections

Adjustments in the manner of photo development software. The slider tracks show the change of color or brightness
(color temperature from blue at 2000 K to yellow at 12000 K, tint from green to magenta, saturation from gray to
vivid, exposure and the like from dark to bright). The vertical line on a track is the default; double-click to
return to it.

| Process | Details |
|---|---|
| White balance (temperature, tint) | Corrects for the color temperature (K) of the light at capture. 6500 K changes nothing; lower is bluer, higher is yellower. Tint from green (−) to magenta (+). The factors come from black-body colors and brightness is kept (stretched images are converted back to light for the computation) |
| Saturation and vibrance | Saturation acts on everything; vibrance acts more on weakly colored parts, so vivid parts saturate less |
| Dehaze | Removes the whitish veil of haze, thin cloud and light pollution with the dark channel method, restoring contrast and color. Negative values add haze. The haze color is that of the haziest place (a bright area of the smoothed dark channel: sky, not stars). The decision uses a smoothed image, so the preview and the result agree even on noisy photos. Computed in the colors as seen (no color bias on a RAW that is only debayered) |
| Clarity | Strengthens or weakens larger edges in the midtones (local contrast) |
| Exposure and contrast | Exposure in light (EV; +1 doubles), contrast as an S curve around the middle |
| Highlights, shadows, white and black levels | Highlights and shadows adapt to the surrounding brightness (keeping local contrast); white and black levels move the brightest and darkest points |
| Curves | The existing tone curve (also listed in the basic corrections menu) |
| Lens correction (distortion, vignetting) | Distortion (+ corrects barrel, − pincushion; scaled so that no empty corners appear) and vignetting (+ brightens the corners, with a range) |
| Chromatic aberration correction | Lateral chromatic aberration (R and B shifted from G toward the edges) corrected by scaling R and B (estimated automatically or given, in ‰). Removes purple and green fringes on edges |

* Lens and chromatic aberration corrections use the distance from the center of the whole image, so the zoomed view
  (a cut-out) and the sequence agree

### Image Adjustment (its own screen)

* Open it with the menu "Image Processing" → "Open the Image Adjustment Window" (⌘E), or with "Open in Adjustment"
  above the preview
* It opens the result image, the image in the preview, files (FITS / TIFF / RAW) and AstroStudio files, and adjusts
  them with **all processes and filters**

Layout of the screen

| Place | Contents |
|---|---|
| The icon column on the left | Effects, library, crop, masks, layers and the categories of processes. Clicking an icon **slides a panel open on its right**; choosing a process in the list switches to its settings (click again to close; moving to another icon applies the changed settings) |
| The middle | Before / after / compare (full resolution when zoomed in). Mask shapes, brushes and the crop frame are handled directly on the image |
| The right | Histogram (R, G, B, luminance, log, peak; the processed image while adjusting) and the history |

History

* Lists the applied processes, masks and layers. **Double-click (pencil) to adjust again**; the check turns an item
  on or off (layers: the eye icon shows or hides them); **drag rows to reorder** them (or "Move up / down" in the
  right-click menu); select and delete (⌘ / ⇧ for several, the delete key)
* Below the row of a mask, the processes inside the mask are indented. Dragging a process below a mask row
  ("drag here to add to the mask") puts it in the mask; dragging it out makes it a process of the whole image
* Everything after a changed process is recomputed automatically. Intermediate results are kept within a memory
  limit (about 1.6 GB)
* "Add the Enabled Processes to the End of the Sequence": a mask is added as "area mask → processes inside →
  remove mask", a layer as "snapshot → (load the file) → processes inside → snapshot → back to the image below →
  image blend" (layers of RAW files are not added, because the sequence cannot develop them; use one developed to
  TIFF or FITS)

### Masks

| Kind | Handling |
|---|---|
| Ellipse / radial gradient | Drag inside to move, the handles on the four sides to resize (⇧ for a circle), the ○ above to rotate. Feathering of the edge (the dotted line is where the effect is 100%) |
| Rectangle | The same (⇧ for a square) |
| Linear gradient | Fades from the ● start (effect 100%) to the ○ end (effect 0%). The middle point moves the whole |
| Brush | Drag to paint (⌥ to erase). Size, feathering, strength, undo of the last stroke. Brushes can also add to or erase from the other shapes |
| Star mask, brightness range | The existing selection mask (stars only / everything but stars, a brightness range) |

* After a mask is added, the processes chosen next (effects and library too) are added **inside that mask** (the
  panel shows "Adding inside the mask 'Ellipse 1'"; "To the whole image" switches back; selecting a mask row in the
  history switches too)
* **Each mask keeps its processes, and deleting a mask deletes the processes inside it**. Invert and mask strength
  can also be set
* Shapes are stored relative to the whole image, so they are in the same place in the preview, the zoomed view and
  the saved result
* In the sequence the same masks are available as "Area mask (ellipse, rectangle, gradient, brush)"

### Layers

A layer is one more image laid over the image below it. Add one with "Layer" in the icon column on the left.

| How to add | Details |
|---|---|
| Duplicate the current image as a layer | A copy of the image at that point becomes the layer's image. Put processes inside and blend it with the original (enhance stars and use Lighten, blur and use Soft light …) |
| Overlay an Image File… | Another image (FITS, TIFF, camera RAW, DNG) becomes the layer's image. Lighten by default (meteors or stars from other frames). For a RAW, debayering is put inside the layer first |

* **Processes per layer**: after a layer is added, the processes chosen next (effects and library too) act on **the
  layer's image** (shown as "Adding to the image of the layer '…'"; "To the whole image" switches back to processing
  the blended image). Processes can be dragged under a layer row in the history to put them in, or out again
* **Show / hide**: the eye icon in the history and in the layer list. A hidden layer is not blended, and the
  processes after it continue on the image before blending. While a process of a hidden layer is being adjusted,
  the layer is shown in the preview only
* **Blending**: the blend mode (Normal, Multiply, Screen, Overlay, Soft light, Hard light, **Darken, Lighten**, Add,
  Subtract, Difference, Divide, Color dodge, Color burn, Average, Luminosity, Color) and the opacity. They can be
  changed at any time in the layer's settings (pencil); "Before" is the image before blending, "After" the blended
  result. The image file can also be replaced there
* A file of a different size is fitted to the size of the image below. To a file of the same size as the original,
  the crop and rotation before the layer are applied as well
* While a process inside a layer is being adjusted, the screen shows the blended result (and so does the histogram)
* Deleting a layer deletes the processes inside it. Masks, crops and other layers do not go inside a layer (they
  stack from top to bottom)
* **Saving**: the image of an image-file layer is saved inside the AstroStudio file (`layers/…fits`), so it opens
  even after the original file has moved. Library sets store the file's location

#### Layer masks

Limit where a layer is blended (Lighten of stars on the sky only, another frame on the ground only, an enhanced
copy on the stars only …).

* Adding: choose the kind from the layer row in the history or the mask icon in the layer list (or "Layer mask" in
  the layer's settings): ellipse / radial gradient / rectangle / **linear gradient** / **brush** / star mask /
  brightness range (drawn on the image like masks). While a layer is selected in the history (processes are added
  to the layer), a mask chosen from "Masks" on the left also becomes the layer mask of that layer (masks cannot go
  inside a layer; "As a mask for the whole image" makes it an ordinary mask for processes on the blended image)
* While drawing, the screen shows the layer blended only on the masked (red) part ("Before" is the image before
  blending; the zoomed view too). "Set Layer Mask" confirms it
* Star masks and brightness ranges are made from **the layer's original image** (before the processes inside the
  layer; after debayering for layers of RAW files), e.g. to blend only the stars of an enhanced copy, or only the
  bright part of a meteor frame. As with ordinary masks, adding processes inside does not move the area, so the
  preview while adjusting and the applied result agree. Shapes, gradients and brushes are positioned relative to the
  whole image, so they stay in place for layers of files of other sizes
* While a process inside a layer is adjusted (and while the layer's settings are open or the layer is selected),
  "Show mask" in the display options shows the layer mask in red (display only)
* **Histogram inside the mask**: when there is a mask or layer mask (also while drawing), a small histogram of only
  the masked part is shown below the histogram on the right (feathered edges are counted with weights; the share of
  the image covered by the mask is shown too; R, G, B, luminance, log and peak follow the histogram above)
* A layer mask is listed in the history **right below its layer** ("Layer mask: brush"). Double-click or the pencil
  edits it (the brush strokes are kept; a long press on the pencil switches to another kind), the check turns it on
  or off (off: temporarily blended over the whole image), the trash can deletes it. The same is available from the
  right-click menu, "Layer mask" in the "Masks" list on the left and the mask icon in the layer list
* It combines with the opacity (mask 100% and opacity 50% give half). Saving and library sets include the mask
* "Add the Enabled Processes to the End of the Sequence" puts the same mask before the image blend (star and
  brightness masks are then made from the image below)

### Crop and rotate

* **Preview of the result**: the rotated and cropped image is shown in the settings and at the bottom right of the
  image ("Show the result at the bottom right"). It updates as soon as the frame or a slider moves (the adjustment
  window of the sequence shows it in the settings too)
* Drag inside the frame to move it, the corners and sides to resize, **outside the frame to rotate** (⇧ for 5°
  steps). A straightening slider, 90° rotations, horizontal and vertical flips
* Aspect ratio (free, original, 1:1, 4:3, 3:2, 16:9 and more); "Keep inside the image when rotated" (shrinks the
  frame automatically as it rotates)
* "Crop" applies it. Adjusting it again from the history shows the frame on the uncropped image. It is also
  available as a process of the sequence (the frame can be handled in the adjustment window too)

### Effects and library

* Effects: Vivid, Warm, Cool, High contrast, Soft, Monochrome, Sepia, Fade (film look), Dehaze (landscape), Crisp
  starry sky, Sunset / sunrise, Vignette. **They enter the history as separate processes**, so each can be adjusted
  again or deleted later
* Library: save the current processes (or the selected ones; masks with their processes) under a name and apply
  them to other images. Rename, delete, export to and import from files (.astroset). Stored in
  ~/Library/Application Support/AstroStudio/ProcessLibrary.json

### Saving and exporting

* **Save (AstroStudio format, .astrostudio)**: saves the original image together with the adjustments (processes,
  masks, layers, crop, brush strokes); opening it lets you adjust again. It is a plain (uncompressed) ZIP with
  `document.json` (the adjustments), `original.fits` (the original image, 32-bit float), `preview.jpg` (a reduced
  result) and, for image-file layers, `layers/<layer ID>.fits`
* **Export**: JPEG (quality), PNG (8/16-bit), TIFF (8/16-bit, 32-bit float), BMP, FITS (8/16/32-bit integer,
  32/64-bit float). TIFF and FITS can be "As shown" or "The values as they are (linear data)". The image can be
  reduced (long side in px)

### Combining files

"Combine files" in the adjustment screen, or added after "Load files" in the sequence.

| Process | Details |
|---|---|
| Lighten, darken, add and average | Lighten (star trails, fireworks), darken, add, average, weighted average (exposure time, noise, given weights) |
| Remove moving objects | Removes people, cars, airplanes, clouds … with the median (or an average without outliers) |
| Motion composite | Lays the moving parts of each file over the background (median) in turn (with a light-trail mode) |
| Focus stacking | Picks the file in focus at each place and combines them (with smooth transitions) |
| Super resolution (drizzle) | Drops many slightly shifted files onto a finer grid for a higher resolution. Bayer images are dropped per color (no debayering needed) |

* Alignment: none (fixed camera) / use the result of "Alignment (stars)" / find the translation automatically
  (landscapes, macro; sub-pixel accuracy)
* **Keeping the landscape out** (lighten, darken, add, average): with "Give the area to combine with a mask" on, a
  mask can be drawn on the first file (linear gradient = by default sky at the top and ground at the bottom;
  ellipse, rectangle, brush). A black-and-white image file can be given too. Outside the area the image is "The
  average of all files (less noise)" or "The reference file (the first one)", so car light trails and the movement
  of the landscape are not combined

### Step 5: Combination, arithmetic and repair

| Process | Details |
|---|---|
| Channel combination (RGB, LRGB, narrowband) | Makes a color image from monochrome images taken separately: RGB, LRGB (L replaces the luminance, with a given weight), narrowband (SHO = Hubble palette, HOO, HOS, HSO, a free mix). Aligns to the first image with stars (or a translation) and matches the backgrounds and brightness ranges. "Channel combination" in the adjustment screen; "Input" in the sequence |
| Snapshot | Saves the image at that point under a name (the image does not change). Used later by image blend and pixel math |
| Image blend | Lays a snapshot or an image file over the image with a blend mode: Normal, Multiply, Screen, Overlay, Soft light, Hard light, Darken / Lighten, Add, Subtract, Difference, Divide, Color dodge, Color burn, Average, Luminosity, Color. Opacity; inside a mask only |
| Pixel math | Computes pixels with an expression (one for all channels, or R, G, B separately): t r g b l s (another image) x y med mad mean, + - * / ^ comparisons && \|\| ? :, abs sqrt exp ln sin cos pow min max clamp mix iif mtf smoothstep and more. Errors in the expression are shown immediately |
| Smart repair | **Trace with the brush** over satellite and airplane trails, dust shadows, hot pixels, leftover stars …: they are filled following the surrounding brightness, with the same noise as the surroundings (⌥ to erase). Added inside a mask, it repairs the masked part |
| Pixel mapping | Makes a map of defective pixels (bright, dark) and defective columns from dark and flat images, map files or **clicks on the image**, and corrects them from the surrounding pixels of the same color (also on Bayer data). "Save the Map to a File…", "Show defective pixels in white (to check)" |

* Snapshots can be used inside the history of the adjustment screen (changing an earlier process later rebuilds the
  snapshot too)
* With smart repair and brush masks, on the vertical line that compares before and after (where the pointer becomes
  ↔), moving the line takes priority over repairing
* A RAW is shown in the camera's colors (as-shot white balance and camera color matrix) even before it is developed
  (display only; clipped highlights stay white; turn it off with "Camera colors" next to the display options to see
  the sensor's colors)
* Turning off "Show the repaired places (traced strokes)" in smart repair hides the red strokes so that only the
  result is visible

### Time-lapse (its own screen)

Menu "Time-lapse" → "Open the Time-lapse Window" (⌥⌘T). Makes a video from the photos in a folder.

| Part | Details |
|---|---|
| Folder | RAW (all makers), DNG, JPEG, TIFF, FITS, PNG, HEIC. When RAW and JPEG are mixed, RAW is used. Capture time, aperture, shutter speed and ISO are read and listed |
| Development | Black and white levels, as-shot white balance (**clipped highlights stay white**: saturated lights do not turn purple), debayering (RCD / bilinear / fast development depending on the resolution), the camera color matrix |
| Adjustments (recipe) | White balance (temperature, tint), exposure, contrast, **display tone** (linear → sRGB, smooth highlights), highlights, shadows, white, black, **curves**, clarity, dehaze, saturation, sharpening (defaults). Almost every image processing process can be added and reordered. Curves can be edited per keyframe too; between keyframes the curve shape changes smoothly |
| Keyframes | Adjusting a frame makes it a keyframe; the values of the frames between change smoothly (monotone cubic interpolation), linearly or held. Keyframe Wizard (even spacing, or positions with equal brightness changes), ◆ toggles, moving to the previous / next keyframe |
| Copying adjustments | Copies the adjustments of a keyframe (or the interpolated values of a frame) to **all keyframes** or **the selected keyframes** (also only before / only after). Per process and per item (the source values are shown). "Copy this process's values to all keyframes" in the process menu as well. ⌘Z undoes (⌥⌘C opens the sheet) |
| Brightness | Develops each frame reduced and measures its brightness (the average without stars and lights, for the whole image and 12×12 tiles), several frames at a time. **Holy Grail**: cancels the changes of shutter speed, aperture and ISO from the capture data. **Auto Transition**: corrects the exposure of the frames between keyframes automatically so that they connect the brightness finished at the keyframes (strength; damping of exposure changes 0–100%). **Deflicker**: removes flicker toward a smooth brightness curve (width, iterations, strength), and with **tiles** (1×1–12×12) the flicker of each tile too (the correction is a smoothly connected exposure map). **Visual deflicker**: evens out once more with the finished brightness measured in the video preview (including curves and other adjustments) |
| Applying | **Auto Transition** and **Deflicker** are applied to the photos with the "Apply (recompute)" button (toolbar and the "Brightness" tab). Changing a setting changes only the dotted line (computed result) in the graph and adds a ●. The applied corrections are used by the photo preview (HG, transition and deflicker amounts at the top left) and the export; the video preview shows them when rebuilt. "Remove" undoes it. Turning Holy Grail on or off takes effect at once |
| Thumbnails in the list | Small images at the left of the list. For RAW, **the JPEG the camera put in the file** (fast: the RAW is not developed; of several, the smallest one that is large enough), in the capture orientation; JPEG, TIFF and HEIC through ImageIO, FITS through the core. Made starting from the rows on screen and kept until the app quits. Shown or hidden from the list's right-click menu |
| List and graph | In the same colors: measured (gray), HG (orange), transition = Auto Transition (purple), deflicker (blue), result (green), keyframes (yellow). The upper graph is brightness, the lower one the correction (EV). Click or drag to select frames |
| Star trails | None / growing from the start / the last N frames only / fading tails. A mask keeps them off the landscape |
| Ground mask | "Ground mask" below the photo shows the whole photo; click on the ridge of the mountains to place points (drag to move, ⌥-click (Alt + click on Windows and Linux) to remove, "Remove" for all). Below the line (orange) is the ground: **star enhance** does not enhance stars there and **gradient removal** takes no background samples there and leaves the ground as it is (a soft edge). The line is on the photo, so it stays right when the area for the video changes. Saved in the project. The ground gets no **light trails** either |
| Output | MP4 (H.264, HEVC, **HEVC 10-bit**), MOV (HEVC, **HEVC 10-bit**, ProRes 422 / 422 HQ (10-bit), ProRes 4444 (12-bit)), numbered 16-bit TIFF, PNG, JPEG. Resolution HD, Full HD, 2K, 4K UHD, 4K DCI, 5K, 6K, 8K UHD, 8K DCI, the original pixel count or given; aspect ratio 16:9, 17:9, 1.85, 2:1, 21:9, 2.39, 3:2, 4:3, 5:4, 1:1, 4:5, 9:16 or as the photos. **The area for the video** (crop, tilt) is set with a frame on the photo. Frame rate 23.976–120 fps; the length from "frames per photo", "seconds of video" or "times real time"; crossfade or cut between photos; the range of photos to use; quality and bit rate |
| Preview | A histogram below the image (adjusted / unadjusted; in the video preview, of the frame shown). Photo: adjusted, side by side, unadjusted (development only). **Video preview**: all frames drawn small (480–1280), several at a time, and played (play, step, seek, loop); adjusted / unadjusted / side by side (drag the border) / next to each other. Changing a setting shows "Settings changed" |
| Project | Settings, keyframes and measured brightness are saved as .astrotl (JSON) |

* Automatic stretches change from frame to frame and flicker, so time-lapses use the fixed "Display tone"
  (converted to sRGB at the end even if it is not in the recipe)
* When the video needs half the pixels of the photos or fewer (e.g. Full HD from 24 MP photos), fast development is
  used automatically (2×2 superpixel, no demosaicing). The camera color matrix is applied after reduction (same
  result, less computation)
* The export crops to the video area and resizes to the video size before applying the recipe (nothing extra is
  kept when there is no rotation). Adjustments with a value of 0 (clarity 0 …) are skipped. The number of photos
  processed at once is decided by the cores (up to 8) and memory (estimated from the need of one photo, up to 35% of
  memory; on Windows and Linux, when the GPU develops, the CPU needs only the RAW file and its unpacked data, so a
  photo is estimated smaller and more are processed at once). For large RAW files unpacking (LibRaw, one thread per photo) takes longest, so unpacking several at once
  is faster
* **GPU (Metal)**: "Process with the GPU (Metal)" in the "Output" tab (on by default). One time-lapse photo is sent to
  the GPU as RAW and processed **without leaving the GPU** through black and white levels and white balance (clipped
  highlights stay white) → color interpolation (RCD, bilinear, fast development) → reduction → color matrix →
  exposure correction (including deflicker tiles) → crop and rotation → the recipe → video size → display tone;
  only the final video frame comes back. Adjustments done on the GPU: white balance (temperature),
  exposure / contrast, highlights / shadows / white / black, curves, saturation / vibrance, sharpening (unsharp),
  clarity, dehaze, star enhance (finding the stars on the CPU; when other photos wait for the GPU, all of it on the
  CPU and the GPU goes to them; a photo moved to the CPU does the rest of its adjustments there while other photos
  wait for the GPU), display tone. Other adjustments
  (levels and others) run on the CPU, only
  those, and the rest goes back to the GPU; meanwhile other photos use the GPU. As many photos
  are on the GPU at once as its memory holds (at most 3; what one needs is measured on the first photo of that size,
  which runs on the GPU alone). A photo that runs out of memory next to others is done again alone, and from then on
  fewer photos share the GPU. When even one does not fit, it is done on the CPU and the export report gives the
  number of photos done on the CPU because the GPU could not, and why. As the screen and other apps use the GPU's
  memory too, when one photo alone does not fit, it and the next 2 are done on the CPU, then the GPU is tried again;
  when it still does not fit, 4, 8, 16 and 32 photos are done on the CPU, and a photo that fits ends it (the GPU is
  never given up for good).
  Parts of the report done on the GPU for some photos and on the CPU for others also give the seconds of each
* The GPU computations are written once in gpu/GpuKernels.inc and used both by Metal and by the "reference device"
  (the same code run on the CPU in sequence). Tests check that the whole GPU processing on the reference device
  matches the CPU processing (difference below 3×10⁻⁶); the app first runs the same check on the real GPU (one small
  RAW with every adjustment) and falls back to the CPU automatically if it differs or fails (the state is shown).
  Debayering, blurs and reduction use the GPU in the Image Adjustment screen too
* After an export, the "Output" tab shows the time per photo (RAW reading, development, adjustments, finishing,
  writing) and a **breakdown** (waiting for the disk, reading the file (size of one photo and disk speed in MB/s),
  RAW unpacking, RAW conversion, black / white levels and WB, color interpolation, reduction, …, each recipe
  adjustment, receiving from the GPU, waiting for the GPU; each marked GPU or CPU). Video compression is
  AVFoundation (the Mac's media engine)
* A RAW is read whole in large chunks and unpacked in memory (unpacking runs in parallel; the number of files read
  from a disk at once is tried from 1 to 4 at the start of an export and the fastest is used: SSDs are often faster
  with several, HDDs with one). Since several photos are unpacked at once, on a slow disk (an external HDD …) the
  disk speed limits the export speed (MB/s in the breakdown)
* Export, video preview and brightness measurement develop several photos at once (the number is decided from the
  CPU cores and memory; RAW reading is one thread per photo, so more photos in parallel is faster). Star trails,
  crossfades and writing the video happen in order. The remaining time is shown and the work can be stopped
* **Adjustment anti-flicker** ("Brightness" tab): gradient removal (automatic), dehaze, auto stretch, background
  neutralization, color correction by stars and similar adjustments measure the whole image again for every photo
  (the background surface, the haze color, statistics). Stars, the Milky Way and clouds move and there is noise, so
  the measurements differ a little, and the video flickers even when the photos do not (a real case: RAW variation
  0.5% → exported video 1.1%, sky 3%, colors wobbling too). So these measurements are recorded per photo and
  averaged over the neighboring photos (31 by default) for the photo preview, the video preview and the export.
  **Measure every**: how often the photos are measured before an export (automatic = an eighth of the smoothing
  width, every 3rd photo for 31; every photo; every 2nd to 8th). The photos between take the values on the line
  between their neighbours before averaging, so with a wide smoothing the result looks the same and the measuring
  takes that fraction of the time.
  They are measured together with the brightness (from the same small development, so the RAW is not read again);
  photos that lack them are developed small and measured before the video preview or export. Each photo stores a
  fingerprint of its recipe, development and crop and the amount of its exposure correction, and photos whose
  adjustments changed, or whose exposure correction changed by 0.15 EV or more, are measured again. The adjustments
  concerned are listed under the recipe heading (the core decides by actually trying them on a small test image).
  Tests (synthetic: a light pollution gradient, a moving Milky Way, rotating stars, noise, ground): no adjustment
  2.3 mEV, measured per photo 19.8 mEV, smoothed 2.8 mEV. Processing on the GPU records the same measurements under
  the same names
* **10-bit video**: frames are computed in floating point and handed over without rounding to 8 bits. ProRes gets
  16-bit ARGB (`kCVPixelFormatType_64ARGB`), HEVC 10-bit (Main 10) gets BT.709 Y'CbCr 4:2:0 10-bit
  (`kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange`, converted in the core). Smooth twilight and sunset skies show
  less banding (tests: the same gradient in 64 steps instead of 21 with 8 bits). On Macs that cannot encode HEVC
  10-bit, the app suggests ProRes 422
* **When it stalls**: if no photo finishes for 20 seconds or more, the status line shows "which file, and where" it
  is stuck (waiting for the disk, reading the file, RAW unpacking, development, waiting for the GPU, processing on
  the GPU). If it is stuck reading, check for files in iCloud Drive that are not downloaded, an external disk that is
  asleep, or a network folder; if it is stuck on the GPU, try turning off "Process with the GPU (Metal)" under
  "Output". "Stop" during brightness measurement ends at once (frames in progress are discarded when they finish;
  what was measured is kept)
* File reading is ordered **per disk (volume)**: when reading from a network drive stalls, files on the SSD are read
  without waiting. On the same disk too, a read that does not return for 15 seconds or more is not waited for. "Stop"
  ends frames that are waiting for the disk or the GPU at once

### Moon and planets (its own screen)

Menu "Moon & Planets" → "Open the Moon & Planets Window" (⌥⌘P). Picks only the good frames of a video or a burst
of photos and stacks them (lucky imaging), then brings out the details with wavelets.

| Part | Details |
|---|---|
| What it opens | SER (8 / 16-bit, mono, Bayer, RGB, timestamps), uncompressed AVI (including OpenDML over 2 GB), MP4 and MOV (read through AVFoundation), bursts of images (FITS, TIFF, RAW …, select several or drop them) |
| The camera's mosaic | Videos from a color camera recorded as RAW (mono) become color when RGGB or the like is given |
| Quality | "Planet" (the whole disk is in the frame) / "Moon / Sun" (a pattern filling the frame). Measures the strength of the fine pattern of each frame relative to the coarse pattern (hardly affected by brightness or the strong limb). The graph below shows the quality of each frame (orange = frames to stack, dotted line = the threshold); click to show a frame |
| Stacking | The best N% (the count is shown). First the whole image is aligned to the average of the good frames (the reference), then at **alignment points** (boxes of 24–192 px on a grid, only where there is detail) the shifts caused by atmospheric seeing are measured, and each frame is warped by a smooth field of shifts and stacked. Per point, the frames sharp at that point can be chosen. Stacking onto a 1.5× or 2× finer grid (the same idea as drizzle), evening out thin clouds, automatic cropping to the area in every frame for the Moon and Sun |
| Finishing | **RGB shift correction** (atmospheric dispersion: the red and blue edges low in the sky are fixed by aligning each color), **wavelets** (gain and noise removal for layers of 1, 2, 4, 8, 16 and 32 px). Check with before / after / side by side. Both are also processes of image adjustment (category "Moon & Planets") |
| Display | **As is** (default: the brightness as captured, as a video player shows it) / **Brighter** (brightened without a curve so that the brightest part is white: for videos taken dark) / **Stretch** (for faint objects: planets clip to white). For the frames and the result; the data is not changed |
| Result | Save as 16-bit TIFF or FITS (32-bit), or continue with "Open in Image Adjustment" (shown with the same brightness) |

* Tests (synthetic Jupiter and lunar surface with known blur, shifts, warping and noise): correlation of the quality
  ranking with the blur ranking 0.999; the error of the stacked image 1/2–1/4 or less of the best single frame, and
  smaller still with alignment points. Also checked on a real lunar video (MP4)
* MP4 and MOV lose detail to compression, so SER or uncompressed AVI is recommended for capture

### Live stacking (its own screen)

Menu "Capture" → "Open Live Stack" (⌥⌘L). Like SharpCap's live stacking, frames are stacked one after another and
an image with less and less noise is shown. Works both **with a camera** (choose a connected camera from the list
to capture, save and stack) and by **watching a folder** (where capture software such as SharpCap, NINA, APT or
ASIAIR saves).

| Part | Details |
|---|---|
| Folder | Looks for new files (FITS, TIFF, RAW) every second and stacks them **once their size has not changed for 1.5 seconds** (writing has finished). Optionally stacks the files already there and watches subfolders. Dropped files are stacked too |
| Controls | Start / stop, pause (frames arriving meanwhile wait and are stacked on resume), reset (the next frame becomes the new reference) |
| Per frame | Dark and flat (masters) → hot pixel removal → color interpolation (RCD) → star detection → alignment to the stars of the first frame (**rotation too**: field rotation of alt-az mounts) → matching the sky brightness → stacking |
| Rejected frames | Too few stars (below 40% of the reference: clouds, dew), blurred stars (FWHM over 1.6× the reference: wind, focus), cannot be aligned. The reason is listed |
| Combining | Average, or from the fifth frame on **rejection of outlying values** (κ 2.5: satellites, airplanes and cosmic rays disappear) |
| Display | Stacked image / last frame (double-click the list for any frame), automatic stretch (per channel / keep colors / linear) and display adjustments (below), histogram, a graph of FWHM and star count per frame, stacked and rejected counts, total exposure, elapsed time |
| Saving | FITS and TIFF (the stacked data as is), PNG and JPEG (as shown). On stop, FITS is saved automatically to the "LiveStack" folder. "Open in Image Adjustment" |

#### Capturing with a camera

| Part | Details |
|---|---|
| Camera | **ZWO ASI** (put `libASICamera2.dylib` of ZWO's ASI Camera SDK in `/usr/local/lib` or similar, or give its location; on Apple silicon `tools/install_zwo_sdk.sh` installs it; on Windows put the SDK's `lib\x64\ASICamera2.dll` next to `AstroStudio.exe` (unzip the SDK into [`ThirdParty/ZWO`](../../ThirdParty/ZWO/README.md) and each build copies it) and install ZWO's ASI camera driver), **Player One** (Mac: `tools/install_camera_sdks.sh`; Windows: put the SDK's `lib\x64\PlayerOneCamera.dll` next to `AstroStudio.exe` (unzip the SDK into [`ThirdParty/PlayerOne`](../../ThirdParty/PlayerOne/README.md) and each build copies it) and install Player One's camera driver; on Linux put `libPlayerOneCamera.so` in `/usr/local/lib`), **QHY and PoleMaster** (`qhyccd.dll` / `libqhyccd`), **SVBONY** (`SVBCameraSDK.dll` / `libSVBCameraSDK`), **ToupTek and its brands** (`toupcam`, `altaircam`, `ogmacam`, `nncam` …): put the 64-bit library of the maker's SDK next to `AstroStudio.exe`, or choose its folder in "Connection settings" (on a Mac `tools/install_camera_sdks.sh` installs those of ZWO, Player One, QHY and SVBONY; the camera's USB driver is needed too), **ASCOM** (Windows: with the ASCOM Platform and the camera's ASCOM driver installed it is in the list; "Driver settings…" opens the driver's window. The driver must be able to run in 64 bit; use a 32-bit one through ASCOM Remote with Alpaca), **ASCOM Alpaca** (network: switched on in "Connection settings"; if nothing is found, enter the host and port 11111), **INDI** (CCDs of indiserver, KStars/Ekos, StellarMate, Astroberry; Canon, Nikon and Sony cameras through INDI's gPhoto driver), **simulator** (a polar camera and a color deep-sky camera, for practice and tests). ↻ searches again; "Connect" |
| Settings | Exposure time (seconds, with a menu of common values) and what the camera has: gain, offset (black level), ISO, binning, cooling (target temperature, cooler power; the sensor temperature updates every 5 seconds), USB bandwidth, heater. Gain, offset and cooling can be changed while capturing (from the next frame) |
| Capture | "Start capture" takes one frame at a time, **saves it as FITS (16-bit)** (destination / target_date-time / Light_0001.fits …, with OBJECT, exposure, gain, OFFSET, ISO, pixel size, site SITELAT / SITELONG and date in the FITS header) and then stacks it. The next exposure runs while stacking (up to 2 frames wait if it falls behind). Stop after a number of frames, pause, reset. Stacking without saving is possible too |
| Masters | Captures **darks** (at the current exposure), **flats** (exposure found automatically for about 45% brightness) and **bias** (the shortest exposure) with the camera, makes masters by averaging without outliers, saves them to the "Masters" folder and uses them right away. The bias is subtracted from the flats |
| Connection settings | INDI host and port (7624), ASCOM Alpaca host (empty: found automatically; on iPhone and iPad enter the PC's IP address) and port (11111), location of the ZWO, Player One and other SDKs |

Connecting a digital camera directly over USB (ImageCaptureCore) is not implemented yet. Use INDI (gPhoto), or
watch the folder of the maker's tethering software (Nikon NX Tether, Sony Imaging Edge, EOS Utility) with "Watch a
folder". ZWO and Player One support was written without a camera: the calls follow ASICamera2.h and PlayerOneCamera.h, but it has not been tried with
real hardware yet.

#### Display adjustments

"Display adjustments" on the right change **only how the stacked image looks** (the stacked data and FITS / TIFF
saving are unchanged; PNG and JPEG are saved as shown).

* **Black, mid, white**: "Auto" decides them from the stacked image (following as frames are added); moving a
  slider switches to manual
* **RGB separately**: color balance with black (added), mid (factor) and white (factor) per color
* **Curves** (RGB, R, G, B; edited as in image adjustment, with the histogram of the displayed image)
* The settings are kept for the next time

* Tests (synthetic: rotation, shifts, darks, flats, satellites, clouds, wind, changing sky brightness): position
  error within 0.15 px and rotation within 0.02°; the error of 14 frames is 0.24× that of one (theory
  1/√14 = 0.27); satellites disappear; cloudy, windy and starless images are rejected with a reason. Resetting while
  processing does not break anything (checked with ASan). One 24 MP Bayer frame: about 2.6 s on 2 cores (much less
  on a Mac)

### Polar alignment (its own screen)

Menu "Capture" → "Open Polar Alignment" (⌥⌘A). Left: observing site and camera (the same as in
live stacking); middle: the camera image (with the solved stars, the celestial pole, the RA axis and the target
drawn over it, ×2 to ×8 zoom); right: the method.

| Method | Details |
|---|---|
| **Rotation** (polar camera) | Computes where the camera points from the star patterns around the pole (plate solving) → rotate the RA axis by 60–90° → from 2 images, **the center of rotation = the RA axis** in pixels → then for each frame, the offset between where the axis points and the target (the celestial pole) is shown split into **altitude and azimuth** (numbers, directions such as "lower / east", a diagram of the error and its history; target ◎ and axis + on the image). The same idea as SharpCap. The axis position is saved per camera, and "Use the saved axis" aligns without rotating next time |
| **Polar scope** (hour angle of Polaris) | Shows the hour angle of Polaris (σ Octantis in the southern hemisphere) at the current time and place, its distance from the pole, and its position on the scale (clock face) of a polar scope. Inverted or upright view |
| **Drift** (camera on the main telescope) | Also where the pole cannot be seen. Pick a star → stop tracking to find north, south, east, west and the pixel angle from the direction of drift → track and measure the rate of declination drift (″/min) → a star on the meridian gives the azimuth error, a star in the east or west the altitude error (keeping both computes them together). The share added by refraction for low stars is subtracted |

* **Observing sites**: name, latitude, longitude, elevation and notes are saved and can be chosen ("Edit…": click on
  the map, search for place names and addresses, or type 35°40′52″ and the like). Polar alignment, SITELAT /
  SITELONG in FITS and the simulator use this site
  - On Windows and Linux the map is [GSI Tiles](https://maps.gsi.go.jp/development/ichiran.html) (Geospatial
    Information Authority of Japan: standard, pale and photo maps; outside Japan a smaller scale is enlarged) and the
    search is GSI's place name and address search, for places in Japan (coordinates such as "35.36, 138.73" work
    too). Wheel to zoom, drag to pan. The map images are kept on the computer and not loaded again
* **Refraction**: on (default) aligns the mount's axis to the true celestial pole, off to the apparent pole (like a
  polar scope aligned to where Polaris appears). The difference is the refraction at the pole's altitude (about 1.4′
  at latitude 35°)
* Star catalog: 6,693 Hipparcos stars poleward of declination ±70° down to magnitude 10.5 (from stars.14.json of
  d3-celestial; BSD 3-Clause, © 2015 Olaf Frohn). Positions are apparent places of the date (precession, nutation,
  annual aberration). Suited to polar cameras with fields of about 3–20° (2° works too near the pole)
* Simulator (polar camera): the real star patterns, refraction, an offset RA axis, tracking, clouds, noise.
  "(Test) Polar axis altitude / azimuth error" stands in for the mount's screws, for practice
* Tests: solved in 3 ms without knowing the field of view (205 stars, error 0.25 px); RA axis position error 0.2 px;
  altitude and azimuth error 0.1–0.3′ (southern hemisphere too); mirrored images, fields of 2°–24°, the pole outside
  the image; no false solutions on fields far from the pole or on dark frames; drift rate (0.3% from theory)


## Phones and tablets (Android, iPhone, iPad)

An iPhone or iPad has all the screens of the Mac (Image Processing, Image Adjustment, Time-lapse, Moon & Planets, Live
Stack, Polar Alignment). Android has all screens of Windows and Linux too.

### iPhone and iPad

The same SwiftUI app as on the Mac (the same sources), with the screens and the controls of the Mac.

* **Photos, the history, the histogram (iPhone)**: "Add…" and "Open" offer "From the Files app" and "From Photos" (Open
  in Image Adjustment also has "Open from Photos…"). Pictures from Photos are copied into the app's folder (Photos): a RAW
  (camera RAW, ProRAW), JPEG or PNG as its original file; HEIC and others as TIFF (16-bit when the picture has more,
  turned upright). The three parts of Processing (flow, settings, preview) also change with a sideways flick. While a function is open in Image Adjustment, the
  "Settings | History" switch at the top shows the history to see and select applied processes (the adjustment stays).
  The histogram can be put away by its heading (on the Mac too)
* **Memory**: an app on an iPhone or iPad is stopped beyond its share of the memory (about 2 GB on a 4 GB iPhone). The
  GPU is used only where the app may use 3 GB or more (its working memory counts in the share); when the share runs
  short, large working blocks go to files in the app's temporary folder (disk as memory: slower, the work goes on);
  failing that, the step stops with "out of memory" instead of the app being stopped. Every line of the operation log
  shows the memory used and left
* **Installing**: after `tools/build_libraw.sh --ios`, write `ASTRO_IOS_TEAM = (your Team ID)` in
  `Config/AstroStudio.local.xcconfig`, choose the scheme "AstroStudio iOS" in Xcode ("AstroStudio" is the Mac's) and run
  it on the device ([developer notes](DEVELOPMENT.md#iphone-and-ipad-swiftui))
* **Screens**: the tabs at the bottom switch between Image Processing, Image Adjustment, Time-lapse, Moon & Planets, Live
  Stack and Polar Alignment (the windows of the Mac; on an iPhone the fifth and later are under "More"). An iPad has the layout of the Mac (Image Processing: flow | settings | preview; Image Adjustment: rail |
  panel | image | histogram and history). An iPhone arranges the same parts for its screen: Image Processing switches
  with Processing flow, Settings and Preview at the top (choosing a box opens its settings, a run shows the preview
  and the log); Image Adjustment has, upright, the image above and the rail with the panel below (the histogram and
  the history when nothing is chosen), and held across the rail, the panel and the image side by side. The
  adjustment window of a step opens over the whole screen; "Close" goes back
* **Time-lapse, Moon & Planets, Live Stack, Polar Alignment**: an iPad held across shows the three columns of the Mac
  (two for Moon & Planets). Upright, the left column stays and the others are switched with the buttons at the top; an
  iPhone shows one column at a time, switched with the buttons or a sideways flick (Time-lapse: photos | preview |
  settings; Moon & Planets: settings | image; Live Stack: settings | image | frames; Polar Alignment: camera | image |
  method; a capture, watching a folder or opening a video goes to the image). On an iPhone the photos of a time-lapse
  are listed in two lines each (number, file, time; exposure, measured, result)
  * **Cameras**: an iPhone or iPad cannot use USB cameras (ZWO …) directly. Connect over Wi-Fi to an INDI server (a
    Raspberry Pi with StellarMate, Astroberry …; host and port in Live Stack's connection settings; allow the local
    network the first time), or practise with the simulator. To watch the folder of a capture program, choose a folder
    the Files app shows (iCloud Drive, external storage, a file server (SMB) …)
  * **Where things go**: frames and masters go to Captures in the app's folder unless a folder is chosen; time-lapse
    exports to Timelapse (numbered pictures in a folder of their own). After a video is written the share sheet offers
    "Save Video" (to Photos) and "Save to Files". ProRes cannot be written (choose HEVC or H.264)
  * **From Photos**: "Folder…" of Time-lapse can take photos chosen in Photos (copied to Photos/Photos_(date) in the
    app's folder; an SD card in a card reader: "Choose a Folder in the Files App"). "Open…" of Moon & Planets can take a
    video from Photos (a MOV taken through the telescope …)
  * The screen stays on during a capture, a live stack, polar alignment and a time-lapse export. Switching to another
    app or locking the screen makes iOS stop the app's work (it goes on when you come back; a frame being exposed may be
    taken again)
  * How many photos of a time-lapse are worked on at once follows the memory the app has left (one at a time with large
    RAWs on a 4 GB iPhone)
* **Touch**: one finger moves, two fingers zoom, a double tap switches between 100% and the whole image, a tap shows
  the values of the pixel. The white divider of the comparison is dragged with a finger; the brush and the shapes of
  masks and the crop frame work with a finger as with the Mac's mouse (while the brush is used, move with two
  fingers). With a trackpad or mouse on an iPad the values follow the pointer
* **Files**: "Add…" and "Open" show the Files app (iCloud Drive, On My iPhone, external storage, other apps). Several
  lights … can be chosen at once, and "Add Folder…" adds the images of a folder. The files chosen are read where they
  are (not copied) and can be read again at the next start (the files kept in the processing flow)
* **Saving and exporting**: saved in the app's folder, then "Save to Files" lets you choose the place (closing it
  keeps the file in the app's folder: Files app, "On My iPhone" / "On My iPad" → AstroStudio). **Save** of an
  AstroStudio file opened from the Files app writes over that file
* **Outputs of Image Processing**: Processing in the app's folder (the output folder cannot be chosen). Files of the
  same name are numbered even with "Ask before running"
* Language and operation log: "…" at the top right of the processing flow (instead of the Mac's menu bar). The GPU
  (Metal) is used as on the Mac
* Memory: an iPhone or iPad gives the app less memory than a Mac, so the automatic memory limit is half of what the
  app may use. Stacking many large images can run out of memory (use fewer lights or a smaller memory limit)

### Android

The same Qt interface as on Windows and Linux.

* **Installing**: the APK of the GitHub Actions artifact **AstroStudio-android-arm64** (signed for testing; allow
  apps from unknown sources in the settings of the device; 64-bit ARM devices)
* **Screens**: on phones (and tablets upright) Image Processing switches with the tabs Processing Flow, Settings and Preview at
  the top (choosing a step opens its settings, a run shows the preview and the log; "▶ Run" at the top right). Image
  Adjustment has the image above and the rail with the panel below; when nothing is chosen, the
  history is shown (the clock at the top of the rail is "History"). Held across, the rail, the panel and the image
  are side by side. The screens are the tabs at the bottom (across: at the top); saving the processing flow, the
  language and the appearance are behind "…" at the top right. A tablet held across has the layout of a computer.
  Moon & Planets, Time-lapse, Live Stack and Polar Alignment have the picture above and the settings below: drag the
  line between them to change the size, "∧" folds the picture.
  In Image Adjustment a tap on "Histogram" below the image shows or hides it, and the eye button at the lower left
  of the image shows or hides the mask, the result of the crop and the strokes of a repair
* **Sliders**: the value changes only after a clearly sideways move (scrolling over a slider changes nothing); a double
  tap sets the default
* **Smart repair, the brush of masks**: one finger paints, two fingers zoom and move
* **Touch**: one finger moves, two fingers zoom, a double tap switches between 100% and the whole image, a tap shows
  the values of the pixel. The back button goes back: the tabs of Image Processing, the panel of Image Adjustment,
  the first screen
* **Opening files**: "Add…" and "Open" use the system's picker (the device, SD cards, Google Drive …; "Add Folder…"
  adds the images of a folder). Files of formats that are not supported can be chosen too, but are left out when
  they are read. Only apps that can give a folder are listed for folders (a rule of Android): when Dropbox,
  OneDrive … are missing there, choose several files with "Add…", or a folder downloaded to the device
* **Importing**: a document of another app is first copied into the app (its name and the amount, "12 MB / 850 MB", are shown; "Cancel" stops it). The copies stay
  while they are used; the ones taken out of the processing flow go at the next start. The free space needed is the
  size of the file plus 64 MB
* **Saving and exporting**: the system's dialog to choose the place. **Save** of an AstroStudio file writes over the
  file opened
* **Outputs of Image Processing**: saved in Processing in the app's folder (the output folder cannot be chosen); on a
  computer connected with USB: Android/data/io.github.fukute.astrostudio/files/Documents. Results can be exported
  with "Open in Image Adjustment"
* **Time-lapse**: all photos of the folder are copied into the app first (free space: their size plus 512 MB; the copies
  go when another folder is opened). The export makes MP4 (H.264, HEVC, with the video encoder of the device) and
  numbered images. A video goes where you choose, numbered images into a new folder in the app's folder. The screen
  stays on during an export
* **Cameras of Live Stack and Polar Alignment**: USB cameras (ZWO, Player One …) cannot be used directly. Use an INDI
  server over Wi-Fi, a watched folder or the simulator. Frames and masters are saved in the app's folder
* Memory: stacking many large images can run out of memory ("Not enough memory" is shown). Use fewer lights or a
  smaller memory limit in Image Processing


## Operation log

Help → **Show Operation Log** (in the Finder) / **Open Operation Log**. `~/Library/Logs/AstroStudio/operations.log`
records, one line each with the time: starts (version, macOS, CPU, memory), opened files and folders, processes
added, changed, deleted, enabled or disabled (the history of image adjustment, time-lapse adjustments and
keyframes), apply and cancel, start, end and stop of measurement, video preview and export, status messages and
errors, the GPU state, and the frames in progress when processing stalls (file, where, how many seconds). Values
that change continuously, like sliders, and progress are written once, as the settled value. At about 2 MB the log
moves to `operations.1.log` (only the previous one is kept). When something goes wrong, please send this file (it
contains the locations and names of files).

The **report of each time-lapse export** (processing speed) is kept in a log: on the Mac in the operation log above,
on Windows and Linux in a log of the export reports, `timelapse.log` (Windows: `%LOCALAPPDATA%\AstroStudio\AstroStudio\logs`,
Linux: `~/.local/share/AstroStudio/AstroStudio/logs`; at about 1 MB it moves to `timelapse.1.log`). **Copy Report**
under processing speed in Output copies it to the clipboard together with the computer (OS, CPU, memory, GPU), the
sizes of the photos and the video, the photos processed at a time and the list of adjustments; the report also gives the
free memory during the export (at the start and at its lowest) and the most memory this app used. **Open Log Folder**
(Mac: **Show Operation Log**) opens where the log is. The text of the report can also be selected and copied.


## Known limitations

* Fujifilm X-Trans, Foveon and four-color CFAs are not supported
* Automatic optimization of the dark scale and bad column correction are not implemented
* iPhone, iPad and Android cannot use USB cameras (INDI, ASCOM Alpaca, the simulator)
* On Windows and Linux the search of observing sites finds places in Japan only (worldwide on the Mac). Time-lapse
  video: on Windows MP4
  (H.264, HEVC) is made with Windows itself; MOV and ProRes need ffmpeg (`ffmpeg.exe` on the PATH or next to
  AstroStudio.exe). On Linux video is made with ffmpeg (image sequences need nothing). The GPU is used through OpenCL
