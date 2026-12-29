// Mirrors, kaleidoscopes and other effects that rearrange the picture's geometry.
#include "effects.hpp"
#include "parallel.hpp"
#include "sample.hpp"
#include <algorithm>
#include <cmath>

static const float PI = 3.14159265f;
static float rnd(uint32_t a, uint32_t b = 0, uint32_t c = 0) { return (hash32(a, b, c) >> 8) * (1.0f / 16777216.0f); }
static float srnd(uint32_t a, uint32_t b = 0, uint32_t c = 0) { return rnd(a, b, c) * 2 - 1; }
static float smooth01(float x) { x = x < 0 ? 0 : x > 1 ? 1 : x; return x * x * (3 - 2 * x); }
static float fold(float x) { x = std::fabs(x); x -= 2 * std::floor(x / 2); return x > 1 ? 2 - x : x; }    // 0..1..0..1

// where(x, y) turns an output position into a picture position, both measured to pixel centers.
template <class F>
static void remap(const Image& in, Image& out, int edge, F where) {
    parallelFor(in.h, [&](int a, int b) {
        for (int y = a; y < b; y++) for (int x = 0; x < in.w; x++) {
            Pos p = where(x + 0.5f, y + 0.5f);
            out.row(y)[x] = bilinear(in, p.x - 0.5f, p.y - 0.5f, edge);
        }
    });
}

static void mirror(const Effect& e, const Image& in, Image& out) {
    int style = (int)e.get("style");
    float W = (float)in.w, H = (float)in.h, cx = e.get("cx") * W, cy = e.get("cy") * H;
    float an = e.get("angle") * PI / 180, nx = std::cos(an), ny = std::sin(an), side = e.get("swap") > 0.5f ? -1.f : 1.f;
    float band = std::max(2.f, e.get("band"));
    if (std::fabs(nx) < 1e-5f) nx = 0;
    if (std::fabs(ny) < 1e-5f) ny = 0;
    remap(in, out, (int)e.get("edge"), [=](float x, float y) -> Pos {
        if (style == 3) return {W - x, y};
        if (style == 4) return {x, H - y};
        float dx = x - cx, dy = y - cy, d = dx * nx + dy * ny, t = -dx * ny + dy * nx;
        if (style == 2) {               // every other band is mirrored within itself
            float k = std::floor(d / band);
            if (((int)k & 1) != 0) d = (2 * k + 1) * band - d;
        } else {
            if (d * side > 0) d = -d;
            if (style == 1 && t * side > 0) t = -t;
        }
        return {cx + d * nx - t * ny, cy + d * ny + t * nx};
    });
}

static void kaleido(const Effect& e, const Image& in, Image& out) {
    float cx = e.get("cx") * in.w, cy = e.get("cy") * in.h, rot = e.get("angle") * PI / 180, turn = e.get("turn") * PI / 180;
    float wedge = PI / std::max(1.f, e.get("segments")), zoom = e.get("zoom");
    float mx = in.w * 0.5f, my = in.h * 0.5f;
    remap(in, out, (int)e.get("edge"), [=](float x, float y) -> Pos {
        float dx = x - mx, dy = y - my, r = std::sqrt(dx * dx + dy * dy) / zoom;
        float a = fold((std::atan2(dy, dx) - turn) / wedge) * wedge + rot;
        return {cx + std::cos(a) * r, cy + std::sin(a) * r};
    });
}

static void polar(const Effect& e, const Image& in, Image& out) {
    int mode = (int)e.get("mode");
    float W = (float)in.w, H = (float)in.h, cx = e.get("cx") * W, cy = e.get("cy") * H, R = std::max(1.f, e.get("radius"));
    float turn = e.get("angle") / 360, depth = e.get("depth"), twist = e.get("twist");
    bool seam = e.get("seam") > 0.5f;
    auto across = [=](float u) { u -= std::floor(u); return (seam ? fold(u * 2) : u) * W; };
    remap(in, out, seam ? EDGE_MIRROR : EDGE_WRAP, [=](float x, float y) -> Pos {
        if (mode == 2) {                // unroll: circles become rows
            float a = (x / W + turn) * 2 * PI, r = y / H * R;
            return {cx + std::sin(a) * r, cy - std::cos(a) * r};
        }
        float dx = x - cx, dy = y - cy, r = std::max(0.5f, std::sqrt(dx * dx + dy * dy)), u = std::atan2(dx, -dy) / (2 * PI) - turn;
        if (mode == 0) return {across(u + twist * r / R), std::max(0.5f, H * (1 - r / R))};     // planet: ground in the middle
        float v = std::log(R / r) * depth;
        return {across(u + twist * v), fold(v + 1) * H};                                       // tunnel
    });
}

static void tiles(const Effect& e, const Image& in, Image& out) {
    int cols = std::max(1, (int)e.get("cols")), rows = std::max(1, (int)e.get("rows"));
    bool flip = e.get("mirror") > 0.5f;
    float brick = e.get("brick"), W = (float)in.w, H = (float)in.h;
    int n = std::clamp(std::max(cols, rows), 1, 4);         // several samples per pixel, since tiles are shrunk
    parallelFor(in.h, [&](int a, int b) {
        for (int y = a; y < b; y++) for (int x = 0; x < in.w; x++) {
            int s[4] = {0, 0, 0, 0};
            for (int j = 0; j < n; j++) for (int i = 0; i < n; i++) {
                float v = (y + (j + 0.5f) / n) / H * rows, fv = std::floor(v);
                float u = (x + (i + 0.5f) / n) / W * cols + ((int)fv & 1 ? brick : 0), fu = std::floor(u);
                u -= fu; v -= fv;
                if (flip && ((int)fu & 1)) u = 1 - u;
                if (flip && ((int)fv & 1)) v = 1 - v;
                Px p = fetch(in, std::min(in.w - 1, (int)(u * W)), std::min(in.h - 1, (int)(v * H)), EDGE_STRETCH);
                s[0] += p.r; s[1] += p.g; s[2] += p.b; s[3] += p.a;
            }
            int q = n * n;
            out.row(y)[x] = Px{(uint8_t)(s[0] / q), (uint8_t)(s[1] / q), (uint8_t)(s[2] / q), (uint8_t)(s[3] / q)};
        }
    });
}

static void echo(const Effect& e, const Image& in, Image& out) {
    int n = (int)e.get("copies"), how = (int)e.get("mode");
    float zoom = e.get("zoom"), rot = e.get("turn") * PI / 180, dx = e.get("x"), dy = e.get("y"), keep = e.get("fade");
    bool flip = e.get("mirror") > 0.5f;
    float cx = in.w * 0.5f, cy = in.h * 0.5f;
    struct T { float c, s, k, x, y, a; bool f; };
    std::vector<T> t;
    for (int i = 1; i <= n; i++) {
        float k = std::pow(zoom, (float)i);
        if (k * std::max(in.w, in.h) < 2 || k > 50) break;
        t.push_back({std::cos(rot * i), std::sin(rot * i), 1 / k, dx * i, dy * i, std::pow(keep, (float)i), flip && (i & 1)});
    }
    parallelFor(in.h, [&](int a, int b) {
        for (int y = a; y < b; y++) for (int x = 0; x < in.w; x++) {
            Px o = in.row(y)[x];
            for (auto& q : t) {
                float px = x + 0.5f - cx - q.x, py = y + 0.5f - cy - q.y;
                float u = (px * q.c + py * q.s) * q.k, v = (-px * q.s + py * q.c) * q.k;
                if (q.f) u = -u;
                u += cx; v += cy;
                if (u < 0 || v < 0 || u >= in.w || v >= in.h) continue;
                Px p = bilinear(in, u - 0.5f, v - 0.5f, EDGE_STRETCH);
                if (how == 1) p = Px{std::max(p.r, o.r), std::max(p.g, o.g), std::max(p.b, o.b), o.a};
                if (how == 2) p = Px{std::min(p.r, o.r), std::min(p.g, o.g), std::min(p.b, o.b), o.a};
                o = mixPx(o, p, q.a);
            }
            out.row(y)[x] = o;
        }
    });
}

static void glass(const Effect& e, const Image& in, Image& out) {
    float size = std::max(4.f, e.get("size")), shift = e.get("shift"), rot = e.get("turn") * PI / 180, flip = e.get("flip"), line = e.get("cracks"), light = e.get("light");
    int edge = (int)e.get("edge");
    uint32_t seed = (uint32_t)e.get("seed");
    parallelFor(in.h, [&](int a, int b) {
        for (int y = a; y < b; y++) for (int x = 0; x < in.w; x++) {
            float px = x + 0.5f, py = y + 0.5f;
            int gx = (int)std::floor(px / size), gy = (int)std::floor(py / size), bx = 0, by = 0;
            float d1 = 1e18f, d2 = 1e18f, mx = 0, my = 0, ox = 0, oy = 0;
            for (int j = -2; j <= 2; j++) for (int i = -2; i <= 2; i++) {       // nearest and second nearest shard centers
                float sx = (gx + i + rnd(seed, gx + i, gy + j)) * size, sy = (gy + j + rnd(seed + 1, gx + i, gy + j)) * size;
                float d = (px - sx) * (px - sx) + (py - sy) * (py - sy);
                if (d < d1) { d2 = d1; ox = mx; oy = my; d1 = d; mx = sx; my = sy; bx = gx + i; by = gy + j; }
                else if (d < d2) { d2 = d; ox = sx; oy = sy; }
            }
            float an = rot * srnd(seed + 2, bx, by), c = std::cos(an), s = std::sin(an), dx = px - mx, dy = py - my;
            if (rnd(seed + 3, bx, by) < flip) dx = -dx;
            Px p = bilinear(in, mx + dx * c - dy * s + shift * srnd(seed + 4, bx, by) - 0.5f, my + dx * s + dy * c + shift * srnd(seed + 5, bx, by) - 0.5f, edge);
            float m = 1 + light * srnd(seed + 6, bx, by);
            // Distance to the line halfway between the two centers.
            float gap = (d2 - d1) / (2 * std::max(0.01f, std::hypot(ox - mx, oy - my)));
            if (line > 0) m *= std::min(1.f, 0.05f + gap / (line * 0.5f + 0.01f));
            auto k = [m](uint8_t v) { return (uint8_t)std::min(255.f, v * m + 0.5f); };
            out.row(y)[x] = Px{k(p.r), k(p.g), k(p.b), p.a};
        }
    });
}

static void melt(const Effect& e, const Image& in, Image& out) {
    int dir = (int)e.get("dir");
    bool side = dir >= 2;
    int len = side ? in.w : in.h, group = std::max(1, (int)e.get("width"));
    float start = e.get("start") * len, drip = e.get("length"), uneven = e.get("uneven");
    uint32_t seed = (uint32_t)e.get("seed");
    remap(in, out, EDGE_STRETCH, [=](float x, float y) -> Pos {
        float across = (side ? y : x) / group, along = side ? x : y;
        if (dir == 1 || dir == 3) along = len - along;
        // Neighboring columns blend, so drips have rounded sides.
        int g = (int)std::floor(across);
        float t = smooth01(across - g), l = rnd(seed, g) * (1 - t) + rnd(seed, g + 1) * t, s = rnd(seed + 1, g) * (1 - t) + rnd(seed + 1, g + 1) * t;
        float d = drip * (1 - uneven + uneven * 1.6f * l * l), from = start + (s - 0.5f) * drip * uneven;
        along -= d * smooth01((along - from) / (1.5f * d + 1));
        if (dir == 1 || dir == 3) along = len - along;
        return side ? Pos{along, y} : Pos{x, along};
    });
}

static void displace(const Effect& e, const Image& in, Image& out) {
    float an = e.get("angle") * PI / 180, amt = e.get("amount"), mid = e.get("middle"), ca = std::cos(an) * amt, sa = std::sin(an) * amt;
    int r = (int)e.get("smooth"), steps = (int)e.get("steps"), w = in.w, h = in.h;
    std::vector<float> l(in.p.size()), t(in.p.size());
    for (size_t i = 0; i < l.size(); i++) l[i] = luma(in.p[i]) / 255.0f;
    auto box = [&](const std::vector<float>& a, std::vector<float>& b, int n, int m) {      // blurs rows, writes them as columns
        parallelFor(m, [&](int y0, int y1) {
            for (int y = y0; y < y1; y++) {
                double s = 0;
                for (int i = -r; i <= r; i++) s += a[(size_t)y * n + std::clamp(i, 0, n - 1)];
                for (int x = 0; x < n; x++) {
                    b[(size_t)x * m + y] = (float)(s / (2 * r + 1));
                    s += a[(size_t)y * n + std::min(n - 1, x + r + 1)] - a[(size_t)y * n + std::max(0, x - r)];
                }
            }
        });
    };
    if (r > 0) for (int k = 0; k < 2; k++) { box(l, t, w, h); box(t, l, h, w); }
    if (steps > 0) for (float& v : l) v = std::round(v * steps) / steps;
    remap(in, out, (int)e.get("edge"), [&](float x, float y) -> Pos {
        float v = l[(size_t)y * w + (size_t)x] - mid;
        return {x - ca * v, y - sa * v};
    });
}

static void stretch(const Effect& e, const Image& in, Image& out) {
    int dir = (int)e.get("dir"), group = std::max(1, (int)e.get("thick"));
    bool vert = dir >= 2;
    int len = vert ? in.h : in.w;
    float at = e.get("pos") * len, hold = e.get("length"), ragged = e.get("ragged");
    bool resume = e.get("resume") > 0.5f;
    uint32_t seed = (uint32_t)e.get("seed");
    remap(in, out, EDGE_STRETCH, [=](float x, float y) -> Pos {
        float along = vert ? y : x; int g = (int)((vert ? x : y) / group);
        bool back = dir & 1;
        float from = back ? len - at : at;
        if (back) along = len - along;
        from = std::floor(from + ragged * srnd(seed, g)) + 0.5f;
        float l = hold * (ragged > 0 ? 0.4f + 0.6f * rnd(seed + 1, g) : 1), d = along - from;
        if (d > 0) {
            if (d <= l) along = from;
            else if (resume) along -= l;        // the picture carries on, pushed outwards
        }
        if (back) along = len - along;
        return vert ? Pos{x, along} : Pos{along, y};
    });
}

static void smear(const Effect& e, const Image& in, Image& out) {
    bool down = e.get("dir") > 0.5f;
    int len = down ? in.h : in.w, lines = down ? in.w : in.h;
    float length = e.get("length"), uneven = e.get("uneven"), band = std::max(1.f, e.get("rows")), drift = e.get("drift"), tint = e.get("tint");
    uint32_t seed = (uint32_t)e.get("seed");
    auto noise = [&](float x, uint32_t s) { int i = (int)std::floor(x); float t = smooth01(x - i); return rnd(seed + s, i) * (1 - t) + rnd(seed + s, i + 1) * t; };
    parallelFor(lines, [&](int a, int b) {
        std::vector<double> sum(len + 1);
        std::vector<float> once(len);
        for (int y = a; y < b; y++) {
            auto at = [&](const Image& im, int x) -> const Px& { return down ? im.row(x)[y] : im.row(y)[x]; };
            float n = noise(y / band, 0);
            int r = (int)(length * 0.5f * (1 - uneven + uneven * 2 * n * n));
            for (int c = 0; c < 3; c++) {
                int off = (int)std::lround(drift * (noise(y / band, 1 + c) * 2 - 1));
                float v = noise(y / band * 0.8f, 5 + c) * 2 - 1, gain = std::max(0.f, 1 + tint * v * (v > 0 ? 1.2f : 1.6f));
                for (int pass = 0; pass < 2; pass++) {      // two box blurs give soft, tapered ends
                    sum[0] = 0;
                    for (int x = 0; x < len; x++) sum[x + 1] = sum[x] + (pass ? once[x] : (float)(&at(in, x).r)[c]);
                    for (int x = 0; x < len; x++) {
                        int m = pass ? x - off : x, p = std::clamp(m - r, 0, len - 1), q = std::clamp(m + r + 1, p + 1, len);
                        float s = (float)((sum[q] - sum[p]) / (q - p));
                        if (!pass) once[x] = s;
                        else { Px& o = down ? out.row(x)[y] : out.row(y)[x]; (&o.r)[c] = (uint8_t)std::min(255.f, s * gain + 0.5f); }
                    }
                }
            }
        }
    });
}

void applyShape(const Effect& e, const Image& in, Image& out) {
    switch (e.type) {
        case FX_MIRROR: mirror(e, in, out); break;
        case FX_KALEIDO: kaleido(e, in, out); break;
        case FX_POLAR: polar(e, in, out); break;
        case FX_TILES: tiles(e, in, out); break;
        case FX_ECHO: echo(e, in, out); break;
        case FX_GLASS: glass(e, in, out); break;
        case FX_MELT: melt(e, in, out); break;
        case FX_DISPLACE: displace(e, in, out); break;
        case FX_STRETCH: stretch(e, in, out); break;
        case FX_SMEAR: smear(e, in, out); break;
    }
}
