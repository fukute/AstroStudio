// The GPU kernels, written once and used three times (Metal, OpenCL, and C++ on the CPU):
//   - GpuMetal.mm turns this text into the Metal program (each kr_ function gets a Metal kernel)
//   - GpuReference.cpp compiles it as C++: the reference device runs the very same code on the CPU,
//     so the whole GPU pipeline is tested against the CPU pipeline without a GPU
// Environment macros (defined by every user): DEV / DEVC (device pointers), THR (the address space of local variables),
// KARGS (the uniform kernel arguments: b0..b5 float buffers, q0 q1 int buffers, KP p, gx, gy).
// KP (the parameters) is in GpuParams.inc.
// The text is also the OpenCL C program (GpuOpenCL.cpp: Windows, Linux), so it stays C: no references (pointers
// instead), C casts such as (int)x rather than the C++ form, no overloads.
// The text is in several ASTRO_GPU_SOURCE pieces: a string literal of MSVC is at most 16 KB (the pieces are joined).
// Rules: no preprocessor lines and no string / character literals inside, float literals with f,
// int indices, only min / max / fabs / sqrt / exp / exp2 / pow / sin / floor.
ASTRO_GPU_SOURCE(

inline int k_color(int x, int y, int c00, int c10, int c01, int c11) {
    int i = (y & 1) * 2 + (x & 1);
    return i == 0 ? c00 : (i == 1 ? c10 : (i == 2 ? c01 : c11));
}

inline float k_sq(float v) { return v * v; }

inline int k_mirror(int i, int n) {
    if (n == 1) return 0;
    while (i < 0 || i >= n) i = i < 0 ? -i - 1 : 2 * n - i - 1;
    return i;
}

inline int k_clampi(int i, int lo, int hi) { return i < lo ? lo : (i > hi ? hi : i); }

inline float k_srgb_to_lin(float v) {
    v = min(1.0f, max(0.0f, v));
    return v <= 0.04045f ? v / 12.92f : pow((v + 0.055f) / 1.055f, 2.4f);
}

inline float k_lin_to_srgb(float v) {
    v = max(0.0f, v);
    return v <= 0.0031308f ? 12.92f * v : 1.055f * pow(v, 1.0f / 2.4f) - 0.055f;
}

inline float k_luma(float r, float g, float b) { return 0.2126f * r + 0.7152f * g + 0.0722f * b; }

inline void k_limit(THR float* r, THR float* g, THR float* b) {
    float m = max(*r, max(*g, *b));
    if (m > 1.0f) { *r /= m; *g /= m; *b /= m; }
}

inline float k_lut(DEVC float* t, float x) {
    if (!(x > 0.0f)) return t[0];
    if (x >= 1.0f) return t[4096];
    float f = x * 4096.0f;
    int i = (int)(f);
    float u = f - i;
    return t[i] + (t[i + 1] - t[i]) * u;
}

inline float k_cubic(DEVC float* p, int w, int h, float x, float y) {
    int xi = (int)(floor(x)), yi = (int)(floor(y));
    float fx = x - xi, fy = y - yi;
    float kx[4], ky[4];
    float t2 = fx * fx, t3 = t2 * fx;
    kx[0] = -0.5f * t3 + t2 - 0.5f * fx; kx[1] = 1.5f * t3 - 2.5f * t2 + 1.0f;
    kx[2] = -1.5f * t3 + 2.0f * t2 + 0.5f * fx; kx[3] = 0.5f * t3 - 0.5f * t2;
    t2 = fy * fy; t3 = t2 * fy;
    ky[0] = -0.5f * t3 + t2 - 0.5f * fy; ky[1] = 1.5f * t3 - 2.5f * t2 + 1.0f;
    ky[2] = -1.5f * t3 + 2.0f * t2 + 0.5f * fy; ky[3] = 0.5f * t3 - 0.5f * t2;
    float s = 0.0f;
    for (int j = 0; j < 4; ++j) {
        int yy = k_clampi(yi - 1 + j, 0, h - 1);
        float row = 0.0f;
        for (int i = 0; i < 4; ++i) row += kx[i] * p[yy * w + k_clampi(xi - 1 + i, 0, w - 1)];
        s += ky[j] * row;
    }
    return s;
}

/* ---- simple ------------------------------------------------------------------------------- */

inline void kr_fill(KARGS) { if (gx < p.n) b0[gx] = p.a; }

inline void kr_add(KARGS) { if (gx < p.n) b0[gx] += p.a; }

/* plane k0 of b0 -> plane k1 of b1 (plane size n) */
inline void kr_copy_plane(KARGS) { if (gx < p.n) b1[p.k1 * p.n + gx] = b0[p.k0 * p.n + gx]; }

/* ---- development -------------------------------------------------------------------------- */

/* Bayer: black / white level, white balance, clip of the blown highlights (k0 = clip) */
inline void kr_develop_cfa(KARGS) {
    int x = gx, y = gy;
    if (x >= p.W || y >= p.H) return;
    int c = k_color(x, y, p.c00, p.c10, p.c01, p.c11);
    float black = c == 0 ? p.a : (c == 1 ? p.b : p.c);
    float den = c == 0 ? p.d : (c == 1 ? p.e : p.f);
    float gain = c == 0 ? p.m0 : (c == 1 ? p.m1 : p.m2);
    int i = y * p.W + x;
    float v = (b0[i] - black) / den;
    v = v * gain;
    if (p.k0 != 0) v = min(v, p.g);
    b1[i] = v;
}

/* bilinear: b0 cfa -> b1 b2 b3 (R G B) */
inline void kr_bilinear(KARGS) {
    int x = gx, y = gy, W = p.W, H = p.H;
    if (x >= W || y >= H) return;
    int own = k_color(x, y, p.c00, p.c10, p.c01, p.c11);
    float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f;
    int n0 = 0, n1 = 0, n2 = 0;
    for (int dy = -1; dy <= 1; ++dy) {
        int yy = y + dy;
        if (yy < 0 || yy >= H) continue;
        for (int dx = -1; dx <= 1; ++dx) {
            int xx = x + dx;
            if (xx < 0 || xx >= W) continue;
            int c = k_color(xx, yy, p.c00, p.c10, p.c01, p.c11);
            if (c == own) continue;
            float v = b0[yy * W + xx];
            if (c == 0) { s0 += v; n0 += 1; }
            else if (c == 1) { s1 += v; n1 += 1; }
            else { s2 += v; n2 += 1; }
        }
    }
    int i = y * W + x;
    float v0 = b0[i];
    b1[i] = own == 0 ? v0 : (n0 > 0 ? s0 / n0 : v0);
    b2[i] = own == 1 ? v0 : (n1 > 0 ? s1 / n1 : v0);
    b3[i] = own == 2 ? v0 : (n2 > 0 ? s2 / n2 : v0);
}

/* super pixel: b0 cfa (W x H) -> b1 planar RGB (W/2 x H/2) */
inline void kr_superpixel(KARGS) {
    int w2 = p.W / 2, h2 = p.H / 2;
    int x = gx, y = gy;
    if (x >= w2 || y >= h2) return;
    float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f;
    int n0 = 0, n1 = 0, n2 = 0;
    for (int dy = 0; dy < 2; ++dy)
        for (int dx = 0; dx < 2; ++dx) {
            int sx = 2 * x + dx, sy = 2 * y + dy;
            int c = k_color(sx, sy, p.c00, p.c10, p.c01, p.c11);
            float v = b0[sy * p.W + sx];
            if (c == 0) { s0 += v; n0 += 1; }
            else if (c == 1) { s1 += v; n1 += 1; }
            else { s2 += v; n2 += 1; }
        }
    int n = w2 * h2, i = y * w2 + x;
    b1[i] = s0 / n0;
    b1[n + i] = s1 / n1;
    b1[2 * n + i] = s2 / n2;
}

/* RCD (Luis Sanz Rodriguez), the steps of Demosaic.cpp. b0 = cfa (shifted) */
inline void kr_rcd_bvh(KARGS) {
    int x = gx + 3, y = gy + 3, W = p.W;
    if (x >= W - 3 || y >= p.H - 3) return;
    int i = y * W + x;
    int w1 = W, w2 = 2 * W, w3 = 3 * W;
    b1[i] = k_sq((b0[i - w3] - b0[i - w1] - b0[i + w1] + b0[i + w3]) - 3.0f * (b0[i - w2] + b0[i + w2]) + 6.0f * b0[i]);
    b2[i] = k_sq((b0[i - 3] - b0[i - 1] - b0[i + 1] + b0[i + 3]) - 3.0f * (b0[i - 2] + b0[i + 2]) + 6.0f * b0[i]);
}

/* b0 bV, b1 bH -> b2 VH */
inline void kr_rcd_vh(KARGS) {
    int x = gx + 4, y = gy + 4, W = p.W;
    if (x >= W - 4 || y >= p.H - 4) return;
    int i = y * W + x;
    float v = max(1e-10f, b0[i - W] + b0[i] + b0[i + W]);
    float h = max(1e-10f, b1[i - 1] + b1[i] + b1[i + 1]);
    b2[i] = v / (v + h);
}

/* low pass at R / B: b0 cfa -> b1 lpf */
inline void kr_rcd_lpf(KARGS) {
    int x = gx + 1, y = gy + 1, W = p.W;
    if (x >= W - 1 || y >= p.H - 1) return;
    if (k_color(x, y, p.c00, p.c10, p.c01, p.c11) == 1) return;
    int i = y * W + x;
    b1[i] = b0[i] + 0.5f * (b0[i - W] + b0[i + W] + b0[i - 1] + b0[i + 1]) +
            0.25f * (b0[i - W - 1] + b0[i - W + 1] + b0[i + W - 1] + b0[i + W + 1]);
}

inline float k_rcd_disc(DEVC float* VH, int i, int W) {
    float central = VH[i];
    float neigh = 0.25f * (VH[i - W - 1] + VH[i - W + 1] + VH[i + W - 1] + VH[i + W + 1]);
    return fabs(0.5f - central) < fabs(0.5f - neigh) ? neigh : central;
}

/* green at R / B: b0 cfa, b1 lpf, b2 VH -> b3 G */
inline void kr_rcd_green(KARGS) {
    int x = gx + 6, y = gy + 6, W = p.W;
    if (x >= W - 6 || y >= p.H - 6) return;
    if (k_color(x, y, p.c00, p.c10, p.c01, p.c11) == 1) return;
    int i = y * W + x;
    int w1 = W, w2 = 2 * W, w3 = 3 * W, w4 = 4 * W;
    float eps = 1e-5f;
    float c0 = b0[i];
    float nG = eps + fabs(b0[i - w1] - b0[i + w1]) + fabs(c0 - b0[i - w2]) + fabs(b0[i - w1] - b0[i - w3]) +
               fabs(b0[i - w2] - b0[i - w4]);
    float sG = eps + fabs(b0[i - w1] - b0[i + w1]) + fabs(c0 - b0[i + w2]) + fabs(b0[i + w1] - b0[i + w3]) +
               fabs(b0[i + w2] - b0[i + w4]);
    float wG = eps + fabs(b0[i - 1] - b0[i + 1]) + fabs(c0 - b0[i - 2]) + fabs(b0[i - 1] - b0[i - 3]) +
               fabs(b0[i - 2] - b0[i - 4]);
    float eG = eps + fabs(b0[i - 1] - b0[i + 1]) + fabs(c0 - b0[i + 2]) + fabs(b0[i + 1] - b0[i + 3]) +
               fabs(b0[i + 2] - b0[i + 4]);
    float l = b1[i];
    float nE = b0[i - w1] * 2.0f * l / (eps + l + b1[i - w2]);
    float sE = b0[i + w1] * 2.0f * l / (eps + l + b1[i + w2]);
    float wE = b0[i - 1] * 2.0f * l / (eps + l + b1[i - 2]);
    float eE = b0[i + 1] * 2.0f * l / (eps + l + b1[i + 2]);
    float vEst = (sG * nE + nG * sE) / (nG + sG);
    float hEst = (wG * eE + eG * wE) / (eG + wG);
    float d = k_rcd_disc(b2, i, W);
    b3[i] = d * hEst + (1.0f - d) * vEst;
}

/* diagonal discrimination: b0 cfa -> b1 bP, b2 bQ */
inline void kr_rcd_bpq(KARGS) {
    int x = gx + 3, y = gy + 3, W = p.W;
    if (x >= W - 3 || y >= p.H - 3) return;
    int i = y * W + x;
    int w1 = W, w2 = 2 * W, w3 = 3 * W;
    b1[i] = k_sq((b0[i - w3 - 3] - b0[i - w1 - 1] - b0[i + w1 + 1] + b0[i + w3 + 3]) -
                 3.0f * (b0[i - w2 - 2] + b0[i + w2 + 2]) + 6.0f * b0[i]);
    b2[i] = k_sq((b0[i - w3 + 3] - b0[i - w1 + 1] - b0[i + w1 - 1] + b0[i + w3 - 3]) -
                 3.0f * (b0[i - w2 + 2] + b0[i + w2 - 2]) + 6.0f * b0[i]);
}

)
ASTRO_GPU_SOURCE(
/* b0 bP, b1 bQ -> b2 PQ */
inline void kr_rcd_pq(KARGS) {
    int x = gx + 4, y = gy + 4, W = p.W;
    if (x >= W - 4 || y >= p.H - 4) return;
    int i = y * W + x;
    float pp = max(1e-10f, b0[i - W - 1] + b0[i] + b0[i + W + 1]);
    float qq = max(1e-10f, b1[i - W + 1] + b1[i] + b1[i + W - 1]);
    b2[i] = pp / (pp + qq);
}

inline void k_rcd_rb(DEVC float* PQ, DEV float* C, DEVC float* G, int W, int i) {
    int w1 = W, w2 = 2 * W, w3 = 3 * W;
    float eps = 1e-5f;
    float central = PQ[i];
    float neigh = 0.25f * (PQ[i - w1 - 1] + PQ[i - w1 + 1] + PQ[i + w1 - 1] + PQ[i + w1 + 1]);
    float d = fabs(0.5f - central) < fabs(0.5f - neigh) ? neigh : central;
    float nwG = eps + fabs(C[i - w1 - 1] - C[i + w1 + 1]) + fabs(C[i - w1 - 1] - C[i - w3 - 3]) + fabs(G[i] - G[i - w2 - 2]);
    float neG = eps + fabs(C[i - w1 + 1] - C[i + w1 - 1]) + fabs(C[i - w1 + 1] - C[i - w3 + 3]) + fabs(G[i] - G[i - w2 + 2]);
    float swG = eps + fabs(C[i + w1 - 1] - C[i - w1 + 1]) + fabs(C[i + w1 - 1] - C[i + w3 - 3]) + fabs(G[i] - G[i + w2 - 2]);
    float seG = eps + fabs(C[i + w1 + 1] - C[i - w1 - 1]) + fabs(C[i + w1 + 1] - C[i + w3 + 3]) + fabs(G[i] - G[i + w2 + 2]);
    float nwE = C[i - w1 - 1] - G[i - w1 - 1];
    float neE = C[i - w1 + 1] - G[i - w1 + 1];
    float swE = C[i + w1 - 1] - G[i + w1 - 1];
    float seE = C[i + w1 + 1] - G[i + w1 + 1];
    float pEst = (nwG * seE + seG * nwE) / (nwG + seG);
    float qEst = (neG * swE + swG * neE) / (neG + swG);
    C[i] = G[i] + (1.0f - d) * pEst + d * qEst;
}

/* R at B and B at R: b0 PQ, b1 R, b2 G, b3 B */
inline void kr_rcd_rb(KARGS) {
    int x = gx + 6, y = gy + 6;
    if (x >= p.W - 6 || y >= p.H - 6) return;
    int own = k_color(x, y, p.c00, p.c10, p.c01, p.c11);
    if (own == 0) k_rcd_rb(b0, b3, b2, p.W, y * p.W + x);
    if (own == 2) k_rcd_rb(b0, b1, b2, p.W, y * p.W + x);
}

inline void k_rcd_rbg(DEVC float* VH, DEV float* C, DEVC float* G, int W, int i) {
    int w1 = W, w2 = 2 * W, w3 = 3 * W;
    float eps = 1e-5f;
    float d = k_rcd_disc(VH, i, W);
    float nG = eps + fabs(G[i] - G[i - w2]) + fabs(C[i - w1] - C[i + w1]) + fabs(C[i - w1] - C[i - w3]);
    float sG = eps + fabs(G[i] - G[i + w2]) + fabs(C[i + w1] - C[i - w1]) + fabs(C[i + w1] - C[i + w3]);
    float wG = eps + fabs(G[i] - G[i - 2]) + fabs(C[i - 1] - C[i + 1]) + fabs(C[i - 1] - C[i - 3]);
    float eG = eps + fabs(G[i] - G[i + 2]) + fabs(C[i + 1] - C[i - 1]) + fabs(C[i + 1] - C[i + 3]);
    float nE = C[i - w1] - G[i - w1];
    float sE = C[i + w1] - G[i + w1];
    float wE = C[i - 1] - G[i - 1];
    float eE = C[i + 1] - G[i + 1];
    float vEst = (nG * sE + sG * nE) / (nG + sG);
    float hEst = (eG * wE + wG * eE) / (eG + wG);
    C[i] = G[i] + (1.0f - d) * vEst + d * hEst;
}

/* R and B at G: b0 VH, b1 R, b2 G, b3 B */
inline void kr_rcd_rbg(KARGS) {
    int x = gx + 6, y = gy + 6;
    if (x >= p.W - 6 || y >= p.H - 6) return;
    if (k_color(x, y, p.c00, p.c10, p.c01, p.c11) != 1) return;
    k_rcd_rbg(b0, b1, b2, p.W, y * p.W + x);
    k_rcd_rbg(b0, b3, b2, p.W, y * p.W + x);
}

/* b0 R, b1 G, b2 B (shifted) -> b3 planar RGB minus the shift a */
inline void kr_unshift(KARGS) {
    int i = gx;
    if (i >= p.n) return;
    b3[i] = b0[i] - p.a;
    b3[p.n + i] = b1[i] - p.a;
    b3[2 * p.n + i] = b2[i] - p.a;
}

/* colour matrix m0..m8 on planar RGB b0 */
inline void kr_matrix(KARGS) {
    int i = gx, n = p.n;
    if (i >= n) return;
    float r = b0[i], g = b0[n + i], b = b0[2 * n + i];
    b0[i] = p.m0 * r + p.m1 * g + p.m2 * b;
    b0[n + i] = p.m3 * r + p.m4 * g + p.m5 * b;
    b0[2 * n + i] = p.m6 * r + p.m7 * g + p.m8 * b;
}

/* exposure 2^(a + area map b1 (k0 x k1, used when k2)), r channels, k3: display referred */
inline void kr_exposure(KARGS) {
    int x = gx, y = gy, W = p.W, H = p.H;
    if (x >= W || y >= H) return;
    float e = 0.0f;
    if (p.k2 != 0) {
        int cols = p.k0, rows = p.k1;
        float fy = min((float)(rows - 1), max(0.0f, (y + 0.5f) / H * rows - 0.5f));
        int y0 = (int)(fy), y1 = min(rows - 1, y0 + 1);
        float ty = fy - y0;
        float fx = min((float)(cols - 1), max(0.0f, (x + 0.5f) / W * cols - 0.5f));
        int x0 = (int)(fx), x1 = min(cols - 1, x0 + 1);
        float tx = fx - x0;
        e = (1.0f - ty) * ((1.0f - tx) * b1[y0 * cols + x0] + tx * b1[y0 * cols + x1]) +
            ty * ((1.0f - tx) * b1[y1 * cols + x0] + tx * b1[y1 * cols + x1]);
    }
    float gain = exp2(p.a + e);
    int n = W * H, i = y * W + x;
    for (int c = 0; c < p.r; ++c) {
        float v = b0[c * n + i];
        b0[c * n + i] = p.k3 != 0 ? k_lin_to_srgb(k_srgb_to_lin(v) * gain) : v * gain;
    }
}

/* crop / rotate: b0 planar (W x H, r channels) -> b1 (k0 x k1). k2 aligned, k3 flips,
   c00 c10 = integer origin, a b = centre, c d = cos sin */
inline void kr_crop(KARGS) {
    int ow = p.k0, oh = p.k1;
    int u = gx, row = gy;
    if (u >= ow || row >= oh * p.r) return;
    int c = row / oh, v = row - c * oh;
    int uu = (p.k3 & 1) != 0 ? ow - 1 - u : u;
    int vv = (p.k3 & 2) != 0 ? oh - 1 - v : v;
    float val = 0.0f;
    int n = p.W * p.H;
    if (p.k2 != 0) {
        int sx = p.c00 + uu, sy = p.c10 + vv;
        if (sx >= 0 && sy >= 0 && sx < p.W && sy < p.H) val = b0[c * n + sy * p.W + sx];
    } else {
        float lx = uu + 0.5f - ow / 2.0f, ly = vv + 0.5f - oh / 2.0f;
        float sx = p.a + lx * p.c - ly * p.d, sy = p.b + lx * p.d + ly * p.c;
        if (sx >= 0.0f && sy >= 0.0f && sx <= (float)(p.W) && sy <= (float)(p.H)) val = k_cubic(b0 + c * n, p.W, p.H, sx - 0.5f, sy - 0.5f);
    }
    b1[c * ow * oh + v * ow + u] = val;
}

/* ---- resampling (q0 offsets, q1 indices, b1 weights; NaN left out) ------------------------ */

/* rows: b0 (rows H x W) -> b2 (rows H x n) */
inline void kr_resample_h(KARGS) {
    int x = gx, row = gy;
    if (x >= p.n || row >= p.H) return;
    float acc = 0.0f, ws = 0.0f;
    for (int t = q0[x]; t < q0[x + 1]; ++t) {
        float v = b0[row * p.W + q1[t]];
        if (v != v) continue;
        acc += b1[t] * v;
        ws += b1[t];
    }
    b2[row * p.n + x] = ws != 0.0f ? acc / ws : 0.0f;
}

/* columns: b0 (r channels x H x W) -> b2 (r x n x W) */
inline void kr_resample_v(KARGS) {
    int x = gx, row = gy;
    if (x >= p.W || row >= p.n * p.r) return;
    int c = row / p.n, y = row - c * p.n;
    float acc = 0.0f, ws = 0.0f;
    for (int t = q0[y]; t < q0[y + 1]; ++t) {
        float v = b0[(c * p.H + q1[t]) * p.W + x];
        if (v != v) continue;
        acc += b1[t] * v;
        ws += b1[t];
    }
    b2[row * p.W + x] = ws != 0.0f ? acc / ws : 0.0f;
}

/* ---- blurs ------------------------------------------------------------------------------- */

/* Gaussian, rows: b0 src, b1 weights (2r+1), b2 dst */
inline void kr_gauss_h(KARGS) {
    int x = gx, y = gy, w = p.W, r = p.r;
    if (x >= w || y >= p.H) return;
    int row = y * w;
    float acc = 0.0f;
    if (x >= r && x < w - r) {
        for (int i = -r; i <= r; ++i) acc += b1[i + r] * b0[row + x + i];
    } else {
        for (int i = -r; i <= r; ++i) acc += b1[i + r] * b0[row + k_mirror(x + i, w)];
    }
    b2[row + x] = acc;
}

/* columns */
inline void kr_gauss_v(KARGS) {
    int x = gx, y = gy, w = p.W, r = p.r;
    if (x >= w || y >= p.H) return;
    float acc = 0.0f;
    for (int i = -r; i <= r; ++i) acc += b1[i + r] * b0[k_mirror(y + i, p.H) * w + x];
    b2[y * w + x] = acc;
}

/* extended box (a alpha, b 1 / norm), rows: b0 -> b1. One item per row with a running sum (constant time
   per pixel, as the CPU boxPass); the window is added up afresh every k0 pixels, so that the rounding of
   the running sum does not build up */
inline void kr_box_h(KARGS) {
    int y = gx, w = p.W, r = p.r, every = p.k0;
    if (y >= p.H) return;
    int row = y * w;
    float acc = 0.0f;
    int left = 0;
    for (int x = 0; x < w; ++x) {
        if (left == 0) {
            acc = 0.0f;
            for (int i = x - r; i <= x + r; ++i) acc += b0[row + k_mirror(i, w)];
            left = every;
        }
        --left;
        float add = b0[row + k_mirror(x + r + 1, w)];
        b1[row + x] = (acc + p.a * (b0[row + k_mirror(x - r - 1, w)] + add)) * p.b;
        acc += add - b0[row + k_mirror(x - r, w)];
    }
}

/* columns: one item per column (neighbouring items read neighbouring pixels) */
inline void kr_box_v(KARGS) {
    int x = gx, w = p.W, h = p.H, r = p.r, every = p.k0;
    if (x >= w) return;
    float acc = 0.0f;
    int left = 0;
    for (int y = 0; y < h; ++y) {
        if (left == 0) {
            acc = 0.0f;
            for (int i = y - r; i <= y + r; ++i) acc += b0[k_mirror(i, h) * w + x];
            left = every;
        }
        --left;
        float add = b0[k_mirror(y + r + 1, h) * w + x];
        b1[y * w + x] = (acc + p.a * (b0[k_mirror(y - r - 1, h) * w + x] + add)) * p.b;
        acc += add - b0[k_mirror(y - r, h) * w + x];
    }
}

/* running minimum (dark channel), rows: b0 -> b1, window 2r+1, edges repeated */
inline void kr_min_h(KARGS) {
    int x = gx, y = gy, w = p.W, r = p.r;
    if (x >= w || y >= p.H) return;
    int row = y * w;
    float m = b0[row + k_clampi(x - r, 0, w - 1)];
    for (int i = -r + 1; i <= r; ++i) m = min(m, b0[row + k_clampi(x + i, 0, w - 1)]);
    b1[row + x] = m;
}

inline void kr_min_v(KARGS) {
    int x = gx, y = gy, w = p.W, h = p.H, r = p.r;
    if (x >= w || y >= h) return;
    float m = b0[k_clampi(y - r, 0, h - 1) * w + x];
    for (int i = -r + 1; i <= r; ++i) m = min(m, b0[k_clampi(y + i, 0, h - 1) * w + x]);
    b1[y * w + x] = m;
}

/* running maximum (the opening of star enhance), as min_h / min_v */
inline void kr_max_h(KARGS) {
    int x = gx, y = gy, w = p.W, r = p.r;
    if (x >= w || y >= p.H) return;
    int row = y * w;
    float m = b0[row + k_clampi(x - r, 0, w - 1)];
    for (int i = -r + 1; i <= r; ++i) m = max(m, b0[row + k_clampi(x + i, 0, w - 1)]);
    b1[row + x] = m;
}

inline void kr_max_v(KARGS) {
    int x = gx, y = gy, w = p.W, h = p.H, r = p.r;
    if (x >= w || y >= h) return;
    float m = b0[k_clampi(y - r, 0, h - 1) * w + x];
    for (int i = -r + 1; i <= r; ++i) m = max(m, b0[k_clampi(y + i, 0, h - 1) * w + x]);
    b1[y * w + x] = m;
}

/* ---- adjustments (planar RGB b0, plane size n) ------------------------------------------- */

)
ASTRO_GPU_SOURCE(
/* colour temperature: gains m0 m1 m2, k0 display referred */
inline void kr_wb_gain(KARGS) {
    int i = gx, n = p.n;
    if (i >= n) return;
    float g0 = p.m0, g1 = p.m1, g2 = p.m2;
    if (p.k0 != 0) {
        b0[i] = k_lin_to_srgb(k_srgb_to_lin(b0[i]) * g0);
        b0[n + i] = k_lin_to_srgb(k_srgb_to_lin(b0[n + i]) * g1);
        b0[2 * n + i] = k_lin_to_srgb(k_srgb_to_lin(b0[2 * n + i]) * g2);
    } else {
        b0[i] = b0[i] * g0;
        b0[n + i] = b0[n + i] * g1;
        b0[2 * n + i] = b0[2 * n + i] * g2;
    }
}

/* exposure a (multiplier), contrast b, k0 display referred; over all r planes */
inline void kr_expo(KARGS) {
    int j = gx;
    if (j >= p.n * p.r) return;
    float v = p.k0 != 0 ? k_lin_to_srgb(k_srgb_to_lin(b0[j]) * p.a) : b0[j] * p.a;
    if (p.b != 0.0f) {
        float c = min(1.0f, max(0.0f, v));
        v = v + (-p.b * sin(6.2831853f * c) / 6.2831853f);
    }
    b0[j] = max(0.0f, v);
}

inline float k_shoulder(float x, float k) {
    if (x <= k) return x;
    float r = 1.0f - k;
    return k + r * (1.0f - exp(-(x - k) / r));
}

/* display rendering: a = shoulder start k, b = black, r channels */
inline void kr_display(KARGS) {
    int i = gx, n = p.n;
    if (i >= n) return;
    float k = p.a, black = p.b;
    float v[3];
    float m = 0.0f;
    for (int c = 0; c < p.r && c < 3; ++c) {
        v[c] = max(0.0f, b0[c * n + i] - black) / max(1e-6f, 1.0f - black);
        m = max(m, v[c]);
    }
    float g = (k < 1.0f && m > k) ? k_shoulder(m, k) / m : 1.0f;
    for (int c = 0; c < p.r && c < 3; ++c) b0[c * n + i] = k_lin_to_srgb(min(1.0f, v[c] * g));
}

/* luminance: b0 planar RGB -> b1, of (value - black a b c) * gain m0 m1 m2 (1 and 0: as it is) */
inline void kr_luma(KARGS) {
    int i = gx, n = p.n;
    if (i >= n) return;
    b1[i] = k_luma((b0[i] - p.a) * p.m0, (b0[n + i] - p.b) * p.m1, (b0[2 * n + i] - p.c) * p.m2);
}

/* highlights / shadows: b0 L, b1 base -> b2 out. a hi, b sh, c black, d span, k0 use base */
inline void kr_tone_out(KARGS) {
    int i = gx;
    if (i >= p.n) return;
    float hi = p.a, sh = p.b, black = p.c, span = p.d;
    float l = max(0.0f, b0[i]);
    float o = (l - black) / span;
    if (p.k0 != 0) {
        float bb = min(1.0f, max(0.0f, (b1[i] - black) / span));
        float ws = (1.0f - bb) * (1.0f - bb), wh = bb * bb;
        if (sh > 0.0f) o += sh * 0.35f * ws * max(0.0f, 1.0f - o) * min(1.0f, o * 6.0f + 0.1f);
        else o *= 1.0f + sh * 0.6f * ws;
        if (hi < 0.0f) o -= -hi * 0.6f * wh * o * 0.8f;
        else o += hi * 0.5f * wh * max(0.0f, 1.0f - o);
    }
    b2[i] = max(0.0f, o);
}

/* b0 planar RGB, b1 L, b2 out */
inline void kr_tone_apply(KARGS) {
    int i = gx, n = p.n;
    if (i >= n) return;
    float L = b1[i], o = b2[i];
    float r = L > 1e-7f ? b0[i] * (o / L) : o;
    float g = L > 1e-7f ? b0[n + i] * (o / L) : o;
    float b = L > 1e-7f ? b0[2 * n + i] * (o / L) : o;
    k_limit(&r, &g, &b);
    b0[i] = r; b0[n + i] = g; b0[2 * n + i] = b;
}

/* tone curve table k0 (b1: tables of 4097) on plane k1 */
inline void kr_lut_plane(KARGS) {
    int i = gx;
    if (i >= p.n) return;
    int j = p.k1 * p.n + i;
    b0[j] = k_lut(b1 + p.k0 * 4097, b0[j]);
}

/* tone curve table k0 on the luminance, colours kept */
inline void kr_lut_keep(KARGS) {
    int i = gx, n = p.n;
    if (i >= n) return;
    float r = b0[i], g = b0[n + i], b = b0[2 * n + i];
    float Y = k_luma(r, g, b);
    float Yn = k_lut(b1 + p.k0 * 4097, Y);
    if (Y > 1e-7f) {
        float k = Yn / Y;
        b0[i] = min(1.0f, r * k); b0[n + i] = min(1.0f, g * k); b0[2 * n + i] = min(1.0f, b * k);
    } else {
        float v = max(0.0f, Yn);
        b0[i] = v; b0[n + i] = v; b0[2 * n + i] = v;
    }
}

/* saturation a, vibrance b */
inline void kr_vibrance(KARGS) {
    int i = gx, n = p.n;
    if (i >= n) return;
    float r = b0[i], g = b0[n + i], b = b0[2 * n + i];
    float L = k_luma(r, g, b);
    float mx = max(r, max(g, b)), mn = min(r, min(g, b));
    float s = mx > 1e-6f ? (mx - mn) / mx : 0.0f;
    float k = 1.0f + p.a;
    k *= 1.0f + p.b * (p.b > 0.0f ? (1.0f - s) * (1.0f - s) : 1.0f);
    k = max(0.0f, k);
    r = L + (r - L) * k; g = L + (g - L) * k; b = L + (b - L) * k;
    k_limit(&r, &g, &b);
    b0[i] = max(0.0f, r); b0[n + i] = max(0.0f, g); b0[2 * n + i] = max(0.0f, b);
}

inline float k_unsharp(float L, float blur, float amount, float thr) {
    float d = L - blur;
    float g = thr > 0.0f ? min(1.0f, max(0.0f, (fabs(d) - thr) / thr)) : 1.0f;
    return L + amount * d * g;
}

/* sharpen the luminance: b0 planar RGB, b1 L, b2 blur(L), b3 floor (k0: dark rings kept back);
   a amount, b threshold; the change times m0 m1 m2 (1 / gain) is added to R, G, B */
inline void kr_sharpen_l(KARGS) {
    int i = gx, n = p.n;
    if (i >= n) return;
    float L = b1[i];
    float o = k_unsharp(L, b2[i], p.a, p.b);
    if (p.k0 != 0) o = max(o, min(L, b3[i]));
    float d = o - L;
    b0[i] += d * p.m0; b0[n + i] += d * p.m1; b0[2 * n + i] += d * p.m2;
}

/* sharpen plane k0 of b0 with its blur b1, b2 floor (k1: dark rings kept back) */
inline void kr_sharpen_p(KARGS) {
    int i = gx;
    if (i >= p.n) return;
    int j = p.k0 * p.n + i;
    float v = b0[j];
    float o = k_unsharp(v, b1[i], p.a, p.b);
    if (p.k1 != 0) o = max(o, min(v, b2[i]));
    b0[j] = o;
}

/* clarity: b0 planar (r channels), b1 L, b2 blur(L); a = amount * 1.2 */
inline void kr_clarity(KARGS) {
    int i = gx, n = p.n;
    if (i >= n) return;
    float L = b1[i];
    float l = min(1.0f, max(0.0f, L));
    float mid = 4.0f * l * (1.0f - l);
    float delta = p.a * mid * (L - b2[i]);
    for (int c = 0; c < p.r; ++c) b0[c * n + i] = max(0.0f, b0[c * n + i] + delta);
}

/* dehaze < 0 (add haze): a amount, airlight m0 m1 m2 */
inline void kr_dehaze_add(KARGS) {
    int j = gx, n = p.n;
    if (j >= 3 * n) return;
    int c = j / n;
    float A = c == 0 ? p.m0 : (c == 1 ? p.m1 : p.m2);
    b0[j] += p.a * (A - b0[j]);
}

/* the colour noise of a development (tl::detail::calmColour): b0 the frame, b1 the same blurred; a = the least level */
inline void kr_calm(KARGS) {
    int i = gx, n = p.n;
    if (i >= n) return;
    float gw = b1[n + i], d = b0[n + i] - gw;
    float t = min(1.0f, max(0.0f, d / (0.3f * max(0.0f, gw) + 0.015f) - 1.0f));
    float keep = t * t * (3.0f - 2.0f * t);
    for (int c = 0; c < 3; c += 2) {
        float w = b1[c * n + i];
        float k = min(3.0f, max(0.0f, (w + p.a) / max(1e-6f, gw + p.a)));
        float v = w + k * d;
        b0[c * n + i] = v + keep * (b0[c * n + i] - v);
    }
}

/* the colours as they look (SeenColour): k0 black a b c and gains d e f, k1 matrix m0..m8 */
inline void kr_seen_to(KARGS) {
    int i = gx, n = p.n;
    if (i >= n) return;
    float r = b0[i], g = b0[n + i], b = b0[2 * n + i];
    if (p.k0 != 0) { r = (r - p.a) * p.d; g = (g - p.b) * p.e; b = (b - p.c) * p.f; }
    if (p.k1 != 0) {
        float rr = p.m0 * r + p.m1 * g + p.m2 * b;
        float gg = p.m3 * r + p.m4 * g + p.m5 * b;
        float bb = p.m6 * r + p.m7 * g + p.m8 * b;
        r = rr; g = gg; b = bb;
    }
    b0[i] = r; b0[n + i] = g; b0[2 * n + i] = b;
}

/* back: k1 inverse matrix m0..m8, k0 / gains d e f + black a b c */
inline void kr_seen_from(KARGS) {
    int i = gx, n = p.n;
    if (i >= n) return;
    float r = b0[i], g = b0[n + i], b = b0[2 * n + i];
    if (p.k1 != 0) {
        float rr = p.m0 * r + p.m1 * g + p.m2 * b;
        float gg = p.m3 * r + p.m4 * g + p.m5 * b;
        float bb = p.m6 * r + p.m7 * g + p.m8 * b;
        r = rr; g = gg; b = bb;
    }
    if (p.k0 != 0) { r = r / p.d + p.a; g = g / p.e + p.b; b = b / p.f + p.c; }
    b0[i] = r; b0[n + i] = g; b0[2 * n + i] = b;
}

/* dark channel: b0 planar RGB -> b1 */
inline void kr_dark(KARGS) {
    int i = gx, n = p.n;
    if (i >= n) return;
    b1[i] = min(b0[i] / p.m0, min(b0[n + i] / p.m1, b0[2 * n + i] / p.m2));
}

/* dehaze: b0 planar RGB, b1 transmission; a omega, airlight m0 m1 m2 */
inline void kr_dehaze_apply(KARGS) {
    int j = gx, n = p.n;
    if (j >= 3 * n) return;
    int c = j / n, i = j - c * n;
    float A = c == 0 ? p.m0 : (c == 1 ? p.m1 : p.m2);
    float tr = max(0.15f, 1.0f - p.a * b1[i]);
    b0[j] = max(0.0f, (b0[j] - A) / tr + A);
}

)
ASTRO_GPU_SOURCE(
/* ---- star enhance -------------------------------------------------------------------------- */

/* the mean of the colours (planar RGB b0 -> b1; the luminance of the CPU star detection) */
inline void kr_mean3(KARGS) {
    int i = gx, n = p.n;
    if (i >= n) return;
    b1[i] = (b0[i] + b0[n + i] + b0[2 * n + i]) / 3.0f;
}

/* b1 = min(b0, b1) */
inline void kr_min2(KARGS) {
    int i = gx;
    if (i >= p.n) return;
    b1[i] = min(b0[i], b1[i]);
}

/* the faint stars lifted: plane k0 of b0 (planar RGB) += gain b3 * (value - max(background b1, opening b2)) */
inline void kr_star_add(KARGS) {
    int i = gx, n = p.n;
    if (i >= n) return;
    float g = b3[i];
    if (g > 0.0f) {
        int j = p.k0 * n + i;
        float v = b0[j];
        b0[j] = v + g * max(0.0f, v - max(b1[i], b2[i]));
    }
}
)
