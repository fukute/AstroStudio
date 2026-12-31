/*
 * AstroStudio core - C API
 *
 * Plain C interface over the C++ processing core. Used by the SwiftUI app
 * (macOS) and intended to be used unchanged by the Windows (Visual Studio)
 * front end. All strings are UTF-8.
 *
 * Buffer convention: functions that return text take (char* buf, int len)
 * and return the size needed including the terminating NUL (or -1 on
 * error). Call once with buf = NULL to query the size.
 *
 * Threading: a pipeline must not be modified or queried while
 * as_pipeline_run() is executing on another thread.
 */
#ifndef ASTRO_CORE_H
#define ASTRO_CORE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32) && defined(ASTRO_CORE_DLL)
#  ifdef ASTRO_CORE_BUILD
#    define AS_API __declspec(dllexport)
#  else
#    define AS_API __declspec(dllimport)
#  endif
#else
#  define AS_API
#endif

typedef struct ASPipeline ASPipeline;
typedef struct ASImage ASImage;

/* ---- enums (passed as int) ------------------------------------------- */
enum { AS_CFA_NONE = 0, AS_CFA_RGGB = 1, AS_CFA_BGGR = 2, AS_CFA_GRBG = 3, AS_CFA_GBRG = 4 };
enum { AS_KIND_CONTEXT = 0, AS_KIND_TRANSFORM = 1 };
enum {
    AS_PARAM_BOOL = 0, AS_PARAM_INT = 1, AS_PARAM_FLOAT = 2, AS_PARAM_ENUM = 3,
    AS_PARAM_STRING = 4, AS_PARAM_DIRECTORY = 5, AS_PARAM_FILE = 6, AS_PARAM_FILELIST = 7
};
/* frame roles / preview targets */
enum {
    AS_ROLE_LIGHT = 0, AS_ROLE_DARK = 1, AS_ROLE_FLAT = 2, AS_ROLE_BIAS = 3, AS_ROLE_DARKFLAT = 4,
    AS_TARGET_RESULT = 5
};
enum { AS_PREVIEW_MOSAIC = 0, AS_PREVIEW_COLOR = 1 };
/* AUTOMATIC: linear data is stretched (linked), already stretched data is shown as it is (= as saved) */
enum { AS_STRETCH_AUTO = 0, AS_STRETCH_AUTO_LINKED = 1, AS_STRETCH_LINEAR = 2, AS_STRETCH_AUTOMATIC = 3, AS_STRETCH_CAMERA = 4 };
enum { AS_LOG_INFO = 0, AS_LOG_WARNING = 1, AS_LOG_ERROR = 2 };
enum { AS_RUN_OK = 0, AS_RUN_CANCELLED = 1, AS_RUN_ERROR = -1 };

/* return non-zero to request cancellation */
typedef int (*ASProgressCallback)(void* user, double fraction, const char* message);
typedef void (*ASLogCallback)(void* user, int level, const char* message);

/* ---- library ---------------------------------------------------------- */
AS_API const char* as_version(void);

/* Language of the texts the core makes (messages, names and labels of the processes): "ja" (default) or "en".
 * Set it first, before anything else: texts made before keep their language. 1 = a known language. */
AS_API int as_set_language(const char* code);
AS_API const char* as_language(void);
/* a text of the core in the current language (for texts that are also keys, such as the categories of
 * as_component_category, which stay Japanese); the text itself when there is nothing to change */
AS_API const char* as_translate(const char* text);
AS_API int as_has_raw_support(void);
/* comma separated lower-case extensions, e.g. "fits,fit,fts,dng,cr2,..." */
AS_API const char* as_supported_extensions(void);
AS_API int as_physical_memory_mb(void);
AS_API int as_auto_memory_budget_mb(void);
/* memory that work can use now (free memory, within the process's limits), in MB */
AS_API int as_memory_for_work_mb(void);
/* memory this app uses now (the system's count: on iPhone / iPad what its share is measured against), in MB */
AS_API int as_process_memory_mb(void);
/* memory the GPU holds for this app now (Metal), in MB (0: none or not known) */
AS_API int as_gpu_memory_mb(void);
/* iPhone / iPad: large blocks backed by temporary files now (the memory share was short), in MB */
AS_API int as_file_backed_mb(void);
/* address space used and available to this process, in MB (0: not known) */
AS_API int as_address_space_mb(int* total);
/* 1 when the last as_component_apply_masked / as_component_make_mask of this thread failed for lack of memory */
AS_API int as_last_out_of_memory(void);

/* ---- component registry ---------------------------------------------- */
typedef struct {
    const char* key;
    const char* label;
    const char* description;
    int type;               /* AS_PARAM_* */
    const char* defaultValue;
    double minValue;
    double maxValue;        /* min == max : unbounded */
    int optionCount;        /* AS_PARAM_ENUM */
} ASParamSpec;

AS_API int as_component_count(void);
AS_API const char* as_component_id(int index);
AS_API const char* as_component_name(const char* componentId);
AS_API const char* as_component_category(const char* componentId); /* Japanese (a key): show as_translate() of it */
AS_API const char* as_component_description(const char* componentId);
AS_API int as_component_kind(const char* componentId);
AS_API int as_component_param_count(const char* componentId);
AS_API int as_component_param(const char* componentId, int index, ASParamSpec* out);
/* returns option value; *label receives the display label */
AS_API const char* as_component_param_option(const char* componentId, int paramIndex, int optionIndex,
                                             const char** label);

/* ---- images ------------------------------------------------------------ */
typedef struct {
    int width, height, channels;
    int cfa;                 /* AS_CFA_* */
    double exposure, iso, gain, temperature;  /* gain/temperature: NaN if unknown */
    int stackCount;
    char format[8];          /* FITS / RAW / DNG */
    char camera[64];
    char dateObs[32];
    char filter[32];
} ASImageInfo;

typedef struct {
    int groups;              /* 3 for Bayer (R,G,B) or number of planes */
    double mean[3], median[3], stddev[3], mad[3], min[3], max[3];
} ASStats;

AS_API int as_image_read_header(const char* path, ASImageInfo* info, char* err, int errLen); /* 1 = ok */
AS_API ASImage* as_image_load(const char* path, char* err, int errLen);
AS_API void as_image_free(ASImage* image);
AS_API void as_image_get_info(const ASImage* image, ASImageInfo* info);
AS_API int as_image_stats(const ASImage* image, ASStats* stats);
AS_API float as_image_pixel(const ASImage* image, int x, int y, int channel);
AS_API int as_image_preview_size(const ASImage* image, int maxDim, int colorMode, int* width, int* height);
/* rgba: width*height*4 bytes, size from as_image_preview_size */
AS_API int as_image_render_preview(const ASImage* image, int maxDim, int colorMode, int stretchMode,
                                   uint8_t* rgba, int width, int height);
AS_API int as_image_save_fits(const ASImage* image, const char* path, int bitpix, char* err, int errLen);

/* ---- zoomable viewers --------------------------------------------------
   The display stretch is computed once per image and used for the overview and for every
   zoomed region, so they look the same. Coordinates are image pixels (doubles). */
typedef struct {
    double c0[3], scale[3], mid[3];
    int linear;
    /* 1: a camera RAW shown the way the camera / Preview / Photos show it (from the image's own black and
       saturation levels; c0, scale and mid are not used) — AS_STRETCH_AUTOMATIC gives it for a single RAW */
    int camera;
} ASDisplayStretch;
AS_API int as_image_display_stretch(const ASImage* image, int colorMode, int stretchMode, ASDisplayStretch* out);
/* 1 if the image has been stretched (tone curve, levels midtone, auto stretch, digital development) */
AS_API int as_image_is_display_referred(const ASImage* image);
/* renders image region (x, y, w, h) into outW x outH RGBA (downscale = average, upscale = pixels) */
AS_API int as_image_render_region(const ASImage* image, int colorMode, const ASDisplayStretch* stretch, double x,
                                  double y, double w, double h, int outW, int outH, uint8_t* rgba);
/* 8-bit gray rendering of a mask (1 plane, 0..1) region: out[outW * outH] */
AS_API int as_mask_render_region(const ASImage* mask, double x, double y, double w, double h, int outW, int outH,
                                 uint8_t* gray);
/* translucent colored overlay of a mask region: premultiplied RGBA (alpha = mask * opacity) */
AS_API int as_mask_render_overlay(const ASImage* mask, double x, double y, double w, double h, int outW, int outH,
                                  int red, int green, int blue, double opacity, uint8_t* rgba);
/* ---- image workspace ----------------------------------------------------- */
/* downscaled copy for previews (longer side <= maxDim; Bayer images stay Bayer) */
AS_API ASImage* as_image_preview(const ASImage* image, int maxDim);
/* full-resolution crop for a detail preview: x, y, w, h are adjusted (Bayer: even) and returned;
   global statistics come from `stats` (the downscaled whole image), the position is recorded */
AS_API ASImage* as_image_detail_region(const ASImage* full, const ASImage* stats, int* x, int* y, int* w, int* h);
/* TIFF: bits 8 / 16 / 32 (32 = float, values as they are). stretch: 0 = values as they are,
   1 = automatic (stretch linear images, keep stretched ones), 2 = always stretch */
AS_API int as_image_save_tiff(const ASImage* image, const char* path, int bits, int stretch, char* err, int errLen);

/* FITS export: bitpix 8 / 16 / 32 (unsigned integers) / -32 / -64 (float); stretch as for TIFF */
AS_API int as_image_export_fits(const ASImage* image, const char* path, int bitpix, int stretch, char* err, int errLen);

/* AstroStudio document (.astrostudio, a stored ZIP): document.json + original.fits (+ preview.jpg) */
AS_API int as_document_save(const char* path, const char* json, const ASImage* original, const uint8_t* previewJpeg,
                            int previewLen, char* err, int errLen);
/* returns the original image; *jsonOut receives the document text (free with as_string_free) */
AS_API ASImage* as_document_load(const char* path, char** jsonOut, char* err, int errLen);
/* the same with further images (the layers of the workspace) stored as `names[k]` (e.g.
   "layers/<id>.fits"); read one back with as_document_load_image */
AS_API int as_document_save_with_images(const char* path, const char* json, const ASImage* original,
                                        const char* const* names, const ASImage* const* images, int count,
                                        const uint8_t* previewJpeg, int previewLen, char* err, int errLen);
AS_API ASImage* as_document_load_image(const char* path, const char* name, char* err, int errLen);

/* below blended with above (mode: normal, lighten, darken, screen, multiply, add, subtract, difference,
   overlay, softlight, hardlight, divide, dodge, burn, average, luminosity, color; opacity 0..1). above
   covers below exactly (scaled to its size when it differs; also for crops such as detail tiles).
   New image (as_image_free). */
AS_API ASImage* as_image_blend(const ASImage* below, const ASImage* above, const char* mode, double opacity,
                               char* err, int errLen);
/* the same, only where mask (one plane 0..1, in the pixels of above: a layer mask) is set */
AS_API ASImage* as_image_blend_masked(const ASImage* below, const ASImage* above, const char* mode, double opacity,
                                      const ASImage* mask, char* err, int errLen);
AS_API void as_string_free(char* s);

/* スナップショット: named images used by イメージブレンド / ピクセル演算 (source = snapshot).
   The image is shared (not copied); passing NULL removes the name. */
AS_API void as_snapshot_set(const char* name, const ASImage* image);
AS_API void as_snapshot_clear(void);

/* checks a pixel math expression: 1 = valid, 0 = error (message in err) */
AS_API int as_pixelmath_check(const char* expression, char* err, int errLen);

/* ピクセルマッピング: builds the map of the parameters of "repair.pixelmap" (dark / flat / map file /
   points) and writes it as a text file. Returns the number of entries, -1 on errors. */
AS_API int as_pixelmap_save(const char* paramsJson, const char* path, char* err, int errLen);

/* RAW that is not white balanced yet is shown with the white balance of the camera (on by default;
   only the display, the data is unchanged) */
AS_API void as_preview_set_camera_wb(int on);
/* 1: this image is shown with the camera white balance */
AS_API int as_image_display_camera_wb(const ASImage* image);

/* ---- GPU (Metal on macOS) ----------------------------------------------------------------------
   RCD colour development, Gaussian blurs and resampling on the GPU when it is on. The GPU is used
   only after a self test on the device gave the same results as the CPU. */
AS_API int as_gpu_available(void);
AS_API void as_gpu_set_enabled(int on);
AS_API int as_gpu_enabled(void);           /* on, available and self test passed */
/* device and self test result, or why the GPU is not used (UTF-8, free with as_string_free) */
AS_API char* as_gpu_status(void);
/* time-lapse frames in progress, one per line: file \t stage \t seconds in the stage \t seconds of the frame
   (stage: disk = waiting for its turn at the disk, read, decode, develop, gpu-wait, gpu);
   free with as_string_free */
AS_API char* as_activity_lines(void);
/* 中止: the time-lapse frames now in progress give up where they wait (their turn at the disk or the
   GPU; as_tl_render then fails with "中止しました"); frames started afterwards are not affected */
AS_API void as_cancel_waiting_frames(void);

/* the preview the camera stored in a RAW file (fast; for lists). *data: JPEG bytes (*isJpeg = 1) or 8 bit
   RGB of *width x *height; free with as_bytes_free. *flip: LibRaw orientation (0, 3 = 180°, 5 = 90° ccw,
   6 = 90° cw; the embedded JPEG is usually stored unrotated). minSize: of several previews the smallest
   with at least this long side. Returns 1 on success. */
AS_API int as_raw_thumbnail(const char* path, int minSize, uint8_t** data, int* size, int* width, int* height,
                            int* isJpeg, int* flip, char* err, int errLen);
AS_API void as_bytes_free(uint8_t* data);

/* ---- 月・惑星 (lucky imaging) ---------------------------------------------------------------------
   frames of a video or a burst: graded, the best aligned (whole frame, alignment points) and stacked */
typedef struct ASLucky ASLucky;
/* SER or uncompressed AVI */
AS_API ASLucky* as_lucky_open_video(const char* path, char* err, int errLen);
/* a decoded movie frame (8 bit BGRA) to 16 bit RGB (interleaved), resampled to outWidth × outHeight (Catmull-Rom:
   pixels that are not square made square). Optimized C++, also in a Debug build of the app */
AS_API void as_video_bgra_to_rgb16(const unsigned char* bgra, int width, int height, int strideBytes, int outWidth,
                                   int outHeight, unsigned short* out);
/* photos of the same size (FITS, TIFF, PNG, JPEG, RAW …) */
AS_API ASLucky* as_lucky_open_images(const char* const* paths, int count, char* err, int errLen);
/* frames the app decodes (MP4, MOV …): frame(user, index) returns a new image (the core frees it) or
   NULL; called from several threads at the same time */
typedef ASImage* (*ASLuckyFrameCallback)(void* user, int index);
AS_API ASLucky* as_lucky_open_callback(int count, int width, int height, int color, double fps, const char* kind,
                                       ASLuckyFrameCallback frame, void* user);
AS_API void as_lucky_free(ASLucky* l);
/* "SER  640×480  モノクロ 8 bit  5000 フレーム  50.0 fps" (free with as_string_free) */
AS_API char* as_lucky_description(const ASLucky* l);
AS_API int as_lucky_count(const ASLucky* l);
AS_API void as_lucky_size(const ASLucky* l, int* width, int* height);
AS_API double as_lucky_fps(const ASLucky* l);
/* the mosaic of a mono stream (0 none, 1 RGGB, 2 BGGR, 3 GRBG, 4 GBRG); grading / stacking again after a change */
AS_API void as_lucky_set_bayer(ASLucky* l, int pattern);
AS_API int as_lucky_bayer(const ASLucky* l);
/* a frame (for the viewer) */
AS_API ASImage* as_lucky_frame(ASLucky* l, int index, char* err, int errLen);
/* every frame graded. options: {"target":"planet"|"surface","blur":1.2}. Returns 1 / 0 (error, 中止) */
AS_API int as_lucky_analyze(ASLucky* l, const char* optionsJson, ASProgressCallback progress, void* user, char* err,
                            int errLen);
/* per frame (after as_lucky_analyze): quality (0 = not usable), centre of the object; returns the count */
AS_API int as_lucky_frame_info(const ASLucky* l, double* quality, double* cx, double* cy, int n);
/* frames found broken by as_lucky_analyze (torn by a transfer error, a band of Bayer mosaic …): left out */
AS_API int as_lucky_damaged_count(const ASLucky* l);
/* why a frame is not usable ("" when it is; free with as_string_free) */
AS_API char* as_lucky_frame_note(const ASLucky* l, int index);
/* the usable frames, best first; returns their count */
AS_API int as_lucky_ranking(const ASLucky* l, int* out, int n);
/* the best frames aligned and stacked. options: {"keepPercent":25,"keepCount":0,"apSize":64,"searchRadius":0,
   "localSelection":true,"scale":1,"normalize":true,"referenceFrames":0,"autoCrop":true,"apMinBrightness":0.15,
   "apMinContrast":0.25} */
AS_API ASImage* as_lucky_stack(ASLucky* l, const char* optionsJson, ASProgressCallback progress, void* user, char* err,
                               int errLen);
/* after as_lucky_stack: summary (free with as_string_free); where the result is in the best frame (before
   the scale); alignment points: x, y, size, frames (4 doubles each, in the result before the scale) */
AS_API char* as_lucky_stack_message(const ASLucky* l);
AS_API void as_lucky_stack_roi(const ASLucky* l, int* x, int* y, int* w, int* h, double* scale, int* anchor, int* frames);
AS_API int as_lucky_points(const ASLucky* l, double* xysf, int maxPoints);

/* ---- カメラ -----------------------------------------------------------------------------------------
   ZWO ASI, Player One, QHY (PoleMaster), SVBONY, ToupTek and its brands (their SDK libraries, loaded when present), ASCOM
   drivers (Windows), ASCOM Alpaca devices, any camera of an INDI server, and a simulator.
   configure: {"indi": 1, "indiHost": "localhost", "indiPort": 7624, "zwoLibraries": ["/path/libASICamera2.dylib"],
               "playerOneLibraries": ["/path/libPlayerOneCamera.dylib"],
               "sdkFolders": ["/folder/with/SDK libraries"], "alpaca": 1, "alpacaHost": "" (found by itself),
               "alpacaPort": 11111, "latitude": 35.6, "longitude": 139.7}
   setup: the driver's own window of settings (id "ascom:…"); returns when it is closed (not on the main thread)
   list: JSON {"cameras": [{"id","name","driver","width","height","color","bayer","pixelSize","bits","cooler","note"}],
                "notes": ["…"]} (may take a moment: the INDI server, USB)
   controls: [{"id","name","min","max","step","value","writable","choices":[…],"unit","help"}]
   state: 0 idle, 1 exposing, 2 downloading, 3 ready, 4 failed (progress 0..1). All strings: as_string_free. */
typedef struct ASCamera ASCamera;
AS_API void as_camera_configure(const char* json);
AS_API char* as_camera_list(void);
AS_API ASCamera* as_camera_open(const char* id, char* err, int errLen);
AS_API int as_camera_setup(const char* id, char* err, int errLen);
AS_API void as_camera_close(ASCamera* c);
AS_API char* as_camera_info(ASCamera* c);
AS_API char* as_camera_controls(ASCamera* c);
AS_API int as_camera_set(ASCamera* c, const char* control, double value, char* err, int errLen);
AS_API int as_camera_start(ASCamera* c, double seconds, int dark, char* err, int errLen);
AS_API int as_camera_state(ASCamera* c, double* progress, char* err, int errLen);
AS_API ASImage* as_camera_download(ASCamera* c, char* err, int errLen);
AS_API void as_camera_abort(ASCamera* c);
/* a FITS keyword written with the image (OFFSET, SITELAT, XPIXSZ, OBJECT …; a number or text);
   key "IMAGETYP" / "FILTER" / "INSTRUME" set those fields */
AS_API void as_image_set_fits_card(ASImage* image, const char* key, const char* value);
/* marks the image as already made for viewing (shown as it is, not stretched; planetary stacks, video frames) */
AS_API void as_image_set_display_referred(ASImage* image, int displayReferred);
/* a frame of the simulator directly (tests, polar alignment practice): params JSON of SimParams fields */
AS_API ASImage* as_camera_simulate(const char* paramsJson, double unixTime, int seed);

/* ---- 極軸合わせ ---------------------------------------------------------------------------------
   plate solving the sky around the celestial pole (Hipparcos stars of |dec| >= 70°, apparent places of the
   date). A solution ("wcs") is JSON: {"ra0":…, "dec0":…, "m":[6 numbers], "width":…, "height":…}.
   Strings returned are freed with as_string_free. */
/* options: {"time": unix seconds, "latitude", "longitude", "fov": degrees across (0 unknown), "searchRadius",
   "hint": wcs (the last one, live), "axisX", "axisY" (the RA axis in the image: the error is added),
   "refraction": 1}
   result: {"ok":1, "message":"", "wcs":{…}, "detected", "matched", "rms" (px), "fov", "scale" (″/px),
   "rotation" (°), "mirrored", "centerRa", "centerDec", "seconds", "fromHint",
   "stars":[{"x","y","mag","name"}…], "pole":{"x","y","visible"}, "error":{…} (with axisX / axisY)} */
AS_API char* as_polar_solve(const ASImage* image, const char* optionsJson);
/* the RA axis from two solutions with the mount turned about it in between: {"ok":1, "x", "y", "angle"} */
AS_API char* as_polar_axis(const char* wcsA, const char* wcsB);
/* the error of the axis at (x, y) of a solution; options: time, latitude, longitude, refraction
   -> {"ok":1, "alt", "az", "total" (arcminutes; + too high / east), "axisRa", "axisDec", "targetRa", "targetDec",
       "targetX", "targetY", "targetVisible", "poleX", "poleY", "poleVisible", "upX", "upY", "eastX", "eastY",
       "refraction"} */
AS_API char* as_polar_error(const char* wcs, double axisX, double axisY, const char* optionsJson);
/* a place of the sky in a solution: pixel of (ra, dec) and back; return 1 when it is in front of the camera */
AS_API int as_polar_to_pixel(const char* wcs, double ra, double dec, double* x, double* y);
AS_API int as_polar_to_sky(const char* wcs, double x, double y, double* ra, double* dec);
/* the stars of a frame (drift method): {"stars":[{"x","y","flux","peak","fwhm"}…], "background", "noise", "fwhm"} */
AS_API char* as_polar_stars(const ASImage* image, int maxStars);
/* the pole star (Polaris / σ Oct) for a polar scope reticle, and the sidereal time:
   {"name", "hourAngle" (°, 0 = above the pole), "distance" (′), "ra", "dec", "lst" (°), "refraction" (′)} */
AS_API char* as_polar_pole_star(double unixTime, double latitude, double longitude);
/* drift method: dec drift (″/min, + north) = kAlt * altitude error + kAz * azimuth error (arcminutes)
   + refraction (the drift the atmosphere adds as the star rises or sets) */
AS_API void as_polar_drift_coefficients(double hourAngle, double dec, double latitude, double* kAlt, double* kAz,
                                        double* refraction);

/* ---- ライブスタック ------------------------------------------------------------------------------
   frames arriving one by one (a capture program saving into a folder): calibrated, aligned on the stars
   of the first frame (rotation too) and added to a running stack; frames with too few stars, blurred
   stars or that cannot be aligned are left out with the reason. Call add_* from one thread at a time;
   snapshot / counts may be called from any thread meanwhile.
   options: {"align":1, "rotation":1, "sigma":5, "sigmaClip":1, "kappa":2.5, "maxFwhmRatio":1.6,
             "minStarsRatio":0.4, "matchBackground":1, "hotPixels":1, "dark":"path", "flat":"path",
             "bias":"path" (taken from the flat), "master":1 (making a master: raw mosaic frames averaged)} */
typedef struct ASLive ASLive;
/* NULL: the dark / flat could not be read (err) */
AS_API ASLive* as_live_create(const char* optionsJson, char* err, int errLen);
AS_API void as_live_free(ASLive* l);
/* report: {"accepted":1, "reason":"", "name":"", "stars":120, "fwhm":2.8, "dx":1.2, "dy":-0.4,
   "rotation":0.01, "background":0.05, "seconds":0.8, "exposure":30} (free with as_string_free).
   Returns 1 accepted, 0 left out. report may be NULL. */
AS_API int as_live_add_file(ASLive* l, const char* path, char** report);
AS_API int as_live_add_image(ASLive* l, const ASImage* image, const char* name, char** report);
/* the stack so far (linear); NULL before the first accepted frame */
AS_API ASImage* as_live_snapshot(const ASLive* l);
AS_API int as_live_stacked(const ASLive* l);
AS_API int as_live_rejected(const ASLive* l);
AS_API double as_live_exposure(const ASLive* l);
AS_API void as_live_reset(ASLive* l);

/* ---- images from / to the app -------------------------------------------------------------- */
/* interleaved 16 bit pixels (channels 1 or 3; 4 = RGBA, alpha ignored) -> image (0..65535 = 0..1) */
AS_API ASImage* as_image_from_rgb16(int width, int height, int channels, const uint16_t* data, int displayReferred);
/* 8 bit BGRA (alpha 255) of the image as it is shown: display images as they are, linear images
   sRGB encoded (no stretch). out: height * stride bytes. Returns 1 on success. */
AS_API int as_image_get_bgra8(const ASImage* image, uint8_t* out, int strideBytes);
/* more than 8 bits for the video encoders (values as for get_bgra8):
   16 bit ARGB big-endian ('b64a', kCVPixelFormatType_64ARGB; ProRes). out: height * stride bytes */
AS_API int as_image_get_argb64be(const ASImage* image, uint8_t* out, int strideBytes);
/* BT.709 Y'CbCr 4:2:0, 10 bit in the high bits of 16 bit words, planes Y and CbCr ('x420' video range,
   'xf20' full range; HEVC Main 10). y: height rows; uv: (height + 1) / 2 rows of Cb, Cr pairs */
AS_API int as_image_get_yuv420_10(const ASImage* image, uint8_t* y, int yStrideBytes, uint8_t* uv, int uvStrideBytes,
                                  int fullRange);
/* resampled to exactly width x height (area average when shrinking, bicubic when enlarging) */
AS_API ASImage* as_image_resize(const ASImage* image, int width, int height);
/* a * (1 - t) + b * t (same size) */
AS_API ASImage* as_image_mix(const ASImage* a, const ASImage* b, double t);

/* ---- time-lapse ------------------------------------------------------------------------------ */
/* Develops and processes one frame (RAW / FITS / TIFF from path, or an image decoded by the app).
   stepsJson: [{"id": "adjust.exposure", "params": {...}}, ...] (applied in this order)
   optionsJson: {"debayer": "rcd", "wb": "camera", "matrix": true, "ev": 0, "maxDim": 0,
                 "crop": {geometry.crop parameters}, "width": 3840, "height": 2160, "linear": false,
                 "fast": true (quick development with super pixels when the video needs at most half the pixels)}
   The result is for display (sRGB): a recipe without a display rendering gets a plain sRGB
   rendering at the end, unless "linear" is true (a developed base image to render again from:
   pass it as `input`; it is not developed twice). */
AS_API ASImage* as_tl_render(const char* path, const ASImage* input, const char* stepsJson, const char* optionsJson,
                             char* err, int errLen);
/* Memory: frames rendered on several threads at the same time start when the memory can take them
   (optionsJson "memoryMB": the app's estimate of one frame; the memory free now, half of what the frames
   already started need and a reserve). One frame always runs. A frame that runs out of memory is done again
   alone once the others have finished, and from then on one frame fewer runs at a time: slower, but it goes on.
   The waiting and the frame done again are parts of as_tl_last_steps ("memory.wait", "memory.retry").
   as_tl_memory_state: frames that ran out of memory in this session, of them done again and finished, and
   the frames at a time from now on (0 = not limited). */
AS_API void as_tl_memory_state(int* failures, int* retried, int* maxFrames);
/* the memory while frames were rendered (MB, 0 = not known): free at the start and at its lowest (other programs
   such as the video encoder included), the most this app used. restart != 0: from now on (an export starts). */
AS_API void as_tl_memory_watch(int restart, double* freeFirstMB, double* freeLowestMB, double* appMostMB);
/* tests: every n-th picture of 1 MB or more fails as if the memory had run out (0: never; also
   ASTRO_FAIL_ALLOC=n in the environment) */
AS_API void as_test_fail_allocations(int every);
/* mean luminance in linear light without the brightest `trim` fraction (deflicker measurement) */
AS_API double as_tl_luminance(const ASImage* image, double trim);
/* Adjustments that measure the whole frame (the background gradient, the colour of the haze, statistics,
   an automatic stretch …) measure every frame anew; in a video the small differences flicker. While a
   frame is rendered these measurements are recorded ("<step uid>#<n>": numbers; the steps of stepsJson
   may carry "uid": the same step in every frame). The app smooths them over the frames
   (as_tl_smooth_measures) and passes them in the options of the render: "measures": {key: [numbers]}
   (used instead of measuring), "recordMeasures": false (do not measure when a value is given).
   as_tl_last_measures: those recorded in the last as_tl_render on the calling thread, as JSON
   {key: [numbers]}; given: how many given values were used; unsmoothable: measurements that cannot be
   smoothed. Free with as_string_free. */
AS_API char* as_tl_last_measures(int* given, int* unsmoothable);
/* framesJson: [ {key: [numbers]} or null, … ] (one per photo, in order) -> the same smoothed over `window`
   photos (a trimmed mean over the neighbours with the same measurement; a photo without one gets that of
   its neighbours). Free with as_string_free. */
AS_API char* as_tl_smooth_measures(const char* framesJson, int window);
/* how many whole-frame measurements a step makes ({"id": .., "params": {..}}; tried on a small test
   picture): 0 = it does not measure each frame. unsmoothable: those that cannot be smoothed */
AS_API int as_tl_step_measures(const char* stepJson, int* unsmoothable);
/* seconds of the last as_tl_render on the calling thread: load, develop, adjust, finish, quick (1: super pixels) */
AS_API void as_tl_last_timings(double* out5);
/* each part of the last as_tl_render on the calling thread, one per line:
   "id<TAB>seconds<TAB>gpu(0/1)<TAB>amount" (amount: bytes for load.read, else 0)
   (develop.levels, develop.demosaic, ..., the ids of the steps, finish.resize, gpu.download ...);
   free with as_string_free */
AS_API char* as_tl_last_steps(void);
/* 1 when the last as_tl_render on the calling thread ran on the GPU */
AS_API int as_tl_last_on_gpu(void);
/* when the GPU is on but the last as_tl_render on the calling thread was done on the CPU: why (e.g. its memory
   ran out); empty otherwise. Free with as_string_free */
AS_API char* as_tl_last_gpu_problem(void);
/* the same for cols x rows areas of the image (row by row) -> out[cols * rows] */
AS_API void as_tl_luminance_grid(const ASImage* image, double trim, int cols, int rows, double* out);
/* light trails: mode 1 = from the first frame, 2 = the last `length` frames, 3 = fading (decay per frame) */
typedef struct ASTrails ASTrails;
AS_API ASTrails* as_tl_trails_create(int mode, int length, double decay);
/* returns the frame with the trails; mask (optional, one plane): trails only where it is 1 */
AS_API ASImage* as_tl_trails_add(ASTrails* trails, const ASImage* frame, const ASImage* mask);
AS_API void as_tl_trails_free(ASTrails* trails);
/* copy of a region (clamped; Bayer pattern adjusted) */
AS_API ASImage* as_image_crop(const ASImage* image, int x, int y, int w, int h);
/* histogram of [0,1] in `bins` bins per channel group: out[groups * bins]; returns groups (1 or 3) */
AS_API int as_image_histogram(const ASImage* image, int bins, uint32_t* out);
/* histogram for the histogram panel: out[4 * bins] = R, G, B, luminance (mono: all four = gray).
   bin k = value k / (bins - 1); values outside 0..1 are counted in the first / last bin.
   Bayer: R, G, B from the mosaic colors, luminance of each 2x2 cell. Returns 3 (color) or 1 (mono). */
AS_API int as_image_histogram4(const ASImage* image, int bins, uint32_t* out);
/* the same inside a mask (each pixel weighted by the mask; the mask has the size of the image or is
   scaled to it); *coverage (may be NULL) = how much of the image the mask covers (0..1) */
AS_API int as_image_histogram4_masked(const ASImage* image, const ASImage* mask, int bins, uint32_t* out,
                                      double* coverage);
/* automatic stretch (STF) parameters per channel: black point, midtones balance, white point */
AS_API int as_image_auto_stretch(const ASImage* image, int linked, double target, double clipSigma,
                                 double black[3], double mid[3], double white[3]);

/* ---- pipeline (processing sequence) ------------------------------------ */
AS_API ASPipeline* as_pipeline_create(int withDefaultSteps);
AS_API void as_pipeline_destroy(ASPipeline* p);

AS_API int as_pipeline_step_count(ASPipeline* p);
AS_API int as_pipeline_add_step(ASPipeline* p, const char* componentId, int insertAt); /* -1 = append */
AS_API int as_pipeline_remove_step(ASPipeline* p, int index);
AS_API int as_pipeline_move_step(ASPipeline* p, int from, int to);
AS_API const char* as_pipeline_step_component(ASPipeline* p, int index);
AS_API int as_pipeline_step_enabled(ASPipeline* p, int index);
AS_API int as_pipeline_set_step_enabled(ASPipeline* p, int index, int enabled);
AS_API int as_pipeline_set_param(ASPipeline* p, int step, const char* key, const char* value);
AS_API int as_pipeline_get_param(ASPipeline* p, int step, const char* key, char* buf, int len);

AS_API void as_pipeline_set_output_dir(ASPipeline* p, const char* dir);
AS_API int as_pipeline_get_output_dir(ASPipeline* p, char* buf, int len);
/* 0 = automatic (see as_auto_memory_budget_mb) */
/* existing output files: "number" (add _0001, _0002 ...), "ask" (the app confirms; core numbers), "overwrite" */
AS_API void as_pipeline_set_output_mode(ASPipeline* p, const char* mode);
AS_API int as_pipeline_get_output_mode(ASPipeline* p, char* buf, int len);
/* one-shot choice for the next run after asking the user: "number" or "overwrite" */
AS_API void as_pipeline_set_next_run_naming(ASPipeline* p, const char* mode);
/* outputs of the sequence that already exist (newline separated, relative to the output folder; folders end with '/') */
AS_API int as_pipeline_existing_outputs(ASPipeline* p, char* buf, int len);
AS_API int as_pipeline_next_run_number(ASPipeline* p);
AS_API void as_pipeline_set_memory_budget(ASPipeline* p, int megabytes);
AS_API int as_pipeline_get_memory_budget(ASPipeline* p);
/* KB of frames the last run kept in memory (processed frames to be shown, decoded lights) */
AS_API int as_pipeline_frames_memory_kb(ASPipeline* p);
/* lets go of them (another screen needs the memory); a processed light can then no longer be shown until the
   next run. Not while the pipeline runs or an image of it is being read. Returns the KB let go. */
AS_API int as_pipeline_release_frames(ASPipeline* p);

/* replaces the steps: "calibration", "calibration_color", "stack_color", "develop_image", "finish_image" (1 = ok) */
AS_API int as_pipeline_load_preset(ASPipeline* p, const char* name);

AS_API int as_pipeline_to_json(ASPipeline* p, char* buf, int len);
AS_API int as_pipeline_from_json(ASPipeline* p, const char* json, char* err, int errLen); /* 1 = ok */

AS_API int as_pipeline_run(ASPipeline* p, ASProgressCallback progress, ASLogCallback log, void* user,
                           char* err, int errLen); /* AS_RUN_* */
/* runs only the steps before `stepIndex` (to get the input image of that step for its editor) */
AS_API int as_pipeline_run_until(ASPipeline* p, int stepIndex, ASProgressCallback progress, ASLogCallback log,
                                 void* user, char* err, int errLen);
/* 1 if as_pipeline_run_until(p, stepIndex) can reuse the stacked image of the last run (fast) */
AS_API int as_pipeline_can_reuse_until(ASPipeline* p, int stepIndex);
/* downscaled image that entered the step in the last run (steps before stacking: the first light
   frame); NULL if not available */
AS_API ASImage* as_pipeline_step_input(ASPipeline* p, int stepIndex);
/* 1 if the step works on each frame before stacking: its input above is the first light frame */
AS_API int as_pipeline_step_input_is_frame(ASPipeline* p, int stepIndex);
/* selection mask that was active when the step was reached (downscaled like the step input); NULL if none */
AS_API ASImage* as_pipeline_step_mask(ASPipeline* p, int stepIndex);
/* keep the full-resolution input of a step in the next runs (while its editor shows details) */
AS_API void as_pipeline_set_step_keep_full(ASPipeline* p, int stepIndex, int on);
AS_API int as_pipeline_step_keep_full(ASPipeline* p, int stepIndex);
/* 1 if the last run kept the full-resolution input of the step; size in *width, *height */
AS_API int as_pipeline_step_full_size(ASPipeline* p, int stepIndex, int* width, int* height);
/* full-resolution crop of the step input. x, y, w, h are adjusted (Bayer: even) and returned.
   Global statistics of the crop are taken from the whole (downscaled) input. */
AS_API ASImage* as_pipeline_step_input_region(ASPipeline* p, int stepIndex, int* x, int* y, int* w, int* h);
/* the same region of the step's selection mask (full resolution); NULL if none */
AS_API ASImage* as_pipeline_step_mask_region(ASPipeline* p, int stepIndex, int x, int y, int w, int h);
AS_API int as_pipeline_preview_size(ASPipeline* p); /* max dimension of step input previews */
AS_API void as_pipeline_set_preview_size(ASPipeline* p, int maxDim);

/* ---- single component on an image (step editors) ----------------------- */
/* paramsJson: {"key": "value", ...} (values as text). Transform components only. */
AS_API ASImage* as_component_apply(const char* componentId, const char* paramsJson, const ASImage* input,
                                   char* err, int errLen);
/* like as_component_apply, blended with a selection mask (out = in + mask * (processed - in)); mask may be NULL */
AS_API ASImage* as_component_apply_masked(const char* componentId, const char* paramsJson, const ASImage* input,
                                          const ASImage* mask, char* err, int errLen);
/* pixels around a region (full resolution) needed to compute that region exactly (detail previews) */
AS_API int as_component_context_margin(const char* componentId, const char* paramsJson);
/* 1 for mask operations (選択マスク / マスク解除) */
AS_API int as_component_is_mask_operation(const char* componentId);
/* 1: the process changes the size / geometry of the image (crop, rotate) */
AS_API int as_component_changes_geometry(const char* componentId);
/* 1: the process works on a RAW Bayer mosaic as it is; 0: it needs the developed image (カラー現像 first) */
AS_API int as_component_accepts_bayer(const char* componentId);
/* notes (information, warnings; one per line) of the last as_component_apply / _masked on the calling
   thread, e.g. "使える星が少ないため補正しません"; free with as_string_free */
AS_API char* as_component_last_messages(void);
/* the selection mask a mask component creates from the image (1 plane 0..1); NULL for "mask.clear" or on error */
AS_API ASImage* as_component_make_mask(const char* componentId, const char* paramsJson, const ASImage* input,
                                       char* err, int errLen);
/* transfer function of tone components: channel 0 = RGB, 1..3 = R,G,B; out[n]; input may be NULL. 1 = ok */
AS_API int as_component_transfer_curve(const char* componentId, const char* paramsJson, const ASImage* input,
                                       int channel, int n, float* out);

/* status of a step during / after the last run (callable from the progress callback) */
enum { AS_STEP_NONE = 0, AS_STEP_RUNNING = 1, AS_STEP_DONE = 2, AS_STEP_SKIPPED = 3, AS_STEP_FAILED = 4 };
AS_API int as_pipeline_step_status(ASPipeline* p, int index);

/* results of the last run */
AS_API int as_pipeline_has_result(ASPipeline* p);
AS_API int as_pipeline_frame_count(ASPipeline* p, int role);
AS_API int as_pipeline_frame_path(ASPipeline* p, int role, int index, char* buf, int len);
AS_API int as_pipeline_has_master(ASPipeline* p, int role);
/* target: AS_ROLE_LIGHT (index = frame), AS_ROLE_DARK..DARKFLAT (masters), AS_TARGET_RESULT */
AS_API ASImage* as_pipeline_get_image(ASPipeline* p, int target, int index, char* err, int errLen);

#ifdef __cplusplus
}
#endif

#endif /* ASTRO_CORE_H */
