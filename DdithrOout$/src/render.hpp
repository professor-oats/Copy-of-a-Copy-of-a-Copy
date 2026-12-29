// Picture -> flat palette cells -> screen effects.
#pragma once
#include "settings.hpp"
#include <memory>

static const uint16_t HOLE = 0xFFFF;        // transparent cell

// The dithered picture as palette indices. SVG and 3D export work from this.
struct Flat {
    int w = 0, h = 0;                       // output pixels
    int px = 1, gw = 0, gh = 0;             // cell size and cell counts
    std::vector<uint16_t> idx;
    std::vector<Px> pal;                    // dark to light
    std::vector<uint32_t> used;             // colors present before any were left out, 0xRRGGBB, most common first
};

struct Planes {                             // adjusted picture on the cell grid, 0..1
    int w = 0, h = 0;
    std::vector<float> c[3], tone;
    std::vector<uint8_t> cut;               // 1 = background, 2 = transparent in the source
};

struct Rendered {
    std::shared_ptr<const Flat> flat;
    std::shared_ptr<const Image> img;
};

// Remembers each stage, so moving a screen-effect slider doesn't dither again.
class Renderer {
public:
    Rendered render(const std::shared_ptr<const Image>& src, const Settings& s);
private:
    std::shared_ptr<const Image> lastSrc, sized;
    int lastWork = -1;
    std::vector<float> keyA, keyB, keyC;
    std::shared_ptr<Planes> planes;
    std::shared_ptr<const Flat> flat;
    std::shared_ptr<const Image> img;
    int outW = 0, outH = 0;
};

void initGlyphs();                          // call once, before any window exists
int workLongSide(const Settings& s, int srcLongSide);
Image resizeArea(const Image& in, int w, int h);
std::vector<uint32_t> rampColors(const Settings& s);
uint32_t hash32(uint32_t a, uint32_t b = 0, uint32_t c = 0);
