#include "paint.hpp"
#include "effects.hpp"
#include <algorithm>
#include <cmath>

static float rnd(uint32_t a, uint32_t b = 0, uint32_t c = 0) { return (hash32(a, b, c) >> 8) / 16777216.0f; }
static float clamp01(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
static Px mix(Px a, Px b, float t) {
    auto m = [t](int x, int y) { return (uint8_t)std::lround(x + (y - x) * t); };
    return Px{m(a.r, b.r), m(a.g, b.g), m(a.b, b.b), 255};
}

void Stroke::begin(std::shared_ptr<const PaintLayer> layer, const Brush& brush, uint32_t s) {
    base = std::move(layer);
    b = brush;
    out = std::make_shared<PaintLayer>(*base);
    ink = std::make_unique<PaintLayer>(base->w, base->h);
    dirty.clear();
    seed = s; count = 0; points = 0; gone = left = 0;
}

Px Stroke::colorNow() const {
    float t = gone / std::max(1.f, b.cycle);
    t -= std::floor(t);
    switch (b.colors) {
        case BC_BLEND: return mix(b.c1, b.c2, t < 0.5f ? t * 2 : 2 - t * 2);
        case BC_RGB: { static const Px c[3] = {{255, 0, 30, 255}, {0, 255, 40, 255}, {20, 40, 255, 255}}; return c[std::min(2, (int)(t * 3))]; }
        case BC_CMY: { static const Px c[3] = {{0, 240, 255, 255}, {255, 0, 235, 255}, {255, 240, 0, 255}}; return c[std::min(2, (int)(t * 3))]; }
        case BC_RAINBOW: {
            auto ch = [&](float o) { float x = t + o; x -= std::floor(x); return (uint8_t)(255 * clamp01(std::fabs(x * 6 - 3) - 1)); };
            return Px{ch(0), ch(2 / 3.f), ch(1 / 3.f), 255};
        }
        default: return b.c1;
    }
}

void Stroke::dab(int x, int y, float cover, Px c) {
    const int S = PaintLayer::S;
    if (x < 0 || y < 0 || x >= ink->w || y >= ink->h || cover <= 0) return;
    size_t k = (size_t)(y / S) * ink->tw + x / S;
    if (!ink->tiles[k]) { ink->tiles[k] = std::make_shared<PaintLayer::Tile>(); ink->tiles[k]->fill(Px{0, 0, 0, 0}); }
    Px& p = (*ink->tiles[k])[(size_t)(y % S) * S + x % S];
    int a = (int)std::lround(clamp01(cover) * 255);
    if (p.a == 0) p = c; else if (b.colors != BC_ONE) { uint8_t old = p.a; p = mix(p, c, clamp01(cover)); p.a = old; }
    p.a = (uint8_t)(p.a == 0 ? a : std::max<int>(p.a, a));
    dirty.insert(k);
}

void Stroke::stamp(P p) {
    Px c = colorNow();
    float R = std::max(0.5f, b.size * 0.5f), pw = b.strength;
    int x0 = (int)std::floor(p.x - R), x1 = (int)std::floor(p.x + R), y0 = (int)std::floor(p.y - R), y1 = (int)std::floor(p.y + R);
    uint32_t n = count++;
    auto fill = [&](Px color, auto cover) {
        for (int y = std::max(0, y0); y <= std::min(ink->h - 1, y1); y++)
            for (int x = std::max(0, x0); x <= std::min(ink->w - 1, x1); x++) {
                float f = cover(x, y);
                if (f > 0) { Px q = color; q.a = 0; dab(x, y, f * pw, Px{q.r, q.g, q.b, 0}); }
            }
    };
    auto edge = [&](int x, int y) {         // round, with a one-pixel soft rim
        float d = std::hypot(x + 0.5f - p.x, y + 0.5f - p.y);
        return clamp01(R - d + 0.5f);
    };
    switch (b.kind) {
        case B_PENCIL:
            // Paper grain: fixed to the page, so strokes shade it in the same way every time.
            fill(c, [&](int x, int y) {
                float g = 0.6f * rnd(7, x / b.unit, y / b.unit) + 0.4f * rnd(8, x / (b.unit * 2), y / (b.unit * 2));
                return edge(x, y) * clamp01(1.45f - g * 1.1f);
            });
            break;
        case B_MARKER: {
            float a = b.angle * 3.14159265f / 180, ca = std::cos(a), sa = std::sin(a);
            fill(c, [&](int x, int y) {
                float dx = x + 0.5f - p.x, dy = y + 0.5f - p.y, u = std::fabs(dx * ca + dy * sa), v = std::fabs(-dx * sa + dy * ca);
                return clamp01(R - u + 0.5f) * clamp01(std::max(0.7f, R * 0.22f) - v + 0.5f);
            });
            break; }
        case B_SPRAY: {
            int drops = std::max(3, (int)(R * 2.2f / b.unit));
            for (int i = 0; i < drops; i++) {
                float a = rnd(seed, n, i * 3) * 6.2831853f, d = R * std::pow(rnd(seed, n, i * 3 + 1), 0.8f);
                int x = (int)std::floor(p.x + std::cos(a) * d), y = (int)std::floor(p.y + std::sin(a) * d);
                float f = pw * (0.4f + 0.6f * rnd(seed, n, i * 3 + 2));
                for (int v = 0; v < b.unit; v++) for (int u = 0; u < b.unit; u++) dab(x + u, y + v, f, Px{c.r, c.g, c.b, 0});
            }
            break; }
        case B_PIXEL: {
            int q = std::max(1, b.block);
            float r = std::max(R, q * 0.5f);
            for (int gy = (int)std::floor((p.y - r) / q); gy <= (int)std::floor((p.y + r) / q); gy++)
                for (int gx = (int)std::floor((p.x - r) / q); gx <= (int)std::floor((p.x + r) / q); gx++) {
                    bool own = gx == (int)std::floor(p.x / q) && gy == (int)std::floor(p.y / q);
                    if (!own && std::hypot((gx + 0.5f) * q - p.x, (gy + 0.5f) * q - p.y) > R) continue;
                    for (int y = gy * q; y < (gy + 1) * q; y++) for (int x = gx * q; x < (gx + 1) * q; x++) dab(x, y, pw, Px{c.r, c.g, c.b, 0});
                }
            break; }
        case B_BARS: {
            // Broken-signal bars: thin rows of uneven length, some in the second color.
            int bars = 1 + (int)(R / 14);
            for (int i = 0; i < bars; i++) {
                float t = rnd(seed, n, i * 5);
                int hh = std::max(1, (int)(R * 0.16f * (0.3f + rnd(seed, n, i * 5 + 1)))), len = std::max(2, (int)(R * (0.3f + 2.2f * t * t)));
                int cy = (int)(p.y + (rnd(seed, n, i * 5 + 2) * 2 - 1) * R), cx = (int)(p.x + (rnd(seed, n, i * 5 + 3) - 0.5f) * R) - len / 2;
                Px q = b.colors == BC_ONE || rnd(seed, n, i * 5 + 4) < 0.7f ? c : b.c2;
                for (int y = cy; y < cy + hh; y++) for (int x = cx; x < cx + len; x++) dab(x, y, pw, Px{q.r, q.g, q.b, 0});
            }
            break; }
        case B_DITHER: {
            static const uint8_t m[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
            int q = std::max(1, b.block);
            float inner = 1 - std::max(0.01f, b.soft);
            fill(c, [&](int x, int y) {
                int gx = x / q, gy = y / q;
                float d = std::hypot((gx + 0.5f) * q - p.x, (gy + 0.5f) * q - p.y) / R;
                float f = d <= inner ? 1 : clamp01((1 - d) / (1 - inner));
                return f * pw > (m[(gy & 3) * 4 + (gx & 3)] + 0.5f) / 16 ? 1 / std::max(0.01f, pw) : 0.f;
            });
            break; }
        default:            // round brush and eraser
            fill(c, [&](int x, int y) {
                float d = std::hypot(x + 0.5f - p.x, y + 0.5f - p.y), s = std::max(b.soft * R, 1.f);
                float f = clamp01((R - d + 0.5f) / s);
                return f * f * (3 - 2 * f);
            });
    }
}

void Stroke::travel(P a, P q) {
    float len = std::hypot(q.x - a.x, q.y - a.y), R = b.size * 0.5f;
    float gap = b.kind == B_SPRAY ? std::max(1.f, R * 0.18f) : b.kind == B_BARS ? std::max(2.f, R * 0.45f) : std::max(0.5f, R * 0.1f);
    float at = left;
    while (at <= len) {
        float t = len > 0 ? at / len : 0;
        stamp({a.x + (q.x - a.x) * t, a.y + (q.y - a.y) * t});
        at += gap; gone += gap;
    }
    left = at - len;
}

void Stroke::to(float x, float y) {
    P p{x, y};
    if (points++ == 0) { prev = mid = p; left = 0; travel(p, p); return; }
    if (p.x == prev.x && p.y == prev.y) return;
    // A curve through the middles of the mouse steps, so quick strokes aren't angular.
    P m{(prev.x + p.x) / 2, (prev.y + p.y) / 2}, last = mid;
    int n = std::clamp((int)(std::hypot(m.x - mid.x, m.y - mid.y) / 4), 1, 64);
    for (int i = 1; i <= n; i++) {
        float t = (float)i / n, u = 1 - t;
        P q{u * u * mid.x + 2 * u * t * prev.x + t * t * m.x, u * u * mid.y + 2 * u * t * prev.y + t * t * m.y};
        travel(last, q);
        last = q;
    }
    mid = m; prev = p;
}
void Stroke::line(float x0, float y0, float x1, float y1) {
    travel({x0, y0}, {x1, y1});
    prev = mid = {x1, y1}; points = 1;
}
void Stroke::hold() { if (b.kind == B_SPRAY && points) stamp(prev); }
void Stroke::finish() { if (points > 1) { travel(mid, prev); mid = prev; } }

std::shared_ptr<PaintLayer> Stroke::result() {
    // Others may still be reading the last result, so changed tiles go into a new layer.
    auto next = std::make_shared<PaintLayer>(*out);
    bool erase = b.kind == B_ERASER;
    for (size_t k : dirty) {
        const PaintLayer::Tile* o = base->tiles[k].get();
        const PaintLayer::Tile& i = *ink->tiles[k];
        if (erase && !o) continue;
        auto t = std::make_shared<PaintLayer::Tile>();
        for (size_t n = 0; n < t->size(); n++) {
            Px q = o ? (*o)[n] : Px{0, 0, 0, 0}, s = i[n];
            if (s.a) {
                if (erase) q.a = (uint8_t)(q.a * (255 - s.a) / 255);
                else {
                    int keep = q.a * (255 - s.a) / 255, a = s.a + keep;
                    q = Px{(uint8_t)((s.r * s.a + q.r * keep) / a), (uint8_t)((s.g * s.a + q.g * keep) / a), (uint8_t)((s.b * s.a + q.b * keep) / a), (uint8_t)a};
                }
            }
            (*t)[n] = q;
        }
        next->tiles[k] = t;
    }
    dirty.clear();
    out = next;
    return next;
}
