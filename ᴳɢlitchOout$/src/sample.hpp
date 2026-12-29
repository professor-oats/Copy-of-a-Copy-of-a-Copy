// Reading pixels between and beyond the edges of a picture.
#pragma once
#include "image.hpp"
#include <algorithm>
#include <cmath>

struct Pos { float x, y; };
inline float mixf(float a, float b, float t) { return a + (b - a) * t; }
inline uint8_t u8(float x) { return x <= 0 ? 0 : x >= 255 ? 255 : (uint8_t)(x + 0.5f); }
inline int luma(Px p) { return (77 * p.r + 150 * p.g + 29 * p.b) >> 8; }
inline int posmod(int a, int m) { a %= m; return a < 0 ? a + m : a; }

enum { EDGE_STRETCH, EDGE_WRAP, EDGE_BLACK, EDGE_MIRROR };
#define EDGE_OPTIONS "Stretch\0Wrap\0Black\0Mirror\0"

inline Px fetch(const Image& im, int x, int y, int edge) {
    if ((unsigned)x < (unsigned)im.w && (unsigned)y < (unsigned)im.h) return im.row(y)[x];
    if (edge == EDGE_BLACK) return Px{0, 0, 0, 255};
    if (edge == EDGE_WRAP) return im.row(posmod(y, im.h))[posmod(x, im.w)];
    if (edge == EDGE_MIRROR) {
        x = posmod(x, im.w * 2); y = posmod(y, im.h * 2);
        return im.row(y < im.h ? y : im.h * 2 - 1 - y)[x < im.w ? x : im.w * 2 - 1 - x];
    }
    return im.row(std::clamp(y, 0, im.h - 1))[std::clamp(x, 0, im.w - 1)];
}
inline Px bilinear(const Image& im, float x, float y, int edge) {
    float fx = std::floor(x), fy = std::floor(y);
    int x0 = (int)fx, y0 = (int)fy;
    float tx = x - fx, ty = y - fy;
    if (tx < 0.002f && ty < 0.002f) return fetch(im, x0, y0, edge);
    Px a = fetch(im, x0, y0, edge), b = fetch(im, x0 + 1, y0, edge);
    Px c = fetch(im, x0, y0 + 1, edge), d = fetch(im, x0 + 1, y0 + 1, edge);
    float wa = (1 - tx) * (1 - ty), wb = tx * (1 - ty), wc = (1 - tx) * ty, wd = tx * ty;
    return Px{u8(a.r * wa + b.r * wb + c.r * wc + d.r * wd), u8(a.g * wa + b.g * wb + c.g * wc + d.g * wd),
              u8(a.b * wa + b.b * wb + c.b * wc + d.b * wd), u8(a.a * wa + b.a * wb + c.a * wc + d.a * wd)};
}

inline Px mixPx(Px a, Px b, float t) {
    return Px{u8(mixf(a.r, b.r, t)), u8(mixf(a.g, b.g, t)), u8(mixf(a.b, b.b, t)), a.a};
}
