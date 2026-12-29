#include "render.hpp"
#include "font_cousine.h"
#include "imgui.h"
#include "parallel.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <numeric>

static const float PI = 3.14159265f;
static float clamp01(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
static float mixf(float a, float b, float t) { return a + (b - a) * t; }
static uint8_t u8(float x) { return x <= 0 ? 0 : x >= 255 ? 255 : (uint8_t)(x + 0.5f); }
static float lum(float r, float g, float b) { return 0.299f * r + 0.587f * g + 0.114f * b; }
static float smooth(float a, float b, float x) { x = clamp01((x - a) / std::max(1e-6f, b - a)); return x * x * (3 - 2 * x); }
static float wrap1(float x) { return x - std::floor(x); }

uint32_t hash32(uint32_t a, uint32_t b, uint32_t c) {
    uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA77u ^ (c + 0x165667B1u) * 0xC2B2AE3Du;
    h ^= h >> 15; h *= 0x2C1B3C6Du;
    h ^= h >> 12; h *= 0x297A2D39u;
    return h ^ h >> 15;
}
static float rnd(uint32_t a, uint32_t b = 0, uint32_t c = 0) { return (hash32(a, b, c) >> 8) / 16777216.0f; }
static float noise1(float x, uint32_t seed) {      // smooth, -1..1
    float f = std::floor(x), t = smooth(0, 1, x - f);
    return mixf(rnd(seed, (uint32_t)(int)f), rnd(seed, (uint32_t)((int)f + 1)), t) * 2 - 1;
}

// ---------------------------------------------------------------- resizing and blur

Image resizeArea(const Image& in, int w, int h) {
    if (w == in.w && h == in.h) return in;
    Image out(w, h);
    bool up = w > in.w || h > in.h;
    float sx = (float)in.w / w, sy = (float)in.h / h;
    parallelFor(h, [&](int a, int b) {
        for (int y = a; y < b; y++) for (int x = 0; x < w; x++) {
            float s[4] = {0, 0, 0, 0}, n = 0, al = 0;
            // Covered source area; enlarging interpolates between neighbors instead.
            float x0 = x * sx, x1 = x0 + sx, y0 = y * sy, y1 = y0 + sy;
            if (up) { float cx = (x0 + x1) / 2, cy = (y0 + y1) / 2; x0 = cx - 0.5f; x1 = cx + 0.5f; y0 = cy - 0.5f; y1 = cy + 0.5f; }
            for (int j = (int)std::floor(y0); j < y1; j++) {
                float wy = std::min(y1, j + 1.f) - std::max(y0, (float)j);
                if (wy <= 0) continue;
                const Px* r = in.row(std::clamp(j, 0, in.h - 1));
                for (int i = (int)std::floor(x0); i < x1; i++) {
                    float k = wy * (std::min(x1, i + 1.f) - std::max(x0, (float)i));
                    if (k <= 0) continue;
                    Px p = r[std::clamp(i, 0, in.w - 1)];
                    float q = k * (p.a + 0.01f);
                    s[0] += p.r * q; s[1] += p.g * q; s[2] += p.b * q; al += q; s[3] += p.a * k; n += k;
                }
            }
            out.row(y)[x] = Px{u8(s[0] / al), u8(s[1] / al), u8(s[2] / al), u8(s[3] / n)};
        }
    });
    return out;
}

static void boxPass(const std::vector<float>& in, std::vector<float>& out, int w, int h, int r) {     // blurs rows, writes transposed
    float k = 1.0f / (2 * r + 1);
    parallelFor(h, [&](int a, int b) {
        for (int y = a; y < b; y++) {
            const float* p = &in[(size_t)y * w];
            double s = 0;
            for (int i = -r; i <= r; i++) s += p[std::clamp(i, 0, w - 1)];
            for (int x = 0; x < w; x++) {
                out[(size_t)x * h + y] = (float)s * k;
                s += p[std::min(w - 1, x + r + 1)] - p[std::max(0, x - r)];
            }
        }
    });
}
static void blur(std::vector<float>& v, int w, int h, float radius) {       // three boxes, close to a Gaussian
    if (radius < 0.3f) return;
    std::vector<float> t(v.size());
    for (int n = 0; n < 3; n++) {
        int r = (int)((radius * 1.8f + n) / 3 + 0.34f);
        if (r < 1) r = n == 0 ? 1 : 0;
        if (r < 1) continue;
        boxPass(v, t, w, h, r);
        boxPass(t, v, h, w, r);
    }
}

// ---------------------------------------------------------------- stage A: adjust

// Flood in from the frame across small steps in color, on a reduced copy so soft edges become clear ones.
static std::vector<uint8_t> findBackground(const Planes& p, float tol) {
    int k = std::max(1, (std::max(p.w, p.h) + 299) / 300), w = std::max(1, p.w / k), h = std::max(1, p.h / k);
    std::vector<float> c[3];
    for (int ch = 0; ch < 3; ch++) {
        c[ch].assign((size_t)w * h, 0);
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            float s = 0;
            for (int j = 0; j < k; j++) for (int i = 0; i < k; i++) s += p.c[ch][(size_t)(y * k + j) * p.w + x * k + i];
            c[ch][(size_t)y * w + x] = s / (k * k);
        }
    }
    float mean[3] = {0, 0, 0}; int n = 0;
    std::vector<uint8_t> in((size_t)w * h, 0);
    std::vector<int> st;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) if (!x || !y || x == w - 1 || y == h - 1) {
        for (int ch = 0; ch < 3; ch++) mean[ch] += c[ch][(size_t)y * w + x];
        n++;
    }
    for (float& m : mean) m /= n;
    auto dist = [&](int i, const float* q) { float s = 0; for (int ch = 0; ch < 3; ch++) s = std::max(s, std::fabs(c[ch][i] - q[ch])); return s; };
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) if (!x || !y || x == w - 1 || y == h - 1) {
        int i = y * w + x;
        if (!in[i] && dist(i, mean) < tol * 1.2f) { in[i] = 1; st.push_back(i); }
    }
    while (!st.empty()) {
        int i = st.back(); st.pop_back();
        int x = i % w, y = i / w;
        float q[3] = {c[0][i], c[1][i], c[2][i]};
        const int nb[4][2] = {{x - 1, y}, {x + 1, y}, {x, y - 1}, {x, y + 1}};
        for (auto& m : nb) {
            if (m[0] < 0 || m[1] < 0 || m[0] >= w || m[1] >= h) continue;
            int j = m[1] * w + m[0];
            if (!in[j] && dist(j, q) < tol * 0.22f && dist(j, mean) < tol * 2) { in[j] = 1; st.push_back(j); }
        }
    }
    std::vector<uint8_t> out((size_t)p.w * p.h);
    parallelFor(p.h, [&](int a, int b) {
        for (int y = a; y < b; y++) for (int x = 0; x < p.w; x++) {     // bilinear, so the outline isn't blocky
            float fx = std::clamp((x + 0.5f) / k - 0.5f, 0.f, w - 1.f), fy = std::clamp((y + 0.5f) / k - 0.5f, 0.f, h - 1.f);
            int ix = std::min((int)fx, std::max(0, w - 2)), iy = std::min((int)fy, std::max(0, h - 2)), ix1 = std::min(ix + 1, w - 1), iy1 = std::min(iy + 1, h - 1);
            float m = mixf(mixf(in[(size_t)iy * w + ix], in[(size_t)iy * w + ix1], fx - ix), mixf(in[(size_t)iy1 * w + ix], in[(size_t)iy1 * w + ix1], fx - ix), fy - iy);
            out[(size_t)y * p.w + x] = m > 0.5f;
        }
    });
    return out;
}

static std::shared_ptr<Planes> adjust(const Image& src, const Settings& s) {
    int px = std::max(1, s.i(P_PIXEL));
    Image small = px > 1 ? Image() : src;
    int gw = (src.w + px - 1) / px, gh = (src.h + px - 1) / px;
    if (px > 1) {
        small = Image(gw, gh);
        parallelFor(gh, [&](int a, int b) {
            for (int y = a; y < b; y++) for (int x = 0; x < gw; x++) {
                int s4[4] = {0, 0, 0, 0}, n = 0;
                for (int j = y * px; j < std::min(src.h, (y + 1) * px); j++) for (int i = x * px; i < std::min(src.w, (x + 1) * px); i++) {
                    Px q = src.row(j)[i];
                    s4[0] += q.r; s4[1] += q.g; s4[2] += q.b; s4[3] += q.a; n++;
                }
                small.row(y)[x] = Px{(uint8_t)(s4[0] / n), (uint8_t)(s4[1] / n), (uint8_t)(s4[2] / n), (uint8_t)(s4[3] / n)};
            }
        });
    }
    auto p = std::make_shared<Planes>();
    p->w = gw; p->h = gh;
    size_t n = (size_t)gw * gh;
    for (auto& c : p->c) c.resize(n);
    p->tone.resize(n);
    p->cut.assign(n, 0);
    for (size_t i = 0; i < n; i++) {
        Px q = small.p[i];
        p->c[0][i] = q.r / 255.f; p->c[1][i] = q.g / 255.f; p->c[2][i] = q.b / 255.f;
        if (q.a < 128) p->cut[i] = 2;
    }
    if (s.on(P_CUT)) {
        auto bg = findBackground(*p, s[P_CUTTOL]);
        for (size_t i = 0; i < n; i++) if (bg[i] && !p->cut[i]) p->cut[i] = 1;
    }
    float br = s[P_BLUR] / px;
    for (auto& c : p->c) blur(c, gw, gh, br);
    if (s[P_SHARP] > 0) for (auto& c : p->c) {
        std::vector<float> b = c;
        blur(b, gw, gh, 1.5f);
        for (size_t i = 0; i < n; i++) c[i] = c[i] + (c[i] - b[i]) * s[P_SHARP] * 1.5f;
    }
    float lo = 0, hi = 1;
    if (s.on(P_AUTO)) {
        std::vector<uint32_t> hist(256, 0);
        uint64_t total = 0;
        for (size_t i = 0; i < n; i++) if (!p->cut[i]) { hist[(int)(clamp01(lum(p->c[0][i], p->c[1][i], p->c[2][i])) * 255)]++; total++; }
        uint64_t acc = 0; int a = 0, b = 255;
        for (; a < 255 && (acc += hist[a]) < total / 100; a++) {}
        acc = 0;
        for (; b > 0 && (acc += hist[b]) < total / 100; b--) {}
        if (b > a + 4) { lo = a / 255.f; hi = b / 255.f; }
    }
    float co = s[P_CONTRAST], k = co >= 0 ? 1 + co * 4 : 1 + co, bri = s[P_BRIGHT], ga = 1 / s[P_GAMMA], sat = s[P_SATURATION];
    bool neg = s.on(P_NEGATIVE);
    parallelFor(gh, [&](int a, int b) {
        for (size_t i = (size_t)a * gw; i < (size_t)b * gw; i++) {
            float v[3];
            for (int ch = 0; ch < 3; ch++) {
                float x = clamp01((p->c[ch][i] - lo) / (hi - lo));
                if (ga != 1) x = std::pow(x, ga);
                v[ch] = (x - 0.5f) * k + 0.5f + bri;
            }
            float l = lum(v[0], v[1], v[2]);
            for (int ch = 0; ch < 3; ch++) { float x = clamp01(l + (v[ch] - l) * sat); p->c[ch][i] = neg ? 1 - x : x; }
            p->tone[i] = lum(p->c[0][i], p->c[1][i], p->c[2][i]);
        }
    });
    return p;
}

// ---------------------------------------------------------------- colors

static Px toPx(uint32_t c) { return Px{(uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c, 255}; }
static uint32_t toRgb(Px p) { return (uint32_t)p.r << 16 | (uint32_t)p.g << 8 | p.b; }

std::vector<uint32_t> rampColors(const Settings& s) {
    std::vector<uint32_t> c;
    int mode = s.i(P_CMODE);
    if (mode == C_PALETTE) c = kPalettes[std::min((size_t)s.i(P_PALETTE), kPalettes.size() - 1)].colors;
    else if (mode == C_GRADIENT) {
        int n = std::max(2, s.i(P_LEVELS)), m = (int)s.colors.size();
        for (int i = 0; i < n; i++) {
            float t = (float)i / (n - 1) * (m - 1);
            int a = std::min((int)t, m - 2);
            Px p = toPx(s.colors[a]), q = toPx(s.colors[a + 1]);
            c.push_back(toRgb(Px{u8(mixf(p.r, q.r, t - a)), u8(mixf(p.g, q.g, t - a)), u8(mixf(p.b, q.b, t - a)), 255}));
        }
    } else if (mode == C_RGB) {
        int L = std::max(2, s.i(P_RGBLEVELS));
        for (int r = 0; r < L; r++) for (int g = 0; g < L; g++) for (int b = 0; b < L; b++)
            c.push_back((uint32_t)(r * 255 / (L - 1)) << 16 | (uint32_t)(g * 255 / (L - 1)) << 8 | (uint32_t)(b * 255 / (L - 1)));
        return c;
    } else c = s.colors;
    if (mode == C_PALETTE) std::stable_sort(c.begin(), c.end(), [](uint32_t a, uint32_t b) {
        Px p = toPx(a), q = toPx(b);
        return lum(p.r, p.g, p.b) < lum(q.r, q.g, q.b);
    });
    if (s.on(P_FLIP) && s.i(P_MATCH) == 0) std::reverse(c.begin(), c.end());
    return c;
}

struct Quant {
    enum { Tone, Rgb, Near } kind;
    int L;                          // tones, or levels per channel
    std::vector<float> pal;         // Near: r, g, b per color
    int nearest(const float* v, int skip = -1) const {
        int best = 0; float bd = 1e9f;
        for (int i = 0; i < (int)pal.size() / 3; i++) {
            if (i == skip) continue;
            float r = v[0] - pal[i * 3], g = v[1] - pal[i * 3 + 1], b = v[2] - pal[i * 3 + 2];
            float d = 0.35f * r * r + 0.5f * g * g + 0.25f * b * b;
            if (d < bd) { bd = d; best = i; }
        }
        return best;
    }
};
static int level(float x, int L) { return std::clamp((int)std::floor(x * (L - 1) + 0.5f), 0, L - 1); }

// ---------------------------------------------------------------- stage B: ordered and diffusion

// 64x64 blue noise by void-and-cluster, built once.
static const std::vector<float>& blueNoise() {
    static const std::vector<float> table = [] {
        const int N = 64, T = N * N;
        std::vector<float> g(T), e(T, 0);
        for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
            float dx = (float)std::min(x, N - x), dy = (float)std::min(y, N - y);
            g[y * N + x] = std::exp(-(dx * dx + dy * dy) / (2 * 1.5f * 1.5f));
        }
        std::vector<uint8_t> on(T, 0);
        auto add = [&](int i, float k) {
            int px = i % N, py = i / N;
            for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) e[y * N + x] += k * g[((y - py) & (N - 1)) * N + ((x - px) & (N - 1))];
        };
        auto pick = [&](bool filled) {     // tightest cluster among filled, or largest void among empty
            int b = -1;
            for (int i = 0; i < T; i++) if (on[i] == filled && (b < 0 || (filled ? e[i] > e[b] : e[i] < e[b]))) b = i;
            return b;
        };
        int ones = 0;
        for (uint32_t k = 0; ones < T / 10; k++) { int i = (int)(hash32(k, 77) % T); if (!on[i]) { on[i] = 1; add(i, 1); ones++; } }
        for (int it = 0; it < 2000; it++) {
            int c = pick(true); on[c] = 0; add(c, -1);
            int v = pick(false); on[v] = 1; add(v, 1);
            if (v == c) break;
        }
        std::vector<int> rank(T);
        auto on0 = on; auto e0 = e;
        for (int r = ones - 1; r >= 0; r--) { int c = pick(true); on[c] = 0; add(c, -1); rank[c] = r; }
        on = on0; e = e0;
        for (int r = ones; r < T; r++) { int v = pick(false); on[v] = 1; add(v, 1); rank[v] = r; }
        std::vector<float> out(T);
        for (int i = 0; i < T; i++) out[i] = (rank[i] + 0.5f) / T;
        return out;
    }();
    return table;
}

static float orderedThreshold(int engine, int x, int y, uint32_t seed) {
    static const uint8_t b2[4] = {0, 2, 3, 1};
    // Ink grows from the middle of each 8x8 tile, with a second dot diagonally opposite.
    static const uint8_t cluster[64] = {24,10,12,26,35,47,49,37, 8,0,2,14,45,59,61,51, 22,6,4,16,43,57,63,53, 30,20,18,28,33,41,55,39,
                                        34,46,48,36,25,11,13,27, 44,58,60,50,9,1,3,15, 42,56,62,52,23,7,5,17, 32,40,54,38,31,21,19,29};
    if (engine == E_RANDOM) return rnd(seed, x, y);
    if (engine == E_BLUE) return blueNoise()[(y & 63) * 64 + (x & 63)];
    if (engine == E_CLUSTER) return (cluster[(y & 7) * 8 + (x & 7)] + 0.5f) / 64;
    int bits = engine == E_BAYER2 ? 1 : engine == E_BAYER4 ? 2 : engine == E_BAYER8 ? 3 : 0;
    if (!bits) return 0.5f;
    int v = 0;
    for (int b = 0; b < bits; b++) v = v * 4 + b2[(y >> b & 1) * 2 + (x >> b & 1)];
    return (v + 0.5f) / (1 << 2 * bits);
}

struct Tap { int dx, dy; float w; };
static std::vector<Tap> kernel(int e) {
    switch (e) {
        case E_FLOYD: return {{1,0,7/16.f},{-1,1,3/16.f},{0,1,5/16.f},{1,1,1/16.f}};
        case E_FALSEFLOYD: return {{1,0,3/8.f},{0,1,3/8.f},{1,1,2/8.f}};
        case E_ATKINSON: return {{1,0,1/8.f},{2,0,1/8.f},{-1,1,1/8.f},{0,1,1/8.f},{1,1,1/8.f},{0,2,1/8.f}};
        case E_BURKES: return {{1,0,8/32.f},{2,0,4/32.f},{-2,1,2/32.f},{-1,1,4/32.f},{0,1,8/32.f},{1,1,4/32.f},{2,1,2/32.f}};
        case E_STUCKI: return {{1,0,8/42.f},{2,0,4/42.f},{-2,1,2/42.f},{-1,1,4/42.f},{0,1,8/42.f},{1,1,4/42.f},{2,1,2/42.f},{-2,2,1/42.f},{-1,2,2/42.f},{0,2,4/42.f},{1,2,2/42.f},{2,2,1/42.f}};
        case E_SIERRA: return {{1,0,5/32.f},{2,0,3/32.f},{-2,1,2/32.f},{-1,1,4/32.f},{0,1,5/32.f},{1,1,4/32.f},{2,1,2/32.f},{-1,2,2/32.f},{0,2,3/32.f},{1,2,2/32.f}};
        case E_SIERRA2: return {{1,0,4/16.f},{2,0,3/16.f},{-2,1,1/16.f},{-1,1,2/16.f},{0,1,3/16.f},{1,1,2/16.f},{2,1,1/16.f}};
        case E_SIERRALITE: return {{1,0,2/4.f},{-1,1,1/4.f},{0,1,1/4.f}};
        default: return {{1,0,7/48.f},{2,0,5/48.f},{-2,1,3/48.f},{-1,1,5/48.f},{0,1,7/48.f},{1,1,5/48.f},{2,1,3/48.f},{-2,2,1/48.f},{-1,2,3/48.f},{0,2,5/48.f},{1,2,3/48.f},{2,2,1/48.f}};
    }
}

static void ditherOrdered(const Planes& p, const Settings& s, const Quant& q, std::vector<uint16_t>& idx) {
    int e = s.i(P_ENGINE);
    float amt = e == E_THRESHOLD ? 0 : s[P_STRENGTH], bias = s[P_CUTOFF];
    uint32_t seed = (uint32_t)s.i(P_SEED);
    if (e == E_BLUE) blueNoise();
    float spread = q.kind == Quant::Near ? 1.0f / std::cbrt((float)std::max<size_t>(2, q.pal.size() / 3)) : 1.0f / (q.L - 1);
    parallelFor(p.h, [&](int a, int b) {
        for (int y = a; y < b; y++) for (int x = 0; x < p.w; x++) {
            size_t i = (size_t)y * p.w + x;
            float t = (orderedThreshold(e, x, y, seed) - 0.5f) * amt * spread + bias;
            if (q.kind == Quant::Tone) idx[i] = (uint16_t)level(p.tone[i] + t, q.L);
            else {
                float v[3] = {p.c[0][i] + t, p.c[1][i] + t, p.c[2][i] + t};
                idx[i] = (uint16_t)(q.kind == Quant::Rgb ? (level(v[0], q.L) * q.L + level(v[1], q.L)) * q.L + level(v[2], q.L) : q.nearest(v));
            }
        }
    });
}

static void ditherDiffuse(const Planes& p, const Settings& s, const Quant& q, std::vector<uint16_t>& idx) {
    auto taps = kernel(s.i(P_ENGINE));
    float amt = s[P_STRENGTH], bias = s[P_CUTOFF];
    bool serp = s.on(P_SERPENTINE);
    int chans = q.kind == Quant::Tone ? 1 : 3, w = p.w, pad = 2;
    size_t stride = (size_t)(w + 2 * pad) * chans;
    std::vector<float> err[3];
    for (auto& r : err) r.assign(stride, 0);
    for (int y = 0; y < p.h; y++) {
        bool back = serp && (y & 1);
        for (int k = 0; k < w; k++) {
            int x = back ? w - 1 - k : k;
            size_t i = (size_t)y * w + x;
            float v[3], o[3];
            for (int c = 0; c < chans; c++)
                // The clamp stops error piling up where the palette can't reach the color.
                v[c] = (chans == 1 ? p.tone[i] : p.c[c][i]) + bias + std::clamp(err[0][(x + pad) * chans + c], -1.f, 1.f);
            if (q.kind == Quant::Tone) { int l = level(v[0], q.L); idx[i] = (uint16_t)l; o[0] = (float)l / (q.L - 1); }
            else if (q.kind == Quant::Rgb) {
                int l = 0;
                for (int c = 0; c < 3; c++) { int m = level(v[c], q.L); l = l * q.L + m; o[c] = (float)m / (q.L - 1); }
                idx[i] = (uint16_t)l;
            } else { int l = q.nearest(v); idx[i] = (uint16_t)l; for (int c = 0; c < 3; c++) o[c] = q.pal[l * 3 + c]; }
            for (int c = 0; c < chans; c++) {
                float e = (v[c] - o[c]) * amt;
                for (auto& t : taps) err[t.dy][(x + pad + (back ? -t.dx : t.dx)) * chans + c] += e * t.w;
            }
        }
        std::swap(err[0], err[1]); std::swap(err[1], err[2]);
        std::fill(err[2].begin(), err[2].end(), 0.f);
    }
}

// ---------------------------------------------------------------- stage B: engines that draw marks

// Marks sit on one end of the palette; the rest of the palette colors them by tone.
struct Marks {
    const Planes& p;
    const Quant& q;
    bool inv;
    int n, bg;
    Marks(const Planes& p_, const Quant& q_, bool inv_, int colors) : p(p_), q(q_), inv(inv_), n(colors), bg(inv_ ? colors - 1 : 0) {}
    float ink(float t) const { return inv ? 1 - t : t; }         // how much mark a tone wants
    uint16_t color(size_t i, float t) const {
        if (q.kind == Quant::Tone) {
            int k = std::min(n - 2, (int)(clamp01(ink(t)) * (n - 1)));
            return (uint16_t)(inv ? n - 2 - k : 1 + k);
        }
        float v[3] = {p.c[0][i], p.c[1][i], p.c[2][i]};
        if (q.kind == Quant::Near) return (uint16_t)q.nearest(v, bg);
        float m = inv ? std::min({v[0], v[1], v[2]}) : std::max({v[0], v[1], v[2]});     // full-strength ink; mark size carries the tone
        for (float& x : v) x = inv ? (m < 0.98f ? (x - m) / (1 - m) : 1) : (m > 0.02f ? x / m : 0);
        int c = (level(v[0], q.L) * q.L + level(v[1], q.L)) * q.L + level(v[2], q.L);
        return (uint16_t)(c == bg ? (inv ? 0 : n - 1) : c);
    }
};

static void drawHalftone(const Planes& p, const Settings& s, const Marks& m, std::vector<uint16_t>& idx) {
    float cell = std::max(2.f, s[P_CELL]), scale = s[P_DOTSCALE], bias = s[P_CUTOFF];
    int shape = s.i(P_DOTSHAPE);
    float an = s[P_DOTANGLE] * PI / 180, ca = std::cos(an), sa = std::sin(an);
    std::vector<float> tone = p.tone;
    blur(tone, p.w, p.h, cell * 0.3f);
    parallelFor(p.h, [&](int a, int b) {
        for (int y = a; y < b; y++) for (int x = 0; x < p.w; x++) {
            float u = (x + 0.5f) * ca + (y + 0.5f) * sa, v = -(x + 0.5f) * sa + (y + 0.5f) * ca;
            int cu = (int)std::floor(u / cell), cv = (int)std::floor(v / cell);
            float best = 0; size_t at = 0; float bt = 0;
            for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) {       // big dots reach into neighboring cells
                float mu = (cu + i + 0.5f) * cell, mv = (cv + j + 0.5f) * cell;
                int sx = std::clamp((int)(mu * ca - mv * sa), 0, p.w - 1), sy = std::clamp((int)(mu * sa + mv * ca), 0, p.h - 1);
                size_t k = (size_t)sy * p.w + sx;
                float t = tone[k] + bias, ink = clamp01(m.ink(t));
                float du = std::fabs(u - mu) / cell, dv = std::fabs(v - mv) / cell, d, r;
                switch (shape) {        // radius chosen so the dot's area equals the tone
                    case 1: d = std::max(du, dv); r = 0.5f * std::sqrt(ink); break;
                    case 2: d = du + dv; r = ink <= 0.5f ? std::sqrt(ink / 2) : 1 - std::sqrt((1 - ink) / 2); break;
                    case 3: if (j == 0 && i == 0) { d = dv; r = 0.5f * ink; } else { d = 1; r = 0; } break;
                    default: d = std::sqrt(du * du + dv * dv); r = ink < 0.785f ? std::sqrt(ink / PI) : 0.5f + 0.2072f * (1 - std::sqrt((1 - ink) / 0.215f));
                }
                r *= scale;
                if (r - d > best) { best = r - d; at = k; bt = t; }
            }
            if (best > 0) idx[(size_t)y * p.w + x] = m.color(at, bt);
        }
    });
}

static bool dotGrid(int x, int y, int size) {       // round dots on a square grid, one empty pixel between
    float c = (size - 1) * 0.5f, dx = x % size - c, dy = y % size - c, r = std::max(0.5f, size * 0.5f - 0.45f);
    return dx * dx + dy * dy <= r * r;
}

static void drawContour(const Planes& p, const Settings& s, const Marks& m, std::vector<uint16_t>& idx) {
    std::vector<float> tone = p.tone;
    blur(tone, p.w, p.h, s[P_SMOOTH]);
    float n = s[P_DENSITY], th = s[P_PHASEW], bias = s[P_CUTOFF];
    bool dots = s.on(P_DOTTED); int ds = std::max(2, s.i(P_DOTSIZE));
    parallelFor(p.h, [&](int a, int b) {
        for (int y = a; y < b; y++) for (int x = 0; x < p.w; x++) {
            size_t i = (size_t)y * p.w + x;
            float t = tone[i] + bias;
            // The first half step stays clear, so flat black (or white paper) doesn't fill in.
            float ph = m.ink(t) * n;
            if (ph < 0.5f || std::fabs(wrap1(ph) - 0.5f) * 2 > th) continue;
            if (dots && !dotGrid(x, y, ds)) continue;
            idx[i] = m.color(i, t);
        }
    });
}

static void drawBeam(const Planes& p, const Settings& s, const Marks& m, std::vector<uint16_t>& idx) {
    std::vector<float> tone = p.tone;
    blur(tone, p.w, p.h, s[P_SMOOTH]);
    float gap = std::max(2.f, s[P_SPACING]), th = s[P_THICK], bend = s[P_BEND], tw = s[P_TONEWIDTH], flux = s[P_FLUX], bias = s[P_CUTOFF];
    int dir = s.i(P_DIR); uint32_t seed = (uint32_t)s.i(P_SEED);
    bool dots = s.on(P_DOTTED); int ds = std::max(2, s.i(P_DOTSIZE));
    parallelFor(p.h, [&](int a, int b) {
        for (int y = a; y < b; y++) for (int x = 0; x < p.w; x++) {
            size_t i = (size_t)y * p.w + x;
            float t = tone[i] + bias, ink = clamp01(m.ink(t));
            float half = th * mixf(1, ink * 1.3f, tw) * 0.5f;
            if (half < 0.25f) continue;
            bool hit = false;
            for (int d = 0; d < 2 && !hit; d++) {
                if ((dir == 0 && d == 1) || (dir == 1 && d == 0)) continue;
                float along = (float)(d ? y : x), across = (d ? x : y) + 0.5f;
                float pos = across + bend * t;
                if (flux > 0) pos += flux * gap * 1.5f * noise1(along / (gap * 5) + 100, seed + (uint32_t)(int)std::floor(pos / gap) * 7 + d);
                hit = std::fabs(wrap1(pos / gap) - 0.5f) * gap < half;
            }
            if (!hit || (dots && !dotGrid(x, y, ds))) continue;
            idx[i] = m.color(i, t);
        }
    });
}

static const int GW = 40, GH = 72;              // stored glyph size
static std::vector<uint8_t> g_glyphs;           // printable ASCII, coverage 0..255
void initGlyphs() {
    ImFontAtlas atlas;
    ImFontConfig cfg;
    cfg.OversampleH = cfg.OversampleV = 1;
    ImFont* f = atlas.AddFontFromMemoryCompressedBase85TTF(Cousine_compressed_data_base85, 64, &cfg);
    unsigned char* px; int tw, th;
    atlas.GetTexDataAsAlpha8(&px, &tw, &th);
    g_glyphs.assign((size_t)95 * GW * GH, 0);
    for (int c = 32; c < 127; c++) {
        const ImFontGlyph* g = f->FindGlyphNoFallback((ImWchar)c);
        if (!g || !g->Visible) continue;
        for (int y = 0; y < GH; y++) for (int x = 0; x < GW; x++) {
            float fx = (x + 0.5f) / GW * g->AdvanceX, fy = (y + 0.5f) / GH * 66 - 1;
            if (fx < g->X0 || fx >= g->X1 || fy < g->Y0 || fy >= g->Y1) continue;
            int ax = (int)((g->U0 + (g->U1 - g->U0) * (fx - g->X0) / (g->X1 - g->X0)) * tw), ay = (int)((g->V0 + (g->V1 - g->V0) * (fy - g->Y0) / (g->Y1 - g->Y0)) * th);
            g_glyphs[((size_t)(c - 32) * GH + y) * GW + x] = px[(size_t)std::min(ay, th - 1) * tw + std::min(ax, tw - 1)];
        }
    }
}

static void drawAscii(const Planes& p, const Settings& s, const Marks& m, std::vector<uint16_t>& idx) {
    int ch = std::max(4, s.i(P_CHARSIZE)), cw = std::max(3, (int)std::lround(ch * 0.56f));
    std::string set = s.chars.empty() ? "@ " : s.chars;
    int n = (int)set.size();
    // Shrink each needed glyph once; averaging keeps thin strokes alive at small sizes.
    std::vector<uint8_t> bits((size_t)n * cw * ch);
    float cut = ch < 14 ? 80.f : 110.f;
    for (int k = 0; k < n; k++) {
        const uint8_t* g = &g_glyphs[(size_t)(std::clamp((int)(unsigned char)set[k], 32, 126) - 32) * GW * GH];
        for (int y = 0; y < ch; y++) for (int x = 0; x < cw; x++) {
            int x0 = x * GW / cw, x1 = std::max(x0 + 1, (x + 1) * GW / cw), y0 = y * GH / ch, y1 = std::max(y0 + 1, (y + 1) * GH / ch), sum = 0;
            for (int j = y0; j < y1; j++) for (int i = x0; i < x1; i++) sum += g[j * GW + i];
            bits[((size_t)k * ch + y) * cw + x] = sum > cut * (x1 - x0) * (y1 - y0);
        }
    }
    int rows = (p.h + ch - 1) / ch, cols = (p.w + cw - 1) / cw;
    parallelFor(rows, [&](int a, int b) {
        for (int r = a; r < b; r++) for (int c = 0; c < cols; c++) {
            int x0 = c * cw, y0 = r * ch, x1 = std::min(p.w, x0 + cw), y1 = std::min(p.h, y0 + ch), cnt = 0;
            float t = 0;
            for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) { t += p.tone[(size_t)y * p.w + x]; cnt++; }
            t = t / cnt + s[P_CUTOFF];
            int k = std::clamp((int)((1 - m.ink(t)) * n), 0, n - 1);
            uint16_t col = m.color((size_t)((y0 + y1) / 2) * p.w + (x0 + x1) / 2, t);
            for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++)
                if (bits[((size_t)k * ch + y - y0) * cw + x - x0]) idx[(size_t)y * p.w + x] = col;
        }
    });
}

// Evenly spaced streamlines that follow the edges of the picture, like engraving.
static void drawFlow(const Planes& p, const Settings& s, const Marks& m, std::vector<uint16_t>& idx) {
    int w = p.w, h = p.h;
    size_t n = (size_t)w * h;
    float gap = std::max(1.5f, s[P_SPACING]), th = s[P_THICK], tw = s[P_TONEWIDTH], range = s[P_RANGE], comb = s[P_COMB], bias = s[P_CUTOFF];
    float sm = s[P_SMOOTH];
    std::vector<float> tone = p.tone;
    blur(tone, w, h, std::max(0.8f, sm * 0.5f));
    // Direction at each point from the smoothed structure tensor.
    std::vector<float> xx(n), yy(n), xy(n);
    parallelFor(h, [&](int a, int b) {
        for (int y = a; y < b; y++) for (int x = 0; x < w; x++) {
            size_t i = (size_t)y * w + x;
            float gx = tone[i + (x < w - 1)] - tone[i - (x > 0)], gy = tone[i + (y < h - 1 ? w : 0)] - tone[i - (y > 0 ? w : 0)];
            xx[i] = gx * gx; yy[i] = gy * gy; xy[i] = gx * gy;
        }
    });
    for (auto* v : {&xx, &yy, &xy}) blur(*v, w, h, 2 + sm);
    float cn = (s[P_COMBDIR] + 90) * PI / 180, kx = std::cos(cn), ky = std::sin(cn), k = std::max(comb, 0.02f);
    std::vector<float> dx(n), dy(n);
    parallelFor(h, [&](int a, int b) {
        for (size_t i = (size_t)a * w; i < (size_t)b * w; i++) {
            float tr = xx[i] + yy[i], q = (1 - comb) / (tr + 2e-5f);
            float A = xx[i] * q + k * kx * kx, B = yy[i] * q + k * ky * ky, C = xy[i] * q + k * kx * ky;
            float an = 0.5f * std::atan2(2 * C, A - B) + PI / 2;
            dx[i] = std::cos(an); dy[i] = std::sin(an);
        }
    });
    auto at = [&](float x, float y) { return (size_t)std::clamp((int)y, 0, h - 1) * w + std::clamp((int)x, 0, w - 1); };
    auto inkAt = [&](size_t i) { return clamp01(m.ink(tone[i] + bias)); };
    auto sep = [&](size_t i) { return gap * (1 + 6 * range * (1 - inkAt(i)) * (1 - inkAt(i))); };

    std::vector<uint8_t> taken(n, 0);           // 1: no new line may start here, 2: no line may pass
    std::vector<uint32_t> mine(n, 0);           // current line number and step, to stop spirals
    auto stamp = [&](float x, float y, float r, uint8_t v) {
        int x0 = std::max(0, (int)(x - r)), x1 = std::min(w - 1, (int)(x + r)), y0 = std::max(0, (int)(y - r)), y1 = std::min(h - 1, (int)(y + r));
        for (int j = y0; j <= y1; j++) for (int i = x0; i <= x1; i++)
            if ((i - x) * (i - x) + (j - y) * (j - y) <= r * r) taken[(size_t)j * w + i] = std::max(taken[(size_t)j * w + i], v);
    };
    // Visit possible starts in a scattered but repeatable order.
    int g = std::max(1, (int)(gap * 0.5f)), sw = (w + g - 1) / g, sh = (h + g - 1) / g;
    std::vector<uint32_t> order((size_t)sw * sh);
    std::iota(order.begin(), order.end(), 0u);
    uint32_t seed = (uint32_t)s.i(P_SEED);
    for (size_t i = order.size(); i > 1; i--) std::swap(order[i - 1], order[hash32((uint32_t)i, seed) % i]);

    struct Pt { float x, y; };
    std::vector<Pt> fwd, bwd, path;
    bool dots = s.on(P_DOTTED); int ds = std::max(2, s.i(P_DOTSIZE));
    int maxSteps = 2 * (w + h);
    uint32_t lineNo = 0;
    for (uint32_t o : order) {
        float sx = std::min(w - 1.f, (o % sw + 0.5f) * g), sy = std::min(h - 1.f, (o / sw + 0.5f) * g);
        if (taken[at(sx, sy)]) continue;
        size_t s0 = at(sx, sy);
        if (p.cut[s0] || inkAt(s0) < 0.015f) continue;
        lineNo++;
        auto trace = [&](float sign, std::vector<Pt>& out) {
            out.clear();
            float x = sx, y = sy, vx = dx[s0] * sign, vy = dy[s0] * sign;
            for (int st = 0; st < maxSteps; st++) {
                size_t i = at(x, y);
                float ax = dx[i], ay = dy[i];
                if (ax * vx + ay * vy < 0) { ax = -ax; ay = -ay; }
                if (ax * vx + ay * vy < 0.5f && st > 0) break;      // too sharp a turn
                vx = ax; vy = ay;
                x += vx; y += vy;
                if (x < 0 || y < 0 || x >= w || y >= h) break;
                size_t j = at(x, y);
                if (taken[j] == 2 || p.cut[j] || inkAt(j) < 0.015f) break;
                if (mine[j] == lineNo && st > 3 && out.size() > 3 && at(out.back().x, out.back().y) != j) break;
                mine[j] = lineNo;
                out.push_back({x, y});
            }
        };
        trace(1, fwd); trace(-1, bwd);
        path.assign(bwd.rbegin(), bwd.rend());
        path.push_back({sx, sy});
        path.insert(path.end(), fwd.begin(), fwd.end());
        float d0 = sep(s0);
        if (path.size() < std::max(4.f, gap * 2)) { stamp(sx, sy, std::max(1.f, gap * 0.4f), 1); continue; }
        float since = 1e9f;
        float run = 0;
        for (auto& q : path) {
            size_t i = at(q.x, q.y);
            d0 = sep(i);
            if (since > d0 * 0.3f) { stamp(q.x, q.y, d0, 1); stamp(q.x, q.y, d0 * 0.55f, 2); since = 0; }
            since += 1; run += 1;
            if (dots) { if (run < ds) continue; run = 0; }
            float r = std::max(0.5f, (dots ? ds * 0.42f : th * 0.5f) * mixf(1, inkAt(i) * 1.2f, tw));
            uint16_t c = m.color(i, tone[i] + bias);
            for (int y = (int)std::floor(q.y - r); y <= (int)(q.y + r); y++) for (int x = (int)std::floor(q.x - r); x <= (int)(q.x + r); x++)
                if (x >= 0 && y >= 0 && x < w && y < h && ((x + 0.5f - q.x) * (x + 0.5f - q.x) + (y + 0.5f - q.y) * (y + 0.5f - q.y) <= r * r || (x == (int)q.x && y == (int)q.y)))
                    idx[(size_t)y * w + x] = c;
        }
    }
}

static std::shared_ptr<const Flat> makeFlat(const Planes& p, const Settings& s, int outW, int outH) {
    auto f = std::make_shared<Flat>();
    f->w = outW; f->h = outH; f->px = std::max(1, s.i(P_PIXEL)); f->gw = p.w; f->gh = p.h;
    auto ramp = rampColors(s);
    for (uint32_t c : ramp) f->pal.push_back(toPx(c));
    Quant q;
    q.kind = s.i(P_CMODE) == C_RGB ? Quant::Rgb : s.i(P_MATCH) ? Quant::Near : Quant::Tone;
    q.L = q.kind == Quant::Rgb ? std::max(2, s.i(P_RGBLEVELS)) : (int)ramp.size();
    for (Px c : f->pal) { q.pal.push_back(c.r / 255.f); q.pal.push_back(c.g / 255.f); q.pal.push_back(c.b / 255.f); }
    int e = s.i(P_ENGINE);
    bool inv = e >= E_HALFTONE && s.on(P_INVMARKS);
    uint16_t bg = (uint16_t)(inv ? ramp.size() - 1 : 0);
    f->idx.assign((size_t)p.w * p.h, bg);
    if (e <= E_BLUE) ditherOrdered(p, s, q, f->idx);
    else if (e <= E_JARVIS) ditherDiffuse(p, s, q, f->idx);
    else {
        Marks m(p, q, inv, (int)ramp.size());
        if (e == E_HALFTONE) drawHalftone(p, s, m, f->idx);
        else if (e == E_CONTOUR) drawContour(p, s, m, f->idx);
        else if (e == E_BEAM) drawBeam(p, s, m, f->idx);
        else if (e == E_ASCII) drawAscii(p, s, m, f->idx);
        else drawFlow(p, s, m, f->idx);
    }
    std::vector<uint64_t> count(f->pal.size(), 0);
    std::vector<uint8_t> skip(f->pal.size(), 0);
    for (size_t i = 0; i < f->pal.size(); i++) skip[i] = std::find(s.skip.begin(), s.skip.end(), toRgb(f->pal[i])) != s.skip.end();
    bool clear = s.on(P_CUTCLEAR);
    for (size_t i = 0; i < f->idx.size(); i++) {
        uint16_t& k = f->idx[i];
        if (p.cut[i] == 1) k = clear ? HOLE : bg;
        if (p.cut[i] == 2) k = HOLE;
        if (k == HOLE) continue;
        count[k]++;
        if (skip[k]) k = HOLE;
    }
    std::vector<int> ord(count.size());
    std::iota(ord.begin(), ord.end(), 0);
    std::stable_sort(ord.begin(), ord.end(), [&](int a, int b) { return count[a] > count[b]; });
    for (int i : ord) if (count[i] && std::find(f->used.begin(), f->used.end(), toRgb(f->pal[i])) == f->used.end()) f->used.push_back(toRgb(f->pal[i]));
    return f;
}

// ---------------------------------------------------------------- stage C: screen effects

static std::shared_ptr<const Image> screen(const Flat& f, const Settings& s) {
    auto base = std::make_shared<Image>(f.w, f.h);
    parallelFor(f.h, [&](int a, int b) {
        for (int y = a; y < b; y++) for (int x = 0; x < f.w; x++) {
            uint16_t k = f.idx[(size_t)(y / f.px) * f.gw + x / f.px];
            base->row(y)[x] = k == HOLE ? Px{0, 0, 0, 0} : f.pal[k];
        }
    });
    bool scan = s.on(P_SCAN), curve = s.on(P_CURVE), fringe = s.on(P_FRINGE), mod = s.on(P_MOD), glow = s.on(P_GLOW), noise = s.on(P_NOISE);
    if (!scan && !curve && !fringe && !mod && !glow && !noise) return base;

    int w = f.w, h = f.h;
    auto out = std::make_shared<Image>(w, h);
    float bulge = curve ? s[P_BULGE] * 0.35f : 0, vig = curve ? s[P_VIGNETTE] : 0, fr = fringe ? s[P_FRINGEAMT] : 0;
    float an = s[P_MODDIR] * PI / 180, ca = std::cos(an), sa = std::sin(an), amp = mod ? s[P_MODAMP] : 0;
    float freq = s[P_MODFREQ], flux = s[P_MODFLUX], phase = s[P_MODPHASE];
    int gap = std::max(2, s.i(P_SCANGAP));
    float scanAmt = scan ? s[P_SCANAMT] : 0;
    auto lineAt = [&](float y) { return 1 - scanAmt * smooth(0.3f, 0.8f, std::fabs(wrap1(y / gap) - 0.5f) * 2); };
    const Image& in = *base;
    parallelFor(h, [&](int a, int b) {
        for (int y = a; y < b; y++) for (int x = 0; x < w; x++) {
            float nx = (x + 0.5f) / w * 2 - 1, ny = (y + 0.5f) / h * 2 - 1, r2 = nx * nx + ny * ny;
            float sx = x + 0.5f, sy = y + 0.5f;
            if (curve) {
                // Scaled so the middle of each side still touches the frame.
                float k = (1 + bulge * r2) / (1 + bulge);
                sx = (nx * k + 1) * 0.5f * w; sy = (ny * k + 1) * 0.5f * h;
                if (sx < 0 || sy < 0 || sx >= w || sy >= h) { out->row(y)[x] = Px{0, 0, 0, 255}; continue; }
            }
            Px o{0, 0, 0, 255};
            uint8_t* oc = &o.r;
            for (int c = 0; c < 3; c++) {
                float px = sx, py = sy;
                if (amp > 0) {
                    // Rows slide along the direction; the wave runs across it.
                    float t = ((-sx * sa + sy * ca) / std::max(w, h)) * freq;
                    float d = std::sin((t + (c - 1) * phase * 0.5f) * 2 * PI);
                    if (flux > 0) d = mixf(d, d * (1 + noise1(t * 0.7f + 50, 5)) + noise1(t * 3 + 50, 9) * 0.7f, flux);
                    px += ca * d * amp; py += sa * d * amp;
                }
                if (fr > 0 && c != 1) { float q = (c == 0 ? -1 : 1) * fr; px += q * nx; py += q * ny; }
                int ix = std::clamp((int)std::floor(px), 0, w - 1), iy = std::clamp((int)std::floor(py), 0, h - 1);
                const Px& q = in.row(iy)[ix];
                oc[c] = (&q.r)[c];
                if (c == 1) o.a = q.a;
            }
            float m = scan ? lineAt(sy) : 1;
            if (vig > 0) m *= 1 - vig * smooth(0.5f, 2.0f, r2);
            if (m != 1) { o.r = u8(o.r * m); o.g = u8(o.g * m); o.b = u8(o.b * m); }
            out->row(y)[x] = o;
        }
    });
    if (glow) {
        size_t n = (size_t)w * h;
        std::vector<float> g[3];
        float lo = s[P_GLOWMIN];
        for (auto& c : g) c.resize(n);
        parallelFor(h, [&](int a, int b) {
            for (size_t i = (size_t)a * w; i < (size_t)b * w; i++) {
                Px p = out->p[i];
                float mx = std::max({p.r, p.g, p.b}) / 255.f, k = p.a ? smooth(lo - 0.1f, lo + 0.1f, mx) : 0;
                g[0][i] = p.r * k; g[1][i] = p.g * k; g[2][i] = p.b * k;
            }
        });
        for (auto& c : g) blur(c, w, h, s[P_GLOWRAD]);
        float amt = s[P_GLOWAMT];
        parallelFor(h, [&](int a, int b) {
            for (size_t i = (size_t)a * w; i < (size_t)b * w; i++) {
                Px& p = out->p[i];
                if (!p.a) continue;
                // Screen blend: adds light without flattening everything to white.
                auto add = [&](uint8_t v, float q) { return u8(255 - (255 - v) * (1 - clamp01(q * amt / 255))); };
                p.r = add(p.r, g[0][i]); p.g = add(p.g, g[1][i]); p.b = add(p.b, g[2][i]);
            }
        });
    }
    if (noise) {
        float amt = s[P_NOISEAMT] * 160;
        bool col = s.on(P_NOISECOL), roll = s.on(P_ROLL);
        float pos = s[P_ROLLPOS];
        int unit = std::max(1, (int)std::lround(std::max(w, h) / 1000.f));
        parallelFor(h, [&](int a, int b) {
            for (int y = a; y < b; y++) {
                float flick = 1 + (rnd(31, y / unit) - 0.5f) * s[P_NOISEAMT] * 0.6f, bar = 0;
                if (roll) { float d = wrap1((float)y / h - pos + 0.5f) - 0.5f; bar = 0.45f * (1 - smooth(0.04f, 0.11f, std::fabs(d))) * (d > 0 ? 1 : 0.7f); }
                for (int x = 0; x < w; x++) {
                    Px& p = out->row(y)[x];
                    if (!p.a) continue;
                    float r = rnd(11, x / unit, y / unit) - 0.5f, g = r, q = r;
                    if (col) { g = rnd(12, x / unit, y / unit) - 0.5f; q = rnd(13, x / unit, y / unit) - 0.5f; }
                    float k = flick * (1 + bar), add = bar * 40;
                    p.r = u8(p.r * k + r * amt * 2 + add); p.g = u8(p.g * k + g * amt * 2 + add); p.b = u8(p.b * k + q * amt * 2 + add);
                }
            }
        });
    }
    return out;
}

// ---------------------------------------------------------------- pipeline

int workLongSide(const Settings& s, int L) {
    static const int sizes[] = {0, 512, 1024, 2048, 3000, 4096};
    int t = sizes[std::clamp(s.i(P_WORK), 0, 5)];
    return t ? t : L;
}

Rendered Renderer::render(const std::shared_ptr<const Image>& src, const Settings& s) {
    std::vector<float> a, b, c;
    for (int p = 0; p < P_COUNT; p++) {
        Section sec = kParams[p].section;
        if (sec == S_IMAGE || p == P_PIXEL) a.push_back(s.v[p]);
        if (sec == S_DITHER || sec == S_COLOR || p == P_CUTCLEAR) b.push_back(s.v[p]);
        if (sec == S_SCREEN) c.push_back(s.v[p]);
    }
    for (char ch : s.chars) b.push_back(ch);
    b.push_back(-1);
    for (uint32_t k : s.colors) b.push_back((float)k);
    b.push_back(-1);
    for (uint32_t k : s.skip) b.push_back((float)k);

    if (src != lastSrc || s.i(P_WORK) != lastWork) {
        lastSrc = src; lastWork = s.i(P_WORK);
        int L = std::max(src->w, src->h), t = workLongSide(s, L);
        sized = t == L ? src : std::make_shared<Image>(resizeArea(*src, std::max(1, (int)std::lround((double)src->w * t / L)), std::max(1, (int)std::lround((double)src->h * t / L))));
        planes.reset();
    }
    if (!planes || a != keyA) { planes = adjust(*sized, s); keyA = a; flat.reset(); }
    if (!flat || b != keyB) { flat = makeFlat(*planes, s, sized->w, sized->h); keyB = b; img.reset(); }
    if (!img || c != keyC) { img = screen(*flat, s); keyC = c; }
    return {flat, img};
}
