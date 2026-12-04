// Consistency check over every component, through the C API paths the app uses:
//  - parameter specs (defaults in range, enum defaults are options), JSON round trip of a sequence step
//  - the full image vs a zoomed detail crop (as the workspace cuts it, with the context margin)
//  - the full image vs the downscaled preview, masks 0 / 1, determinism, mono and RAW (Bayer) input
// Usage: consistency_check [component id filter]   (prints every difference; "!" marks suspicious ones)
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "AstroCore.h"
#include "core/Image.hpp"
#include "SyntheticSky.hpp"

#include "io/FitsIO.hpp"

using namespace astro;

// an image of the core through a temporary FITS file (only the public API is used)
static ASImage* wrap(const Image& i) {
    static int n = 0;
    const std::string path = (std::filesystem::temp_directory_path() / ("astro_consistency_" + std::to_string(n++) + ".fits")).string();
    std::string err;
    if (!writeFits(path, i, -32, err)) { std::printf("write: %s\n", err.c_str()); return nullptr; }
    char e[256];
    ASImage* a = as_image_load(path.c_str(), e, sizeof e);
    std::error_code ec;
    std::filesystem::remove(path, ec);
    return a;
}



static Image makeSkyImage(int W, int H, int channels, CFAPattern cfa, bool display, uint64_t seed) {
    Image img(W, H, channels, cfa);
    synth::Rng r(seed);
    // background gradient + faint nebula blob
    for (int c = 0; c < channels; ++c)
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const double gx = double(x) / W, gy = double(y) / H;
                const double neb = 0.03 * std::exp(-((gx - 0.6) * (gx - 0.6) + (gy - 0.45) * (gy - 0.45)) / 0.02);
                double v = 0.04 + 0.02 * gx + 0.01 * gy + neb;
                const int g = img.isCFA() ? cfaColorAt(cfa, x, y) : (channels == 3 ? c : 1);
                const double tint[3] = {1.1, 1.0, 0.85};
                img.at(x, y, c) = float(v * tint[g]);
            }
    auto sky = synth::makeSky(W, H, W * H / 2500, seed + 7);
    synth::addStars(img, sky, synth::frameTransform(W, H, 0, 0, 0), 1.6);
    synth::addNoise(img, 0.004, seed + 3);
    if (cfa != CFAPattern::None) {
        img.meta.sourceFormat = "RAW";
        img.meta.camMul[0] = 2.0f; img.meta.camMul[1] = 1.0f; img.meta.camMul[2] = 1.6f;
        img.meta.hasColorMatrix = true;
        const float m[3][3] = {{1.6f, -0.5f, -0.1f}, {-0.2f, 1.5f, -0.3f}, {0.0f, -0.5f, 1.5f}};
        std::memcpy(img.meta.rgbCam, m, sizeof m);
        for (int k = 0; k < 3; ++k) img.meta.blackLevel[k] = 0.0f;
    }
    if (display) {
        // simple stretch to a display-referred look
        for (auto& v : img.data) {
            const double x = std::max(0.0, double(v));
            v = float(std::pow(x / (x + 0.08), 0.8));
        }
        img.meta.displayReferred = true;
    }
    return img;
}

struct Diff { double maxd = 0, mean = 0; long n = 0; bool nan = false; };

static ASImageInfo infoOf(const ASImage* a) {
    ASImageInfo i{};
    as_image_get_info(a, &i);
    return i;
}

static Diff compare(const ASImage* a, int ax, int ay, const ASImage* b, int bx, int by, int w, int h) {
    Diff d;
    double sum = 0;
    const int ch = std::min(infoOf(a).channels, infoOf(b).channels);
    for (int c = 0; c < ch; ++c)
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const float va = as_image_pixel(a, ax + x, ay + y, c), vb = as_image_pixel(b, bx + x, by + y, c);
                if (std::isnan(va) != std::isnan(vb)) { d.nan = true; continue; }
                if (std::isnan(va)) continue;
                const double e = std::fabs(double(va) - vb);
                d.maxd = std::max(d.maxd, e);
                sum += e;
                ++d.n;
            }
    d.mean = d.n ? sum / d.n : 0;
    return d;
}

static bool hasNaN(const ASImage* a) {
    const ASImageInfo i = infoOf(a);
    for (int c = 0; c < i.channels; ++c)
        for (int y = 0; y < i.height; ++y)
            for (int x = 0; x < i.width; ++x)
                if (!std::isfinite(as_image_pixel(a, x, y, c))) return true;
    return false;
}

static std::string defaultsJson(const char* id, std::map<std::string, std::string>* out = nullptr) {
    std::string j = "{";
    const int n = as_component_param_count(id);
    for (int k = 0; k < n; ++k) {
        ASParamSpec s{};
        as_component_param(id, k, &s);
        if (k) j += ",";
        j += "\"" + std::string(s.key) + "\":\"";
        for (const char* p = s.defaultValue; p && *p; ++p) { if (*p == '"' || *p == '\\') j += '\\'; j += *p; }
        j += "\"";
        if (out) (*out)[s.key] = s.defaultValue ? s.defaultValue : "";
    }
    return j + "}";
}

int main(int argc, char** argv) {
    const char* only = argc > 1 ? argv[1] : nullptr;
    const int W = 2400, H = 1600, PV = 600;
    Image rgbLin = makeSkyImage(W, H, 3, CFAPattern::None, false, 11);
    Image rgbDisp = makeSkyImage(W, H, 3, CFAPattern::None, true, 11);
    Image mono = makeSkyImage(W / 2, H / 2, 1, CFAPattern::None, false, 21);
    Image bayer = makeSkyImage(W / 2, H / 2, 1, CFAPattern::RGGB, false, 31);
    ASImage* A[2] = {wrap(rgbLin), wrap(rgbDisp)};
    ASImage* M = wrap(mono);
    ASImage* B = wrap(bayer);
    ASImage* P[2] = {as_image_preview(A[0], PV), as_image_preview(A[1], PV)};
    char err[1024];

    const int count = as_component_count();
    std::printf("%d components\n", count);
    for (int ci = 0; ci < count; ++ci) {
        const char* id = as_component_id(ci);
        if (only && std::string(id).find(only) == std::string::npos) continue;
        const int kind = as_component_kind(id);
        std::vector<std::string> notes;
        auto note = [&](std::string s) { notes.push_back(std::move(s)); };
        // --- parameter specs
        std::map<std::string, std::string> defs;
        const std::string pj = defaultsJson(id, &defs);
        const int pn = as_component_param_count(id);
        for (int k = 0; k < pn; ++k) {
            ASParamSpec s{};
            as_component_param(id, k, &s);
            const std::string dv = s.defaultValue ? s.defaultValue : "";
            if (!s.label || !*s.label) note(std::string("param ") + s.key + " has no label");
            if (s.type == AS_PARAM_ENUM) {
                bool found = false;
                for (int o = 0; o < s.optionCount; ++o) {
                    const char* lab = nullptr;
                    const char* v = as_component_param_option(id, k, o, &lab);
                    if (v && dv == v) found = true;
                    if (!lab || !*lab) note(std::string("option without label in ") + s.key);
                }
                if (!found) note(std::string("enum default '") + dv + "' not an option of " + s.key);
                if (s.optionCount == 0) note(std::string("enum without options: ") + s.key);
            }
            if ((s.type == AS_PARAM_INT || s.type == AS_PARAM_FLOAT) && s.minValue != s.maxValue) {
                char* e = nullptr;
                const double v = std::strtod(dv.c_str(), &e);
                if (e == dv.c_str()) note(std::string("numeric default not a number: ") + s.key + "=" + dv);
                else if (v < s.minValue - 1e-9 || v > s.maxValue + 1e-9)
                    note(std::string("default out of range: ") + s.key + "=" + dv);
                if (s.type == AS_PARAM_INT && std::floor(v) != v) note(std::string("int default not integer: ") + s.key);
            }
            if (s.type == AS_PARAM_BOOL && dv != "true" && dv != "false") note(std::string("bool default: ") + s.key + "=" + dv);
        }
        // --- pipeline JSON round trip of the defaults
        {
            ASPipeline* p = as_pipeline_create(0);
            if (as_pipeline_add_step(p, id, -1) >= 0) {
                char a[65536], b[65536];
                as_pipeline_to_json(p, a, sizeof a);
                ASPipeline* q = as_pipeline_create(0);
                if (!as_pipeline_from_json(q, a, err, sizeof err)) note(std::string("json read back failed: ") + err);
                as_pipeline_to_json(q, b, sizeof b);
                if (std::strcmp(a, b) != 0) note("json round trip differs");
                for (auto& kv : defs) {
                    char v[4096];
                    as_pipeline_get_param(q, 0, kv.first.c_str(), v, sizeof v);
                    if (kv.second != v) note("json round trip param " + kv.first + ": '" + kv.second + "' -> '" + v + "'");
                }
                as_pipeline_destroy(q);
            } else {
                note("cannot be added to a pipeline");
            }
            as_pipeline_destroy(p);
        }
        const bool maskOp = as_component_is_mask_operation(id);
        const bool geom = as_component_changes_geometry(id);
        const bool bayerOK = as_component_accepts_bayer(id);
        std::printf("\n== %s  [%s / %s]%s%s%s%s\n", id, as_component_category(id), as_component_name(id),
                    kind == AS_KIND_CONTEXT ? " CONTEXT" : "", maskOp ? " MASK" : "", geom ? " GEOM" : "",
                    bayerOK ? " BAYER" : "");
        if (kind == AS_KIND_CONTEXT) {
            for (auto& s : notes) std::printf("   ! %s\n", s.c_str());
            continue;
        }
        for (int variant = 0; variant < 2; ++variant) {
            const char* vname = variant ? "display" : "linear";
            auto t0 = std::chrono::steady_clock::now();
            if (maskOp) {
                err[0] = 0;
                ASImage* m = as_component_make_mask(id, pj.c_str(), A[variant], err, sizeof err);
                if (!m) { note(std::string(vname) + ": make_mask failed: " + err); continue; }
                ASImage* mt = nullptr;
                // detail-tile consistency of the mask
                int x = 700, y = 500, w = 300, h = 200;
                const int mg = std::max(8, as_component_context_margin(id, pj.c_str()));
                int rx = x - mg, ry = y - mg, rw = w + 2 * mg, rh = h + 2 * mg;
                ASImage* tile = as_image_detail_region(A[variant], P[variant], &rx, &ry, &rw, &rh);
                if (tile) mt = as_component_make_mask(id, pj.c_str(), tile, err, sizeof err);
                if (mt) {
                    Diff d = compare(mt, x - rx, y - ry, m, x, y, w, h);
                    if (d.maxd > 0.02 || d.nan)
                        note(std::string(vname) + ": mask tile differs from full: max " + std::to_string(d.maxd) + " mean " + std::to_string(d.mean));
                }
                ASImage* mp = as_component_make_mask(id, pj.c_str(), P[variant], err, sizeof err);
                if (mp) {
                    ASImage* ref = as_image_preview(m, PV);
                    if (ref && infoOf(ref).width == infoOf(mp).width && infoOf(ref).height == infoOf(mp).height) {
                        Diff d = compare(mp, 0, 0, ref, 0, 0, infoOf(ref).width, infoOf(ref).height);
                        if (d.mean > 0.01 || d.maxd > 0.25)
                            note(std::string(vname) + ": mask preview differs from full: max " + std::to_string(d.maxd) + " mean " + std::to_string(d.mean));
                    }
                    if (ref) as_image_free(ref);
                    as_image_free(mp);
                }
                for (ASImage* q : {m, mt, tile}) if (q) as_image_free(q);
                continue;
            }
            err[0] = 0;
            ASImage* out = as_component_apply(id, pj.c_str(), A[variant], err, sizeof err);
            const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            if (!out) { note(std::string(vname) + ": error with defaults: " + err); continue; }
            char* msgs = as_component_last_messages();
            if (msgs && *msgs && variant == 0) std::printf("   (messages: %s)\n", msgs);
            if (msgs) as_string_free(msgs);
            const ASImage* o = out;
            const ASImageInfo oi = infoOf(out);
            if (hasNaN(o)) note(std::string(vname) + ": NaN/Inf in output");
            if (!geom && (oi.width != W || oi.height != H)) note(std::string(vname) + ": size changed without GEOM flag");
            if (oi.channels != 3) note(std::string(vname) + ": channels " + std::to_string(oi.channels));
            // determinism
            ASImage* out2 = as_component_apply(id, pj.c_str(), A[variant], err, sizeof err);
            if (out2) {
                Diff d = compare(out2, 0, 0, o, 0, 0, std::min(oi.width, infoOf(out2).width), std::min(oi.height, infoOf(out2).height));
                if (d.maxd > 0) note(std::string(vname) + ": not deterministic: max " + std::to_string(d.maxd));
                as_image_free(out2);
            }
            // no-op check
            {
                if (oi.width == W && oi.height == H) {
                    Diff d = compare(o, 0, 0, A[variant], 0, 0, W, H);
                    std::printf("   %s: %.2fs  change vs input: max %.4f mean %.5f\n", vname, secs, d.maxd, d.mean);
                }
            }
            if (geom) { as_image_free(out); continue; }
            // detail tile vs full (as the workspace cuts it)
            {
                int x = 700, y = 500, w = 300, h = 200;
                const int mg = std::max(8, as_component_context_margin(id, pj.c_str()));
                int rx = x - mg, ry = y - mg, rw = w + 2 * mg, rh = h + 2 * mg;
                ASImage* tile = as_image_detail_region(A[variant], P[variant], &rx, &ry, &rw, &rh);
                ASImage* to = tile ? as_component_apply(id, pj.c_str(), tile, err, sizeof err) : nullptr;
                if (!to) {
                    note(std::string(vname) + ": tile apply failed: " + err);
                } else {
                    Diff d = compare(to, x - rx, y - ry, o, x, y, w, h);
                    // relative to the change the process makes there
                    Diff ch = compare(o, x, y, A[variant], x, y, w, h);
                    std::printf("   %s tile: max %.4f mean %.5f (change mean %.5f)\n", vname, d.maxd, d.mean, ch.mean);
                    if (d.nan || d.maxd > std::max(0.004, 0.1 * ch.maxd) || d.mean > std::max(0.0005, 0.05 * ch.mean))
                        note(std::string(vname) + ": TILE differs: max " + std::to_string(d.maxd) + " mean " + std::to_string(d.mean)
                             + " (change max " + std::to_string(ch.maxd) + " mean " + std::to_string(ch.mean) + ", margin " + std::to_string(mg) + ")");
                }
                for (ASImage* q : {tile, to}) if (q) as_image_free(q);
            }
            // preview vs full
            {
                ASImage* po = as_component_apply(id, pj.c_str(), P[variant], err, sizeof err);
                ASImage* ref = as_image_preview(out, PV);
                if (!po) note(std::string(vname) + ": preview apply failed: " + err);
                else if (ref && infoOf(ref).width == infoOf(po).width && infoOf(ref).height == infoOf(po).height) {
                    Diff d = compare(po, 0, 0, ref, 0, 0, infoOf(ref).width, infoOf(ref).height);
                    Diff ch = compare(ref, 0, 0, P[variant], 0, 0, infoOf(ref).width, infoOf(ref).height);
                    std::printf("   %s preview: max %.4f mean %.5f (change mean %.5f)\n", vname, d.maxd, d.mean, ch.mean);
                    if (d.nan || d.mean > std::max(0.002, 0.25 * ch.mean))
                        note(std::string(vname) + ": PREVIEW differs from full: max " + std::to_string(d.maxd) + " mean " + std::to_string(d.mean)
                             + " (change mean " + std::to_string(ch.mean) + ")");
                }
                for (ASImage* q : {po, ref}) if (q) as_image_free(q);
            }
            // masks: zero -> input, one -> unmasked
            if (variant == 0) {
                Image z(W, H, 1), one(W, H, 1);
                for (auto& v : one.data) v = 1.0f;
                ASImage* Z = wrap(z);
                ASImage* O = wrap(one);
                ASImage* oz = as_component_apply_masked(id, pj.c_str(), A[0], Z, err, sizeof err);
                ASImage* oo = as_component_apply_masked(id, pj.c_str(), A[0], O, err, sizeof err);
                if (oz) {
                    Diff d = compare(oz, 0, 0, A[0], 0, 0, W, H);
                    if (d.maxd > 1e-6) note("mask 0 changes the image: max " + std::to_string(d.maxd));
                } else note(std::string("masked apply failed: ") + err);
                if (oo) {
                    Diff d = compare(oo, 0, 0, o, 0, 0, W, H);
                    if (d.maxd > 1e-5) note("mask 1 differs from unmasked: max " + std::to_string(d.maxd));
                }
                for (ASImage* q : {Z, O, oz, oo}) if (q) as_image_free(q);
            }
            as_image_free(out);
        }
        // mono
        {
            ASImage* o = as_component_apply(id, pj.c_str(), M, err, sizeof err);
            if (!o && !maskOp) std::printf("   mono: error: %s\n", err);
            else if (o) {
                if (hasNaN(o)) note("mono: NaN/Inf");
                if (infoOf(o).channels != 1) std::printf("   mono -> %d channels\n", infoOf(o).channels);
                as_image_free(o);
            }
        }
        // Bayer
        {
            ASImage* o = as_component_apply(id, pj.c_str(), B, err, sizeof err);
            if (bayerOK && !o) note(std::string("BAYER flag but fails on a mosaic: ") + err);
            if (!bayerOK && o) note("no BAYER flag but accepted a mosaic");
            if (o) {
                if (hasNaN(o)) note("bayer: NaN/Inf");
                std::printf("   bayer -> %dch cfa %d\n", infoOf(o).channels, infoOf(o).cfa);
                as_image_free(o);
            } else if (!bayerOK) {
                std::printf("   bayer refused: %s\n", err);
            }
        }
        for (auto& s : notes) std::printf("   ! %s\n", s.c_str());
        std::fflush(stdout);
    }
    return 0;
}
