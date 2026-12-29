#include "effects.hpp"
#include "parallel.hpp"
#include "sample.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

// ---------------------------------------------------------------- helpers

uint32_t hash32(uint32_t a, uint32_t b, uint32_t c) {
    uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA77u ^ (c + 0x165667B1u) * 0xC2B2AE3Du;
    h ^= h >> 15; h *= 0x2C1B3C6Du;
    h ^= h >> 12; h *= 0x297A2D39u;
    return h ^ h >> 15;
}
static float rnd(uint32_t a, uint32_t b = 0, uint32_t c = 0) { return (hash32(a, b, c) >> 8) * (1.0f / 16777216.0f); }
static float srnd(uint32_t a, uint32_t b = 0, uint32_t c = 0) { return rnd(a, b, c) * 2 - 1; }

static const float PI = 3.14159265f;
static float clamp01(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
static float smooth(float a, float b, float x) {
    if (b <= a) return x >= a ? 1.f : 0.f;
    x = clamp01((x - a) / (b - a));
    return x * x * (3 - 2 * x);
}

static void rgb2hsv(Px p, float& h, float& s, float& v) {
    float mx = std::max({p.r, p.g, p.b}), mn = std::min({p.r, p.g, p.b}), d = mx - mn;
    v = mx / 255; s = mx > 0 ? d / mx : 0;
    if (d <= 0) { h = 0; return; }
    if (mx == p.r) h = (p.g - p.b) / d; else if (mx == p.g) h = 2 + (p.b - p.r) / d; else h = 4 + (p.r - p.g) / d;
    h /= 6; if (h < 0) h += 1;
}

static void gateTable(const Effect& e, float lut[256]) {
    float lo = std::min(e.lo, e.hi), hi = std::max(e.lo, e.hi), s = std::max(e.soft, 0.002f);
    for (int i = 0; i < 256; i++) {
        float l = i / 255.0f;
        float g = 1;
        if (lo > 0.001f) g *= smooth(lo - s, lo, l);
        if (hi < 0.999f) g *= 1 - smooth(hi, hi + s, l);
        lut[i] = e.invert ? 1 - g : g;
    }
}

void selection(const Effect& e, const Image& in, std::vector<uint8_t>& out) {
    float lut[256];
    gateTable(e, lut);
    out.resize(in.p.size());
    const Mask* m = e.mask && e.mask->size() == in.p.size() ? e.mask.get() : nullptr;
    parallelFor(in.h, [&](int y0, int y1) {
        for (size_t i = (size_t)y0 * in.w, n = (size_t)y1 * in.w; i < n; i++) {
            float g = lut[luma(in.p[i])];
            if (m) g *= (*m)[i] / 255.0f;
            out[i] = u8(g * 255);
        }
    });
}

// Walks an image along parallel lines at any angle, visiting each pixel exactly once.
struct Lines {
    int w, h, first, count, len, sign;
    bool horiz;
    float slope;
    Lines(int w_, int h_, float deg) : w(w_), h(h_) {
        float a = deg * PI / 180, c = std::cos(a), s = std::sin(a);
        horiz = std::fabs(c) >= std::fabs(s);
        slope = horiz ? s / c : c / s;
        if (std::fabs(slope) < 1e-4f) slope = 0;
        sign = (horiz ? c : s) >= 0 ? 1 : -1;
        len = horiz ? w : h;
        int span = (int)std::ceil(std::fabs(slope) * len) + 1;
        if (slope == 0) span = 0;
        first = -span;
        count = (horiz ? h : w) + 2 * span;
    }
    // Pixel indices along line n, in the direction of travel.
    void indices(int n, std::vector<uint32_t>& out) const {
        out.clear();
        int base = first + n, lim = horiz ? h : w;
        for (int k = 0; k < len; k++) {
            int m = sign > 0 ? k : len - 1 - k;
            int o = base + (int)std::floor(m * slope);
            if (o < 0 || o >= lim) continue;
            out.push_back(horiz ? (uint32_t)o * w + m : (uint32_t)m * w + o);
        }
    }
};

struct Rgbf { float r, g, b; };
static Rgbf unpack(float packed) {
    int c = (int)packed;
    return {(float)(c >> 16 & 255), (float)(c >> 8 & 255), (float)(c & 255)};
}

// ---------------------------------------------------------------- parameter tables

#define PALETTE "RGB\0CMY\0"
static const char* SEED_TIP = "Another number gives another arrangement";

static const std::vector<EffectDef>& defs() {
    static const std::vector<EffectDef> d = {
    {"sort", "Pixel sort", "Distort", "Sorts runs of pixels that fall inside the threshold range.",
     "Drag: direction and length of the runs", true, {
        {"key", "Sort by", PK::Choice, 0, 6, 0, "Brightness\0Hue\0Saturation\0Red\0Green\0Blue\0"},
        {"angle", "Direction", PK::Angle, 0, 360, 0},
        {"length", "Longest run", PK::Px, 2, 1000, 1000, nullptr, nullptr, 0, "Runs are cut at this length"},
        {"jitter", "Uneven runs", PK::Float, 0, 1, 0.3f},
        {"density", "Lines affected", PK::Float, 0, 1, 1},
        {"thick", "Line group", PK::Px, 1, 60, 1, nullptr, nullptr, 0, "Neighboring lines share the same random choice"},
        {"reverse", "Reverse order", PK::Toggle, 0, 1, 0},
        {"seed", "Seed", PK::Seed, 0, 9999, 1, nullptr, nullptr, 0, SEED_TIP}}},

    {"streak", "Streaks", "Distort", "Pulls color out of the pixels inside the threshold range, past the edge of the subject.",
     "Drag: direction and length of the streaks", true, {
        {"angle", "Direction", PK::Angle, 0, 360, 0},
        {"length", "Length", PK::Px, 1, 1000, 260},
        {"fade", "Fade out", PK::Float, 0, 1, 0.5f, nullptr, nullptr, 0, "0 keeps a hard end"},
        {"density", "Lines affected", PK::Float, 0, 1, 0.6f},
        {"thick", "Line thickness", PK::Px, 1, 60, 3},
        {"both", "Both directions", PK::Toggle, 0, 1, 0},
        {"seed", "Seed", PK::Seed, 0, 9999, 1, nullptr, nullptr, 0, SEED_TIP}}},

    {"split", "Color split", "Color", "Separates the picture into two or three colored copies and slides them apart.",
     "Drag: pull the copies apart (Shift moves the first one only)", false, {
        {"bands", "Bands", PK::Choice, 0, 2, 1, "Duo\0Triple\0"},
        {"palette", "Colors", PK::Choice, 0, 2, 0, PALETTE},
        {"pair", "Pair", PK::Choice, 0, 4, 0, "Red + cyan\0Green + magenta\0Blue + yellow\0Your own two\0", "pairshow", 1},
        {"pairc", "Pair", PK::Choice, 0, 3, 0, "Cyan + magenta\0Magenta + yellow\0Yellow + cyan\0", "pairshow", 2},
        {"t1", "First tint", PK::Color, 0, 0, (float)0xFF0D39, nullptr, "pairshow", 4},
        {"t2", "Second tint", PK::Color, 0, 0, (float)0x35FFF4, nullptr, "pairshow", 4},
        {"x1", "Band 1 x", PK::Px, -300, 300, -10}, {"y1", "Band 1 y", PK::Px, -300, 300, 0},
        {"x2", "Band 2 x", PK::Px, -300, 300, 0, nullptr, "bands", 2}, {"y2", "Band 2 y", PK::Px, -300, 300, 0, nullptr, "bands", 2},
        {"x3", "Last band x", PK::Px, -300, 300, 10}, {"y3", "Last band y", PK::Px, -300, 300, 0},
        {"repeat", "Repeat last band", PK::Px, 0, 200, 0, nullptr, nullptr, 0, "Draws the last band once more past its own edge, this far out"},
        {"ragged", "Ragged edges", PK::Px, 0, 200, 0, nullptr, nullptr, 0, "Random extra shift for each group of rows"},
        {"rows", "Ragged row height", PK::Px, 1, 60, 4},
        {"color", "Source color", PK::Float, 0, 1, 1, nullptr, nullptr, 0, "At 0 the copies are pure tinted light"},
        {"edge", "Edges", PK::Choice, 0, 4, 0, EDGE_OPTIONS},
        {"seed", "Seed", PK::Seed, 0, 9999, 1, nullptr, nullptr, 0, SEED_TIP}}},

    {"tone", "Duotone / tritone", "Color", "Repaints the picture in two or three colors, by brightness or across the frame.",
     "Drag: move the points where the colors change", false, {
        {"bands", "Bands", PK::Choice, 0, 2, 0, "Duo\0Triple\0"},
        {"palette", "Colors", PK::Choice, 0, 3, 0, "RGB\0CMY\0Custom\0"},
        {"rotate", "Swap order", PK::Int, 0, 2, 0, nullptr, "palette", 3},
        {"c1", "Color 1", PK::Color, 0, 0, (float)0x1040FF, nullptr, "palette", 4},
        {"c2", "Color 2", PK::Color, 0, 0, (float)0xFF2A6A, nullptr, "palette", 4},
        {"c3", "Color 3", PK::Color, 0, 0, (float)0xFFE14A, nullptr, "palette", 4},
        {"by", "Placed by", PK::Choice, 0, 2, 0, "Brightness\0Position\0"},
        {"angle", "Angle", PK::Angle, 0, 360, 0, nullptr, "by", 2},
        {"s1", "First change", PK::Float, 0, 1, 0.4f}, {"s2", "Second change", PK::Float, 0, 1, 0.7f, nullptr, "bands", 2},
        {"blur", "Band softness", PK::Float, 0, 1, 0.5f, nullptr, nullptr, 0, "0 gives flat, hard bands"},
        {"shade", "Keep shading", PK::Float, 0, 1, 0.8f},
        {"white", "Keep highlights", PK::Float, 0, 1, 0.3f},
        {"ragged", "Ragged edges", PK::Px, 0, 300, 0, nullptr, "by", 2},
        {"seed", "Seed", PK::Seed, 0, 9999, 1, nullptr, "by", 2, SEED_TIP}}},

    {"slice", "Slice shift", "Distort", "Cuts the picture into strips and slides them sideways.",
     "Drag: sideways sets the shift, up/down the strip height", false, {
        {"count", "Strips", PK::Int, 1, 200, 24},
        {"height", "Tallest strip", PK::Px, 1, 300, 40},
        {"shift", "Largest shift", PK::Px, 0, 600, 90},
        {"width", "Strip width", PK::Float, 0.05f, 1, 1},
        {"fringe", "Color fringe", PK::Px, 0, 400, 8},
        {"hold", "Held strips", PK::Float, 0, 1, 0, nullptr, nullptr, 0, "Share of strips that repeat a single row of pixels, with their colors pulled wide apart"},
        {"melt", "Held softness", PK::Px, 0, 100, 6},
        {"dir", "Strips run", PK::Choice, 0, 2, 0, "Across\0Down\0"},
        {"edge", "Edges", PK::Choice, 0, 4, 1, EDGE_OPTIONS},
        {"seed", "Seed", PK::Seed, 0, 9999, 1, nullptr, nullptr, 0, SEED_TIP}}},

    {"bars", "Color bars", "Color", "Saturated blocks of corrupted color, placed where the threshold range is.",
     "Drag: sideways sets bar length, up/down bar height", true, {
        {"palette", "Colors", PK::Choice, 0, 3, 2, "RGB\0CMY\0Both\0"},
        {"count", "Bars", PK::Int, 1, 150, 22},
        {"length", "Longest bar", PK::Px, 4, 1000, 420},
        {"height", "Tallest bar", PK::Px, 1, 200, 34},
        {"cell", "Color step", PK::Px, 2, 300, 46},
        {"wild", "Invented color", PK::Float, 0, 1, 0.4f, nullptr, nullptr, 0, "0 only exaggerates colors already there"},
        {"black", "Dropouts", PK::Float, 0, 1, 0, nullptr, nullptr, 0, "How many steps go black"},
        {"blur", "Blend steps", PK::Float, 0, 1, 0.4f},
        {"tail", "Fading ends", PK::Float, 0, 1, 0, nullptr, nullptr, 0, "How many bars fade out at one end instead of stopping"},
        {"seed", "Seed", PK::Seed, 0, 9999, 1, nullptr, nullptr, 0, SEED_TIP}}},

    {"blocks", "Macroblocks", "Distort", "Broken video compression: square blocks land in the wrong place or color.",
     "Drag: sideways sets the shift, up/down the block size", false, {
        {"w", "Block width", PK::Px, 4, 200, 32}, {"h", "Block height", PK::Px, 2, 200, 16},
        {"chance", "Broken blocks", PK::Float, 0, 1, 0.3f},
        {"clump", "Clumping", PK::Float, 0, 1, 0.7f},
        {"shift", "Largest shift", PK::Px, 0, 500, 70},
        {"tint", "Wrong color", PK::Float, 0, 1, 0.3f},
        {"seed", "Seed", PK::Seed, 0, 9999, 1, nullptr, nullptr, 0, SEED_TIP}}},

    {"wave", "Wave", "Distort", "Bends rows or columns back and forth.",
     "Drag: sideways sets the strength, up/down the wavelength", false, {
        {"shape", "Shape", PK::Choice, 0, 4, 0, "Sine\0Triangle\0Square\0Random\0"},
        {"dir", "Moves", PK::Choice, 0, 3, 0, "Sideways\0Up and down\0Both\0"},
        {"amp", "Strength", PK::Px, 0, 300, 18},
        {"period", "Wavelength", PK::Px, 2, 1000, 120},
        {"phase", "Phase", PK::Float, 0, 1, 0},
        {"edge", "Edges", PK::Choice, 0, 4, 0, EDGE_OPTIONS},
        {"seed", "Seed", PK::Seed, 0, 9999, 1, nullptr, "shape", 8, SEED_TIP}}},

    {"swirl", "Swirl and bulge", "Distort", "Twists, inflates or ripples a circle of the picture.",
     "Drag: move the center (Shift: size)", false, {
        {"cx", "Center x", PK::Float, 0, 1, 0.5f}, {"cy", "Center y", PK::Float, 0, 1, 0.5f},
        {"radius", "Radius", PK::Px, 10, 1000, 350},
        {"twist", "Twist", PK::Float, -720, 720, 120},
        {"bulge", "Bulge", PK::Float, -1, 1, 0},
        {"ripple", "Ripple", PK::Px, 0, 80, 0}, {"period", "Ripple spacing", PK::Px, 4, 200, 40},
        {"edge", "Edges", PK::Choice, 0, 4, 0, EDGE_OPTIONS}}},

    {"warp", "Hand warp", "Distort", "Push, twist or tear the picture by dragging on it.",
     "Drag on the picture to distort it", false, {
        {"mode", "Brush", PK::Choice, 0, 6, 0, "Push\0Torn slabs\0Twirl\0Bloat\0Pinch\0Restore\0"},
        {"slab", "Slab height", PK::Px, 1, 100, 12, nullptr, "mode", 2},
        {"amount", "Overall strength", PK::Float, -2, 3, 1, nullptr, nullptr, 0, "Scales everything painted so far"},
        {"edge", "Edges", PK::Choice, 0, 4, 0, EDGE_OPTIONS},
        {"seed", "Seed", PK::Seed, 0, 9999, 1, nullptr, "mode", 2, SEED_TIP}}},

    {"crt", "Screen lines", "Texture", "Scanlines and the colored dots of an old screen.",
     "Drag: sideways sets the dot size, up/down the line spacing", false, {
        {"period", "Line spacing", PK::Px, 2, 40, 6}, {"lines", "Line strength", PK::Float, 0, 1, 0.5f}, {"thin", "Line thickness", PK::Float, 0.05f, 0.95f, 0.45f, nullptr, nullptr, 0, "Share of the spacing that is dark"},
        {"palette", "Dot colors", PK::Choice, 0, 3, 0, "RGB\0CMY\0Plain grid\0"},
        {"dots", "Dot strength", PK::Float, 0, 1, 0}, {"pitch", "Dot size", PK::Px, 3, 40, 6}, {"lift", "Grid glow", PK::Float, 0, 1, 0, nullptr, "palette", 4, "Makes the grid visible in black areas"},
        {"gain", "Brightness", PK::Float, 0.5f, 3, 1.2f},
        {"vignette", "Dark corners", PK::Float, 0, 1, 0}}},

    {"static", "Static and scratches", "Texture", "Grain, white scratches and bands of lost signal.",
     "Drag: sideways sets scratch length, up/down the band height", false, {
        {"grain", "Grain", PK::Float, 0, 1, 0.15f}, {"color", "Colored grain", PK::Float, 0, 1, 0},
        {"scratches", "Scratches", PK::Int, 0, 300, 30}, {"length", "Longest scratch", PK::Px, 5, 1000, 300},
        {"bands", "Static bands", PK::Int, 0, 12, 0}, {"height", "Band height", PK::Px, 2, 300, 40},
        {"seed", "Seed", PK::Seed, 0, 9999, 1, nullptr, nullptr, 0, SEED_TIP}}},

    {"halftone", "Halftone and dither", "Texture", "Breaks tones into printed dots, lines or a pixel dither.",
     "Drag: sideways sets the dot size, up/down the strength", false, {
        {"style", "Pattern", PK::Choice, 0, 5, 0, "Dots\0Lines\0Ordered dither\0Random\0Fine grain\0"},
        {"plates", "Colors", PK::Choice, 0, 3, 2, "Black and white\0RGB light\0CMY ink\0"},
        {"cell", "Size", PK::Px, 2, 60, 8},
        {"amount", "Strength", PK::Float, 0, 1, 1},
        {"hard", "Hardness", PK::Float, 0, 1, 0.7f}}},

    {"crush", "Bit crush", "Texture", "Fewer colors, bigger pixels, flipped bits.",
     "Drag: sideways sets the pixel size, up/down the bits", false, {
        {"bits", "Bits per channel", PK::Int, 1, 8, 3},
        {"mosaic", "Pixel size", PK::Px, 1, 100, 1},
        {"flip", "Flip bits", PK::Int, 0, 255, 0}}},

    {"adjust", "Tone and color", "Color", "Basic correction. High contrast first makes every glitch read better.",
     "Drag: sideways sets contrast, up/down brightness", false, {
        {"bright", "Brightness", PK::Float, -1, 1, 0}, {"contrast", "Contrast", PK::Float, -1, 1, 0.3f},
        {"gamma", "Midtones", PK::Float, 0.2f, 3, 1}, {"sat", "Saturation", PK::Float, 0, 3, 1},
        {"hue", "Hue shift", PK::Angle, 0, 360, 0}, {"negative", "Negative", PK::Toggle, 0, 1, 0},
        {"auto", "Even out light", PK::Float, 0, 1, 0, nullptr, nullptr, 0, "Brightens dim subjects before anything else. The black background is ignored, and bright pictures stay as they are."}}},

    {"mirror", "Mirror", "Mirror and shape", "Reflects one side of the picture onto the other.",
     "Drag: move the mirror line (Shift: turn it)", false, {
        {"style", "Style", PK::Choice, 0, 5, 0, "One mirror\0Four-way\0Mirrored bands\0Flip sideways\0Flip upside down\0"},
        {"cx", "Center x", PK::Float, 0, 1, 0.5f, nullptr, "style", 7}, {"cy", "Center y", PK::Float, 0, 1, 0.5f, nullptr, "style", 7},
        {"angle", "Angle", PK::Angle, 0, 360, 0, nullptr, "style", 7},
        {"swap", "Use the other side", PK::Toggle, 0, 1, 0, nullptr, "style", 3},
        {"band", "Band width", PK::Px, 4, 500, 80, nullptr, "style", 4},
        {"edge", "Edges", PK::Choice, 0, 4, EDGE_MIRROR, EDGE_OPTIONS, "style", 7}}},

    {"kaleido", "Kaleidoscope", "Mirror and shape", "Repeats a wedge of the picture around the middle.",
     "Drag: choose which part is repeated (Shift: turn it)", false, {
        {"segments", "Mirrors", PK::Int, 1, 32, 6},
        {"cx", "Source x", PK::Float, 0, 1, 0.5f}, {"cy", "Source y", PK::Float, 0, 1, 0.5f},
        {"angle", "Source angle", PK::Angle, 0, 360, 0}, {"turn", "Pattern angle", PK::Angle, 0, 360, 0},
        {"zoom", "Zoom", PK::Float, 0.2f, 5, 1},
        {"edge", "Edges", PK::Choice, 0, 4, EDGE_MIRROR, EDGE_OPTIONS}}},

    {"polar", "Planet and tunnel", "Mirror and shape", "Bends the picture into a ball, a tunnel, or unrolls it into a strip.",
     "Drag: move the center (Shift: size)", false, {
        {"mode", "Shape", PK::Choice, 0, 3, 0, "Planet\0Tunnel\0Unroll\0"},
        {"cx", "Center x", PK::Float, 0, 1, 0.5f}, {"cy", "Center y", PK::Float, 0, 1, 0.5f},
        {"radius", "Size", PK::Px, 20, 1500, 600}, {"angle", "Turn", PK::Angle, 0, 360, 0},
        {"depth", "Depth", PK::Float, 0.2f, 4, 1, nullptr, "mode", 2},
        {"twist", "Twist", PK::Float, -2, 2, 0, nullptr, "mode", 3},
        {"seam", "Hide the seam", PK::Toggle, 0, 1, 1, nullptr, "mode", 3, "Mirrors the picture so its left and right edges meet"}}},

    {"tiles", "Tiles", "Mirror and shape", "Repeats the whole picture in a grid.",
     "Drag: sideways sets the columns, up/down the rows", false, {
        {"cols", "Columns", PK::Int, 1, 24, 3}, {"rows", "Rows", PK::Int, 1, 24, 3},
        {"mirror", "Mirror every other", PK::Toggle, 0, 1, 1},
        {"brick", "Shift every other row", PK::Float, 0, 1, 0}}},

    {"echo", "Echo", "Mirror and shape", "Stacks copies that shrink, turn or drift, like a camera filming its own screen.",
     "Drag: where the copies drift (Shift: turn and shrink)", false, {
        {"copies", "Copies", PK::Int, 1, 30, 8},
        {"zoom", "Size of each copy", PK::Float, 0.5f, 1.5f, 0.85f}, {"turn", "Turn each copy", PK::Float, -90, 90, 0},
        {"x", "Drift x", PK::Px, -300, 300, 0}, {"y", "Drift y", PK::Px, -300, 300, 0},
        {"fade", "Strength", PK::Float, 0.1f, 1, 1, nullptr, nullptr, 0, "Below 1, later copies fade away"},
        {"mirror", "Mirror every other", PK::Toggle, 0, 1, 0},
        {"mode", "Combine", PK::Choice, 0, 3, 0, "On top\0Lighter\0Darker\0"}}},

    {"glass", "Broken glass", "Distort", "Splits the picture into shards that slip, turn and flip.",
     "Drag: sideways sets the shift, up/down the shard size", false, {
        {"size", "Shard size", PK::Px, 8, 500, 110}, {"shift", "Largest shift", PK::Px, 0, 300, 30},
        {"turn", "Largest turn", PK::Float, 0, 180, 12}, {"flip", "Mirrored shards", PK::Float, 0, 1, 0},
        {"cracks", "Crack width", PK::Px, 0, 30, 2}, {"light", "Uneven light", PK::Float, 0, 1, 0.15f},
        {"edge", "Edges", PK::Choice, 0, 4, EDGE_MIRROR, EDGE_OPTIONS},
        {"seed", "Seed", PK::Seed, 0, 9999, 1, nullptr, nullptr, 0, SEED_TIP}}},

    {"melt", "Melt", "Distort", "Lets the picture run like wet paint.",
     "Drag: up/down sets where it starts, sideways the length", false, {
        {"dir", "Runs", PK::Choice, 0, 4, 0, "Down\0Up\0Right\0Left\0"},
        {"start", "Starts at", PK::Float, 0, 1, 0.4f}, {"length", "Drip length", PK::Px, 0, 1000, 260},
        {"width", "Drip width", PK::Px, 1, 200, 22}, {"uneven", "Unevenness", PK::Float, 0, 1, 0.8f},
        {"seed", "Seed", PK::Seed, 0, 9999, 1, nullptr, nullptr, 0, SEED_TIP}}},

    {"displace", "Brightness push", "Distort", "Light parts slide one way, dark parts the other.",
     "Drag: direction and strength", false, {
        {"angle", "Direction", PK::Angle, 0, 360, 0}, {"amount", "Strength", PK::Px, 0, 800, 120},
        {"middle", "Stays in place", PK::Float, 0, 1, 0.5f, nullptr, nullptr, 0, "Pixels of this brightness don't move"},
        {"smooth", "Smoothing", PK::Px, 0, 80, 4}, {"steps", "Steps", PK::Int, 0, 16, 0, nullptr, nullptr, 0, "Cuts the movement into flat steps; 0 is smooth"},
        {"edge", "Edges", PK::Choice, 0, 4, EDGE_MIRROR, EDGE_OPTIONS}}},

    {"stretch", "Pixel stretch", "Distort", "Freezes one line of pixels and pulls it across the picture.",
     "Drag: move the line, and up/down how ragged it is", false, {
        {"dir", "Pulls", PK::Choice, 0, 4, 0, "Right\0Left\0Down\0Up\0"},
        {"pos", "Line position", PK::Float, 0, 1, 0.5f}, {"length", "Length", PK::Px, 1, 1500, 1500},
        {"ragged", "Ragged edge", PK::Px, 0, 400, 0}, {"thick", "Row group", PK::Px, 1, 80, 3},
        {"resume", "Continue picture after", PK::Toggle, 0, 1, 1},
        {"seed", "Seed", PK::Seed, 0, 9999, 1, nullptr, nullptr, 0, SEED_TIP}}},

    {"smear", "Signal smear", "Distort", "Rows blur sideways and lose their color, like a tape or antenna with a bad signal.",
     "Drag: sideways sets the length, up/down the color error", false, {
        {"length", "Smear length", PK::Px, 0, 600, 90}, {"uneven", "Unevenness", PK::Float, 0, 1, 0.7f},
        {"rows", "Band height", PK::Px, 1, 200, 18},
        {"drift", "Color drift", PK::Px, 0, 300, 20, nullptr, nullptr, 0, "How far red, green and blue slide apart"},
        {"tint", "Color error", PK::Float, 0, 1, 0.4f, nullptr, nullptr, 0, "How strongly each row loses or gains red, green or blue"},
        {"dir", "Runs", PK::Choice, 0, 2, 0, "Across\0Down\0"},
        {"seed", "Seed", PK::Seed, 0, 9999, 1, nullptr, nullptr, 0, SEED_TIP}}},

    {"paint", "Brush", "Color", "Paint on the picture in color. Effects below it in the list will glitch the paint too.",
     "Drag to paint, right-drag to erase. Alt+click picks a color from the picture, Shift+click draws a straight line.", false, {
        {"brush", "Brush", PK::Choice, 0, 8, 0, "Pencil\0Round brush\0Marker\0Spray can\0Pixel blocks\0Glitch bars\0Dither\0Eraser\0"},
        {"size", "Size", PK::Px, 1, 400, 6},
        {"strength", "Brush opacity", PK::Float, 0.02f, 1, 1},
        {"softness", "Soft edge", PK::Float, 0, 1, 0.5f, nullptr, "brush", 1 << 1 | 1 << 6 | 1 << 7},
        {"angle", "Tip angle", PK::Angle, 0, 180, 45, nullptr, "brush", 1 << 2},
        {"block", "Block size", PK::Px, 1, 80, 8, nullptr, "brush", 1 << 4 | 1 << 6},
        {"colors", "Colors", PK::Choice, 0, 5, 0, "One color\0Blend two\0RGB in turn\0CMY in turn\0Rainbow\0", "brush", 127},
        {"c1", "Color", PK::Color, 0, 0, (float)0xFF2E93, nullptr, "colors", 3},
        {"c2", "Second color", PK::Color, 0, 0, (float)0x35F2FF, nullptr, "colors", 2},
        {"cycle", "Color length", PK::Px, 5, 1000, 200, nullptr, "colors", 30, "How far the brush travels before the colors repeat"}}},
    };
    return d;
}

const EffectDef& effectDef(int t) { return defs()[t]; }
const char* const kBlendNames = "Normal\0Lighten\0Darken\0Screen\0Multiply\0Add\0Difference\0";

int Effect::index(const char* key) const {
    const auto& ps = defs()[type].params;
    for (size_t i = 0; i < ps.size(); i++) if (!strcmp(ps[i].key, key)) return (int)i;
    return -1;
}
float Effect::get(const char* key) const {
    int i = index(key);
    if (i < 0) { fprintf(stderr, "no parameter '%s' in '%s'\n", key, defs()[type].key); abort(); }
    return v[i];
}
void Effect::set(const char* key, float x) { int i = index(key); if (i >= 0) { v[i] = x; touch(); } }
void Effect::touch() { static std::atomic<uint64_t> n{0}; rev = ++n; }

static float pxScale(int longSide) { return longSide > 0 ? longSide / 1000.0f : 1; }
float paramMax(const ParamDef& d, int L) { return d.kind == PK::Px ? std::max(d.lo + 4, std::ceil(d.hi * pxScale(L))) : d.hi; }
static float pxValue(const ParamDef& d, float x, int L) {
    x = std::round(x * pxScale(L));
    return d.lo >= 0 ? std::max(x, d.lo) : x;
}

Brush brushOf(const Effect& e, int L) {
    Brush b;
    b.kind = (int)e.get("brush"); b.colors = (int)e.get("colors");
    b.size = e.get("size"); b.strength = e.get("strength"); b.soft = e.get("softness"); b.angle = e.get("angle");
    b.block = std::max(1, (int)e.get("block")); b.cycle = e.get("cycle");
    auto px = [](float v) { int c = (int)v; return Px{(uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c, 255}; };
    b.c1 = px(e.get("c1")); b.c2 = px(e.get("c2"));
    b.unit = std::max(1, (int)std::lround(L / 1400.0f));
    return b;
}

Effect makeEffect(int type, int L) {
    Effect e;
    e.type = type;
    for (auto& d : defs()[type].params) e.v.push_back(d.kind == PK::Px ? pxValue(d, d.def, L) : d.def);
    if (type == FX_STREAK || type == FX_BARS) e.lo = 0.45f;
    if (type == FX_SORT) { e.lo = 0.25f; e.hi = 0.85f; }
    e.touch();
    return e;
}

// ---------------------------------------------------------------- effects

static void fxSort(const Effect& e, const Image& in, Image& out, const std::vector<uint8_t>& sel) {
    int key = (int)e.get("key"), maxLen = std::max(2, (int)e.get("length")), thick = std::max(1, (int)e.get("thick"));
    float jitter = e.get("jitter"), density = e.get("density");
    bool rev = e.get("reverse") > 0.5f;
    uint32_t seed = (uint32_t)e.get("seed");
    Lines L(in.w, in.h, e.get("angle"));
    auto keyOf = [key](Px p) -> int {
        if (key == 0) return luma(p);
        if (key >= 3) return key == 3 ? p.r : key == 4 ? p.g : p.b;
        float h, s, v; rgb2hsv(p, h, s, v);
        return u8((key == 1 ? h : s) * 255);
    };
    parallelFor(L.count, [&](int a, int b) {
        std::vector<uint32_t> idx;
        std::vector<Px> tmp;
        std::vector<uint8_t> keys;
        for (int n = a; n < b; n++) {
            uint32_t group = (uint32_t)(n / thick);
            if (rnd(seed, group, 1) >= density && density < 1) continue;
            L.indices(n, idx);
            size_t i = 0;
            uint32_t run = 0;
            while (i < idx.size()) {
                if (sel[idx[i]] < 128) { i++; continue; }
                size_t limit = std::max(2, (int)(maxLen * (1 - jitter * rnd(seed + 7, group, run++))));
                size_t j = i;
                while (j < idx.size() && j - i < limit && sel[idx[j]] >= 128) j++;
                size_t cnt = j - i;
                int start[257] = {0};
                keys.resize(cnt); tmp.resize(cnt);
                for (size_t k = 0; k < cnt; k++) {
                    int q = keyOf(in.p[idx[i + k]]);
                    keys[k] = (uint8_t)(rev ? 255 - q : q);
                    start[keys[k] + 1]++;
                }
                for (int k = 0; k < 256; k++) start[k + 1] += start[k];
                for (size_t k = 0; k < cnt; k++) tmp[start[keys[k]]++] = in.p[idx[i + k]];
                for (size_t k = 0; k < cnt; k++) out.p[idx[i + k]] = tmp[k];
                i = j;
            }
        }
    });
}

static void streakPass(const Effect& e, const Image& in, Image& out, float angle, uint32_t seed) {
    float length = e.get("length"), fade = e.get("fade"), density = e.get("density");
    int thick = std::max(1, (int)e.get("thick"));
    float lut[256];
    gateTable(e, lut);
    Lines L(in.w, in.h, angle);
    float power = fade * 2;
    parallelFor(L.count, [&](int a, int b) {
        std::vector<uint32_t> idx;
        for (int n = a; n < b; n++) {
            uint32_t group = (uint32_t)(n / thick);
            if (rnd(seed, group, 2) >= density && density < 1) continue;
            float len = std::max(1.f, length * std::pow(rnd(seed, group, 3), 1.5f));
            L.indices(n, idx);
            Px held{0, 0, 0, 0};
            float left = 0;
            for (uint32_t i : idx) {
                Px p = in.p[i];
                if (lut[luma(p)] >= 0.5f) { held = p; left = len; continue; }
                if (left <= 0) continue;
                float t = fade > 0 ? std::pow(left / len, power) : 1;
                out.p[i] = mixPx(out.p[i], held, t);
                left -= 1;
            }
        }
    });
}

static void fxStreak(const Effect& e, const Image& in, Image& out) {
    uint32_t seed = (uint32_t)e.get("seed");
    streakPass(e, in, out, e.get("angle"), seed);
    if (e.get("both") > 0.5f) streakPass(e, in, out, e.get("angle") + 180, seed + 991);
}

static void fxSplit(const Effect& e, const Image& in, Image& out) {
    bool triple = e.get("bands") > 0.5f, cmy = e.get("palette") > 0.5f;
    int pair = (int)e.get(cmy ? "pairc" : "pair"), edge = (int)e.get("edge");
    int ox[3] = {(int)e.get("x1"), (int)e.get("x2"), (int)e.get("x3")};
    int oy[3] = {(int)e.get("y1"), (int)e.get("y2"), (int)e.get("y3")};
    float ragged = e.get("ragged"), keep = e.get("color"), rep = e.get("repeat");
    bool own = !triple && !cmy && pair == 3;
    Rgbf t1 = unpack(e.get("t1")), t2 = unpack(e.get("t2"));
    float rl = std::max(1.f, std::hypot((float)ox[2], (float)oy[2]));
    int rx = ox[2] || oy[2] ? (int)std::lround(ox[2] / rl * rep) : (int)rep, ry = (int)std::lround(oy[2] / rl * rep);
    int rows = std::max(1, (int)e.get("rows"));
    uint32_t seed = (uint32_t)e.get("seed");
    auto gray = [keep](Px p) {
        if (keep >= 1) return p;
        uint8_t l = (uint8_t)luma(p);
        return mixPx(Px{l, l, l, p.a}, p, keep);
    };
    parallelFor(in.h, [&](int y0, int y1) {
        for (int y = y0; y < y1; y++) {
            int j[3] = {0, 0, 0};
            if (ragged > 0) for (int k = 0; k < 3; k++) j[k] = (int)(ragged * srnd(seed + k, y / rows) * rnd(seed + k, y / rows, 5));
            Px* o = out.row(y);
            for (int x = 0; x < in.w; x++) {
                Px s[3];
                for (int k = 0; k < 3; k++)
                    if (triple || k != 1) s[k] = gray(fetch(in, x - ox[k] - j[k], y - oy[k], edge));
                if (rep > 0) {      // a strip two steps wide, one step beyond the edge: a detached copy of its edge
                    Px p = gray(fetch(in, x - ox[2] - j[2] - rx, y - oy[2] - ry, edge)), q = gray(fetch(in, x - ox[2] - j[2] - 3 * rx, y - oy[2] - 3 * ry, edge));
                    auto m = [](uint8_t v, uint8_t n, uint8_t f) { return (uint8_t)std::max<int>(v, f - n); };
                    s[2].r = m(s[2].r, p.r, q.r); s[2].g = m(s[2].g, p.g, q.g); s[2].b = m(s[2].b, p.b, q.b);
                }
                Px a = s[0], b = s[1], c = s[2], r = o[x];
                if (own) {          // two exposures, each in its own tint, added like light
                    float k = luma(a) / 255.0f, l = luma(c) / 255.0f;
                    auto add = [&](float u, float v) { return u8(255 - (255 - u * k) * (255 - v * l) / 255); };
                    o[x] = Px{add(t1.r, t2.r), add(t1.g, t2.g), add(t1.b, t2.b), r.a};
                    continue;
                }
                if (!cmy && triple)       { r.r = a.r; r.g = b.g; r.b = c.b; }
                else if (!cmy) {          // one primary against its complement
                    r = c;
                    if (pair == 0) r.r = a.r; else if (pair == 1) r.g = a.g; else r.b = a.b;
                } else if (triple) {      // cyan, magenta and yellow light: each channel is shared by two copies
                    r.r = std::max(b.r, c.r); r.g = std::max(a.g, c.g); r.b = std::max(a.b, b.b);
                } else if (pair == 0)     { r.r = c.r; r.g = a.g; r.b = std::max(a.b, c.b); }
                else if (pair == 1)       { r.r = std::max(a.r, c.r); r.g = c.g; r.b = a.b; }
                else                      { r.r = a.r; r.g = std::max(a.g, c.g); r.b = c.b; }
                r.a = o[x].a;
                o[x] = r;
            }
        }
    });
}

static void fxTone(const Effect& e, const Image& in, Image& out) {
    bool triple = e.get("bands") > 0.5f, byPos = e.get("by") > 0.5f;
    int pal = (int)e.get("palette"), rot = (int)e.get("rotate");
    // Dark to light, so the picture still reads.
    Rgbf base[2][3] = {{{20, 40, 255}, {255, 20, 50}, {40, 255, 90}}, {{255, 0, 200}, {0, 225, 255}, {255, 235, 0}}};
    Rgbf c[3];
    if (pal == 2) { c[0] = unpack(e.get("c1")); c[1] = unpack(e.get("c2")); c[2] = unpack(e.get("c3")); }
    else for (int k = 0; k < 3; k++) c[k] = base[pal][triple ? (k + rot) % 3 : (rot == 0 ? k : rot == 1 ? 1 - std::min(k, 1) : k + (k < 2))];
    float s1 = e.get("s1"), s2 = e.get("s2"), blur = e.get("blur"), shade = e.get("shade"), white = e.get("white");
    float ragged = e.get("ragged");
    uint32_t seed = (uint32_t)e.get("seed");
    float an = e.get("angle") * PI / 180, ca = std::cos(an), sa = std::sin(an);
    float ext = std::fabs(ca) * in.w + std::fabs(sa) * in.h;
    if (triple && s2 < s1) std::swap(s1, s2);
    float half = std::max(0.002f, blur * 0.5f);
    parallelFor(in.h, [&](int y0, int y1) {
        for (int y = y0; y < y1; y++) {
            float j = ragged * srnd(seed, y / 2) * rnd(seed, y / 14, 3) * 2;
            for (int x = 0; x < in.w; x++) {
                Px p = in.row(y)[x];
                float l = luma(p) / 255.0f;
                float t = byPos ? 0.5f + ((x - in.w * 0.5f) * ca + (y - in.h * 0.5f) * sa + j) / ext : l;
                float k1 = smooth(s1 - half, s1 + half, t);
                Rgbf q{mixf(c[0].r, c[1].r, k1), mixf(c[0].g, c[1].g, k1), mixf(c[0].b, c[1].b, k1)};
                if (triple) {
                    float k2 = smooth(s2 - half, s2 + half, t);
                    q = {mixf(q.r, c[2].r, k2), mixf(q.g, c[2].g, k2), mixf(q.b, c[2].b, k2)};
                }
                float m = mixf(1, std::min(1.f, l * 1.6f), shade);
                float w = white * smooth(0.6f, 1, l);
                Px& o = out.row(y)[x];
                o.r = u8(mixf(q.r * m, 255, w)); o.g = u8(mixf(q.g * m, 255, w)); o.b = u8(mixf(q.b * m, 255, w));
            }
        }
    });
}

static void fxSlice(const Effect& e, const Image& in, Image& out) {
    int count = (int)e.get("count"), edge = (int)e.get("edge");
    float height = e.get("height"), shift = e.get("shift"), width = e.get("width"), fringe = e.get("fringe");
    bool down = e.get("dir") > 0.5f;
    uint32_t seed = (uint32_t)e.get("seed");
    int across = down ? in.h : in.w, stack = down ? in.w : in.h;
    for (int n = 0; n < count; n++) {
        float r = rnd(seed, n, 1);
        int hh = std::max(1, (int)(height * r * r));
        int s0 = (int)(rnd(seed, n, 2) * stack) - hh / 2;
        int sh = (int)(shift * srnd(seed, n, 3));
        int fr = (int)std::lround(fringe * srnd(seed, n, 4));
        int len = width >= 0.999f ? across : (int)(across * width * (0.3f + 0.7f * rnd(seed, n, 5)));
        int a0 = width >= 0.999f ? 0 : (int)(rnd(seed, n, 6) * (across + len)) - len;
        int s1 = std::min(stack, s0 + hh), a1 = std::min(across, a0 + len);
        if (rnd(seed, n, 7) < e.get("hold")) {
            // One row for the whole strip. Red, green and blue drift separately, which is what turns an edge into a run of colors.
            int mid = std::clamp((s0 + s1) / 2, 0, stack - 1), soft = (int)(e.get("melt") * rnd(seed, n, 8));
            int off[3];
            for (int c = 0; c < 3; c++) off[c] = sh + (int)(fringe * srnd(seed, n, 10 + c));
            for (int a = std::max(0, a0); a < a1; a++) {
                uint8_t v[3];
                for (int c = 0; c < 3; c++) {
                    int t = 0, k = 0;
                    for (int i = -soft; i <= soft; i += std::max(1, soft / 6), k++) {
                        Px p = down ? fetch(in, mid, a - off[c] + i, edge) : fetch(in, a - off[c] + i, mid, edge);
                        t += (&p.r)[c];
                    }
                    v[c] = (uint8_t)(t / k);
                }
                for (int s = std::max(0, s0); s < s1; s++) { Px& o = down ? out.row(a)[s] : out.row(s)[a]; o = Px{v[0], v[1], v[2], o.a}; }
            }
            continue;
        }
        for (int s = std::max(0, s0); s < s1; s++)
            for (int a = std::max(0, a0); a < a1; a++) {
                auto src = [&](int o) { return down ? fetch(in, s, a - o, edge) : fetch(in, a - o, s, edge); };
                Px p = src(sh);
                if (fr) { p.r = src(sh + fr).r; p.b = src(sh - fr).b; }
                Px& o = down ? out.row(a)[s] : out.row(s)[a];
                p.a = o.a; o = p;
            }
    }
}

static void fxBars(const Effect& e, const Image& in, Image& out, const std::vector<uint8_t>& sel) {
    int pal = (int)e.get("palette"), count = (int)e.get("count");
    float length = e.get("length"), height = e.get("height"), cell = std::max(2.f, e.get("cell"));
    float wild = e.get("wild"), blur = e.get("blur");
    uint32_t seed = (uint32_t)e.get("seed");
    static const Rgbf cols[8] = {{255, 0, 30}, {0, 255, 40}, {20, 20, 255}, {0, 240, 255}, {255, 0, 235}, {255, 240, 0}, {245, 240, 240}, {245, 240, 240}};
    for (int n = 0; n < count; n++) {
        int cx = -1, cy = 0;
        for (int t = 0; t < 60; t++) {              // look for a spot the threshold accepts
            int x = (int)(rnd(seed, n, 100 + t) * in.w), y = (int)(rnd(seed, n, 300 + t) * in.h);
            if (sel[(size_t)y * in.w + x] >= 128) { cx = x; cy = y; break; }
        }
        if (cx < 0) continue;
        float q = rnd(seed, n, 1);
        int hh = std::max(1, (int)(height * (0.15f + 0.85f * q * q)));
        int len = std::max(2, (int)(length * (0.15f + 0.85f * rnd(seed, n, 2))));
        int x0 = cx - (int)(len * rnd(seed, n, 3)), y0 = cy - hh / 2;
        // Work out the colored cells first, then draw.
        std::vector<int> ends;
        std::vector<Rgbf> col;
        for (int x = 0, k = 0; x < len; k++) {
            int wdt = std::max(2, (int)(cell * (0.25f + 1.2f * rnd(seed, n, 500 + k))));
            Px p = fetch(in, x0 + x + wdt / 2, cy, EDGE_STRETCH);
            Rgbf c;
            if (rnd(seed, n, 1500 + k) < wild) {
                float u = rnd(seed, n, 2500 + k);
                c = pal == 0 ? cols[u > 0.85f ? 6 : (int)(u / 0.85f * 3)] : pal == 1 ? cols[u > 0.85f ? 6 : 3 + (int)(u / 0.85f * 3)] : cols[(int)(u * 8)];
            } else {
                // push colors that are there towards the corners of the color cube
                float avg = (p.r + p.g + p.b) / 3.0f;
                auto push = [&](float v) { return std::clamp(avg + (v - avg) * 5 + (v > 128 ? 60.f : -40.f), 0.f, 255.f); };
                c = {push(p.r), push(p.g), push(p.b)};
                if (pal != 2) {
                    float mx = std::max({c.r, c.g, c.b}), mn = std::min({c.r, c.g, c.b});
                    if (mx - mn > 60) {
                        float lvl = mx / 255;
                        int ch = pal == 0 ? (c.r == mx ? 0 : c.g == mx ? 1 : 2) : 3 + (c.r == mn ? 0 : c.g == mn ? 1 : 2);
                        c = {cols[ch].r * lvl, cols[ch].g * lvl, cols[ch].b * lvl};
                    }
                }
            }
            if (rnd(seed, n, 3500 + k) < e.get("black")) c = {0, 0, 0};
            x += wdt;
            ends.push_back(x); col.push_back(c);
        }
        bool fades = rnd(seed, n, 4) < e.get("tail"), left = rnd(seed, n, 5) < 0.4f;
        float tail = len * (0.15f + 0.35f * rnd(seed, n, 6));
        size_t k = 0;
        for (int x = 0; x < len; x++) {
            float solid = fades ? smooth(0, 1, (left ? x + 0.5f : len - x - 0.5f) / tail) : 1;
            while (k + 1 < ends.size() && x >= ends[k]) k++;
            Rgbf c = col[k];
            int begin = k ? ends[k - 1] : 0;
            if (k + 1 < col.size()) {
                float t = (x - begin) / (float)(ends[k] - begin);
                float m = blur > 0 ? smooth(1 - blur, 1, t) : 0;
                c = {mixf(c.r, col[k + 1].r, m), mixf(c.g, col[k + 1].g, m), mixf(c.b, col[k + 1].b, m)};
            }
            int px = x0 + x;
            if (px < 0 || px >= in.w) continue;
            for (int y = std::max(0, y0); y < std::min(in.h, y0 + hh); y++) {
                Px& o = out.row(y)[px];
                o.r = u8(mixf(o.r, c.r, solid)); o.g = u8(mixf(o.g, c.g, solid)); o.b = u8(mixf(o.b, c.b, solid));
            }
        }
    }
}

static float valueNoise(float x, float y, uint32_t seed) {
    float fx = std::floor(x), fy = std::floor(y);
    int ix = (int)fx, iy = (int)fy;
    float tx = smooth(0, 1, x - fx), ty = smooth(0, 1, y - fy);
    return mixf(mixf(rnd(seed, ix, iy), rnd(seed, ix + 1, iy), tx), mixf(rnd(seed, ix, iy + 1), rnd(seed, ix + 1, iy + 1), tx), ty);
}

static void fxBlocks(const Effect& e, const Image& in, Image& out) {
    int bw = std::max(1, (int)e.get("w")), bh = std::max(1, (int)e.get("h"));
    float chance = e.get("chance"), clump = e.get("clump"), shift = e.get("shift"), tint = e.get("tint");
    uint32_t seed = (uint32_t)e.get("seed");
    int rows = (in.h + bh - 1) / bh;
    parallelFor(rows, [&](int r0, int r1) {
        for (int by = r0; by < r1; by++)
            for (int bx = 0; bx * bw < in.w; bx++) {
                float n = smooth(0.2f, 0.8f, valueNoise(bx / 5.0f, by / 5.0f, seed + 50));
                if (mixf(rnd(seed, bx, by), 1 - n, clump) >= chance) continue;
                int dx = (int)(shift * srnd(seed + 1, bx, by)), dy = (int)(shift * 0.35f * srnd(seed + 2, bx, by));
                int swap = rnd(seed + 3, bx, by) < tint ? 1 + (int)(rnd(seed + 4, bx, by) * 5) : 0;
                for (int y = by * bh; y < std::min(in.h, (by + 1) * bh); y++)
                    for (int x = bx * bw; x < std::min(in.w, (bx + 1) * bw); x++) {
                        Px p = fetch(in, x + dx, y + dy, EDGE_STRETCH), q = p;
                        switch (swap) {
                            case 1: q.r = p.b; q.b = p.g; q.g = p.r; break;
                            case 2: q.g = q.g / 4; q.r = u8(p.r * 1.5f + 30); q.b = u8(p.b * 1.5f + 30); break;   // magenta
                            case 3: q.r = q.r / 4; q.g = u8(p.g * 1.4f + 20); q.b = u8(p.b * 1.5f + 30); break;   // cyan
                            case 4: q.r = p.g; q.g = p.b; q.b = p.r; break;
                            case 5: q.r ^= 0x80; q.b ^= 0x40; break;
                        }
                        Px& o = out.row(y)[x];
                        q.a = o.a; o = q;
                    }
            }
    });
}

static float waveShape(int shape, float t, uint32_t seed) {
    float f = t - std::floor(t);
    switch (shape) {
        case 0: return std::sin(t * 2 * PI);
        case 1: return f < 0.25f ? 4 * f : f < 0.75f ? 2 - 4 * f : 4 * f - 4;
        case 2: return f < 0.5f ? 1.f : -1.f;
        default: return srnd(seed, (uint32_t)(int)std::floor(t * 2)) ;
    }
}

static void fxWave(const Effect& e, const Image& in, Image& out) {
    int shape = (int)e.get("shape"), dir = (int)e.get("dir"), edge = (int)e.get("edge");
    float amp = e.get("amp"), period = std::max(1.f, e.get("period")), phase = e.get("phase");
    uint32_t seed = (uint32_t)e.get("seed");
    std::vector<float> col(in.w);
    for (int x = 0; x < in.w; x++) col[x] = dir != 0 ? amp * waveShape(shape, x / period + phase, seed + 1) : 0;
    parallelFor(in.h, [&](int y0, int y1) {
        for (int y = y0; y < y1; y++) {
            float dx = dir != 1 ? amp * waveShape(shape, y / period + phase, seed) : 0;
            for (int x = 0; x < in.w; x++) out.row(y)[x] = bilinear(in, x + dx, y + col[x], edge);
        }
    });
}

static void fxSwirl(const Effect& e, const Image& in, Image& out) {
    float cx = e.get("cx") * in.w, cy = e.get("cy") * in.h, R = std::max(1.f, e.get("radius"));
    float twist = e.get("twist") * PI / 180, bulge = e.get("bulge"), ripple = e.get("ripple"), period = std::max(1.f, e.get("period"));
    int edge = (int)e.get("edge");
    parallelFor(in.h, [&](int y0, int y1) {
        for (int y = y0; y < y1; y++)
            for (int x = 0; x < in.w; x++) {
                float dx = x - cx, dy = y - cy, d = std::sqrt(dx * dx + dy * dy);
                if (d >= R) continue;
                float f = 1 - d / R; f = f * f * (3 - 2 * f);
                float a = twist * f, c = std::cos(a), s = std::sin(a);
                float k = 1 - bulge * f * 0.9f;
                if (ripple > 0 && d > 0.5f) k += ripple * f * std::sin(d / period * 2 * PI) / d;
                out.row(y)[x] = bilinear(in, cx + (dx * c - dy * s) * k, cy + (dx * s + dy * c) * k, edge);
            }
    });
}

WarpField::WarpField(int w, int h) {
    step = std::max(1, (int)std::ceil(std::max(w, h) / 1400.0f));
    gw = (w - 1) / step + 2; gh = (h - 1) / step + 2;
    d.assign((size_t)gw * gh * 2, 0);
}
void WarpField::sample(float x, float y, float& dx, float& dy) const {
    x = std::clamp(x / step, 0.f, gw - 1.001f); y = std::clamp(y / step, 0.f, gh - 1.001f);
    int ix = (int)x, iy = (int)y;
    float tx = x - ix, ty = y - iy;
    const float* a = &d[((size_t)iy * gw + ix) * 2];
    const float* b = a + (size_t)gw * 2;
    dx = mixf(mixf(a[0], a[2], tx), mixf(b[0], b[2], tx), ty);
    dy = mixf(mixf(a[1], a[3], tx), mixf(b[1], b[3], tx), ty);
}
void WarpField::stamp(int mode, float cx, float cy, float mx, float my, float R, float strength, float slab, int seed) {
    int x0 = std::max(0, (int)((cx - R) / step)), x1 = std::min(gw - 1, (int)((cx + R) / step) + 1);
    int y0 = std::max(0, (int)((cy - R) / step)), y1 = std::min(gh - 1, (int)((cy + R) / step) + 1);
    if (x1 < x0 || y1 < y0) return;
    int bw = x1 - x0 + 1;
    std::vector<float> tmp((size_t)bw * (y1 - y0 + 1) * 2);
    for (int gy = y0; gy <= y1; gy++)
        for (int gx = x0; gx <= x1; gx++) {
            float px = (float)gx * step, py = (float)gy * step, dx = px - cx, dy = py - cy;
            float r = std::sqrt(dx * dx + dy * dy) / R;
            float f = r >= 1 ? 0 : (1 - r * r) * (1 - r * r) * strength;
            float qx = px, qy = py, keep = 1;       // where this point now reads from
            switch (mode) {
                case WARP_PUSH: qx -= mx * f; qy -= my * f; break;
                case WARP_SLABS:
                    if (std::fabs(dx) < R && std::fabs(dy) < R)
                        qx -= mx * strength * (rnd((uint32_t)seed, (uint32_t)(py / std::max(1.f, slab))) * 1.6f - 0.3f);
                    break;
                case WARP_TWIRL: { float a = 0.12f * f, c = std::cos(a), s = std::sin(a);
                    qx = cx + dx * c - dy * s; qy = cy + dx * s + dy * c; break; }
                case WARP_BLOAT: qx -= dx * 0.05f * f; qy -= dy * 0.05f * f; break;
                case WARP_PINCH: qx += dx * 0.05f * f; qy += dy * 0.05f * f; break;
                case WARP_RESTORE: keep = 1 - std::min(1.f, f * 0.35f); break;
            }
            float ax, ay;
            sample(qx, qy, ax, ay);
            float* t = &tmp[((size_t)(gy - y0) * bw + gx - x0) * 2];
            t[0] = (ax + qx - px) * keep; t[1] = (ay + qy - py) * keep;
        }
    for (int gy = y0; gy <= y1; gy++)
        memcpy(&d[((size_t)gy * gw + x0) * 2], &tmp[(size_t)(gy - y0) * bw * 2], (size_t)bw * 2 * sizeof(float));
}

static void fxWarp(const Effect& e, const Image& in, Image& out) {
    if (!e.warp) return;
    float amount = e.get("amount");
    int edge = (int)e.get("edge");
    const WarpField& f = *e.warp;
    parallelFor(in.h, [&](int y0, int y1) {
        for (int y = y0; y < y1; y++)
            for (int x = 0; x < in.w; x++) {
                float dx, dy;
                f.sample((float)x, (float)y, dx, dy);
                if (dx != 0 || dy != 0) out.row(y)[x] = bilinear(in, x + dx * amount, y + dy * amount, edge);
            }
    });
}

static void fxCrt(const Effect& e, const Image& in, Image& out) {
    int period = std::max(2, (int)e.get("period")), pitch = std::max(3, (int)e.get("pitch"));
    float lines = e.get("lines"), dots = e.get("dots"), gain = e.get("gain"), vig = e.get("vignette");
    bool cmy = e.get("palette") == 1, grid = e.get("palette") == 2;
    float thin = e.get("thin"), lift = grid ? e.get("lift") * 110 : 0;
    parallelFor(in.h, [&](int y0, int y1) {
        for (int y = y0; y < y1; y++) {
            float ph = (y % period + 0.5f) / period;
            float s = 1 - lines * clamp01((ph - 1 + thin) * period + 0.5f);        // dark part at the end of each step, one-pixel edge
            float vy = (y + 0.5f) / in.h * 2 - 1;
            for (int x = 0; x < in.w; x++) {
                Px& o = out.row(y)[x];
                float m[3] = {1, 1, 1};
                float add = 0;
                if (grid && dots > 0) {
                    // One lit row and column per step, brightest where they cross.
                    int lit = (x % pitch * 3 < pitch) + (y % pitch * 3 < pitch);
                    m[0] = m[1] = m[2] = 1 - dots * (lit == 2 ? 0 : lit == 1 ? 0.45f : 0.85f);
                    add = lift * dots * (lit == 2 ? 1 : lit == 1 ? 0.12f : 0);
                } else if (dots > 0) {
                    int k = x % pitch * 3 / pitch;
                    bool gap = y % pitch == pitch - 1;
                    for (int c = 0; c < 3; c++) {
                        bool lit = cmy ? c != k : c == k;
                        m[c] = 1 - dots * (gap ? 0.95f : lit ? 0 : 0.85f);
                    }
                }
                float q = s * gain;
                if (vig > 0) { float vx = (x + 0.5f) / in.w * 2 - 1; q *= 1 - vig * smooth(0.5f, 2, vx * vx + vy * vy); }
                o.r = u8(o.r * m[0] * q + add); o.g = u8(o.g * m[1] * q + add); o.b = u8(o.b * m[2] * q + add);
            }
        }
    });
}

static void fxStatic(const Effect& e, const Image& in, Image& out) {
    float grain = e.get("grain"), color = e.get("color"), length = e.get("length"), height = e.get("height");
    int scratches = (int)e.get("scratches"), bands = (int)e.get("bands");
    uint32_t seed = (uint32_t)e.get("seed");
    int unit = std::max(1, (int)std::lround(std::max(in.w, in.h) / 900.0f));     // keep texture visible on big images
    std::vector<uint8_t> lost(in.h, 0);
    for (int n = 0; n < bands; n++) {
        int hh = std::max(2, (int)(height * (0.3f + 0.7f * rnd(seed, n, 11)))), y0 = (int)(rnd(seed, n, 12) * in.h) - hh / 2;
        for (int y = std::max(0, y0); y < std::min(in.h, y0 + hh); y++) lost[y] = 1;
    }
    parallelFor(in.h, [&](int y0, int y1) {
        for (int y = y0; y < y1; y++) {
            int gy = y / unit;
            for (int x = 0; x < in.w; x++) {
                int gx = x / unit;
                Px& o = out.row(y)[x];
                if (lost[y]) {
                    int run = 1 + (int)(hash32(seed + 5, gy) % 14);
                    float a = rnd(seed + 6, gx / run, gy), b = rnd(seed + 7, gx, gy);
                    float v = (a * 0.6f + b * 0.4f) * 190 * (0.35f + 0.65f * rnd(seed + 8, gy));
                    o.r = u8(o.r * 0.2f + v); o.g = u8(o.g * 0.2f + v); o.b = u8(o.b * 0.2f + v);
                } else if (grain > 0) {
                    float n = srnd(seed + 1, gx, gy), k = grain * 150;
                    float r = n, g = n, b = n;
                    if (color > 0) {
                        r = mixf(n, srnd(seed + 2, gx, gy), color); g = mixf(n, srnd(seed + 3, gx, gy), color); b = mixf(n, srnd(seed + 4, gx, gy), color);
                    }
                    o.r = u8(o.r + r * k); o.g = u8(o.g + g * k); o.b = u8(o.b + b * k);
                }
            }
        }
    });
    for (int n = 0; n < scratches; n++) {
        int y = (int)(rnd(seed, n, 21) * in.h), len = std::max(2, (int)(length * std::pow(rnd(seed, n, 22), 2.f)));
        int x0 = (int)(rnd(seed, n, 23) * (in.w + len)) - len;
        int th = rnd(seed, n, 24) < 0.8f ? unit : unit * 3;
        float br = 0.25f + 0.75f * rnd(seed, n, 25);
        for (int yy = y; yy < std::min(in.h, y + th); yy++)
            for (int x = std::max(0, x0); x < std::min(in.w, x0 + len); x++) {
                float t = br * std::min(1.f, std::min(x - x0, x0 + len - x) / (0.15f * len + 1) + 0.2f);
                Px& o = out.row(yy)[x];
                o = Px{u8(mixf(o.r, 240, t)), u8(mixf(o.g, 240, t)), u8(mixf(o.b, 240, t)), o.a};
            }
    }
}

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

static void fxHalftone(const Effect& e, const Image& in, Image& out) {
    static const uint8_t bayer[8][8] = {{0,32,8,40,2,34,10,42},{48,16,56,24,50,18,58,26},{12,44,4,36,14,46,6,38},{60,28,52,20,62,30,54,22},
                                        {3,35,11,43,1,33,9,41},{51,19,59,27,49,17,57,25},{15,47,7,39,13,45,5,37},{63,31,55,23,61,29,53,21}};
    int style = (int)e.get("style"), plates = (int)e.get("plates");
    float cell = std::max(2.f, e.get("cell")), amount = e.get("amount"), hard = e.get("hard");
    int block = std::max(1, (int)std::lround(cell / 4));
    float soft = mixf(0.6f, 0.04f, hard);
    const float ang[3] = {15, 75, 45};
    float cs[3], sn[3];
    for (int k = 0; k < 3; k++) { float a = (plates == 0 ? 45 : ang[k]) * PI / 180; cs[k] = std::cos(a); sn[k] = std::sin(a); }
    static const std::vector<float> none;
    const std::vector<float>& grain = style == 4 ? blueNoise() : none;
    // Threshold in 0..1: the tone at which this pixel switches on.
    auto screen = [&](int x, int y, int k) -> float {
        if (style == 2) return (bayer[y / block & 7][x / block & 7] + 0.5f) / 64;
        if (style == 3) return rnd(17 + k, x / block, y / block);
        if (style == 4) return grain[(y / block & 63) * 64 + (x / block & 63)];      // same for all channels, so it stays gray
        float u = (x * cs[k] + y * sn[k]) * PI / cell * 2, v = (-x * sn[k] + y * cs[k]) * PI / cell * 2;
        return style == 1 ? 0.5f + 0.5f * std::sin(v) : 0.5f + 0.25f * (std::cos(u) + std::cos(v));
    };
    auto on = [&](float tone, float th) { return smooth(th - soft / 2, th + soft / 2, tone + (tone - 0.5f) * soft); };
    parallelFor(in.h, [&](int y0, int y1) {
        for (int y = y0; y < y1; y++)
            for (int x = 0; x < in.w; x++) {
                Px p = in.row(y)[x];
                float r, g, b;
                if (plates == 0) r = g = b = on(luma(p) / 255.0f, screen(x, y, 0));
                else if (plates == 1) { r = on(p.r / 255.f, screen(x, y, 0)); g = on(p.g / 255.f, screen(x, y, 1)); b = on(p.b / 255.f, screen(x, y, 2)); }
                else { r = 1 - on(1 - p.r / 255.f, screen(x, y, 0)); g = 1 - on(1 - p.g / 255.f, screen(x, y, 1)); b = 1 - on(1 - p.b / 255.f, screen(x, y, 2)); }
                out.row(y)[x] = Px{u8(mixf(p.r, r * 255, amount)), u8(mixf(p.g, g * 255, amount)), u8(mixf(p.b, b * 255, amount)), p.a};
            }
    });
}

static void fxCrush(const Effect& e, const Image& in, Image& out) {
    int bits = std::clamp((int)e.get("bits"), 1, 8), m = std::max(1, (int)e.get("mosaic")), flip = (int)e.get("flip");
    int levels = (1 << bits) - 1;
    uint8_t lut[256];
    for (int i = 0; i < 256; i++) lut[i] = (uint8_t)((int)(std::lround(i / 255.0 * levels) * 255 / levels) ^ flip);
    int rows = (in.h + m - 1) / m;
    parallelFor(rows, [&](int r0, int r1) {
        for (int by = r0; by < r1; by++)
            for (int x0 = 0; x0 < in.w; x0 += m) {
                int x1 = std::min(in.w, x0 + m), ya = by * m, yb = std::min(in.h, ya + m);
                uint64_t s[3] = {0, 0, 0}, n = (uint64_t)(x1 - x0) * (yb - ya);
                for (int y = ya; y < yb; y++) for (int x = x0; x < x1; x++) { Px p = in.row(y)[x]; s[0] += p.r; s[1] += p.g; s[2] += p.b; }
                uint8_t r = lut[s[0] / n], g = lut[s[1] / n], b = lut[s[2] / n];
                for (int y = ya; y < yb; y++) for (int x = x0; x < x1; x++) { Px& o = out.row(y)[x]; o.r = r; o.g = g; o.b = b; }
            }
    });
}

static void fxAdjust(const Effect& e, const Image& in, Image& out) {
    float br = e.get("bright"), co = e.get("contrast"), ga = e.get("gamma"), sat = e.get("sat"), hue = e.get("hue") * PI / 180;
    bool neg = e.get("negative") > 0.5f;
    float k = co >= 0 ? 1 + co * 4 : 1 + co;
    // Measure the subject, not the black around it: its brightest parts and its middle tone.
    float gain = 1, lift = 1, au = e.get("auto");
    if (au > 0) {
        std::vector<uint32_t> hist(256, 0);
        uint64_t total = 0, acc = 0;
        for (Px p : in.p) { int l = luma(p); if (l > 14) { hist[l]++; total++; } }
        if (total > in.p.size() / 500) {
            int hi = 255, mid = 15;
            for (; hi > 40 && (acc += hist[hi]) < total / 50; hi--) {}
            acc = 0;
            for (; mid < 255 && (acc += hist[mid]) < total / 2; mid++) {}
            gain = std::clamp(245.0f / hi, 1.f, 3.f);
            float m = std::min(0.95f, mid / 255.0f * gain);
            if (m < 0.42f) lift = std::clamp(std::log(0.42f) / std::log(m), 0.45f, 1.f);
            gain = mixf(1, gain, au); lift = mixf(1, lift, au);
        }
    }
    float lut[256];
    for (int i = 0; i < 256; i++) {
        float x = std::min(1.f, i / 255.0f * gain);
        if (lift < 1) x = mixf(x, std::pow(x, lift), clamp01((i - 6) / 24.0f));      // leave the background black
        x = std::pow(x, 1 / ga);
        x = clamp01((x - 0.5f) * k + 0.5f + br);
        lut[i] = (neg ? 1 - x : x) * 255;
    }
    float c = std::cos(hue), s = std::sin(hue);
    // Rotation about the gray axis, luma-preserving.
    float m[9] = {.299f + .701f * c + .168f * s, .587f - .587f * c + .330f * s, .114f - .114f * c - .497f * s,
                  .299f - .299f * c - .328f * s, .587f + .413f * c + .035f * s, .114f - .114f * c + .292f * s,
                  .299f - .300f * c + 1.25f * s, .587f - .588f * c - 1.05f * s, .114f + .886f * c - .203f * s};
    bool rot = std::fabs(std::sin(hue / 2)) > 0.002f;
    parallelFor(in.h, [&](int y0, int y1) {
        for (size_t i = (size_t)y0 * in.w; i < (size_t)y1 * in.w; i++) {
            Px p = in.p[i];
            float r = lut[p.r], g = lut[p.g], b = lut[p.b];
            float l = .299f * r + .587f * g + .114f * b;
            r = l + (r - l) * sat; g = l + (g - l) * sat; b = l + (b - l) * sat;
            if (rot) {
                float R = m[0] * r + m[1] * g + m[2] * b, G = m[3] * r + m[4] * g + m[5] * b, B = m[6] * r + m[7] * g + m[8] * b;
                r = R; g = G; b = B;
            }
            out.p[i] = Px{u8(r), u8(g), u8(b), p.a};
        }
    });
}

static uint8_t blendCh(int mode, int a, int b) {
    switch (mode) {
        case 1: return (uint8_t)std::max(a, b);
        case 2: return (uint8_t)std::min(a, b);
        case 3: return (uint8_t)(255 - (255 - a) * (255 - b) / 255);
        case 4: return (uint8_t)(a * b / 255);
        case 5: return (uint8_t)std::min(255, a + b);
        case 6: return (uint8_t)std::abs(a - b);
        default: return (uint8_t)b;
    }
}

static void fxPaint(const Effect& e, const Image& in, Image& out) {
    if (!e.paint || e.paint->w != in.w || e.paint->h != in.h) return;
    const PaintLayer& l = *e.paint;
    const int S = PaintLayer::S;
    parallelFor(in.h, [&](int y0, int y1) {
        for (int y = y0; y < y1; y++) for (int tx = 0; tx < l.tw; tx++) {
            const PaintLayer::Tile* t = l.tiles[(size_t)(y / S) * l.tw + tx].get();
            if (!t) continue;
            const Px* q = &(*t)[(size_t)(y % S) * S];
            Px* o = out.row(y) + tx * S;
            for (int x = 0, n = std::min(S, in.w - tx * S); x < n; x++) {
                if (!q[x].a) continue;
                Px b = q[x], a = o[x];
                if (e.blend) { b.r = blendCh(e.blend, a.r, b.r); b.g = blendCh(e.blend, a.g, b.g); b.b = blendCh(e.blend, a.b, b.b); }
                o[x] = mixPx(a, b, q[x].a / 255.0f);
                o[x].a = std::max(a.a, q[x].a);
            }
        }
    });
}

void applyEffect(const Effect& e, const Image& in, Image& out) {
    out = in;
    std::vector<uint8_t> sel;
    if (e.type == FX_SORT || e.type == FX_BARS) selection(e, in, sel);
    switch (e.type) {
        case FX_SORT: fxSort(e, in, out, sel); break;
        case FX_STREAK: fxStreak(e, in, out); break;
        case FX_SPLIT: fxSplit(e, in, out); break;
        case FX_TONE: fxTone(e, in, out); break;
        case FX_SLICE: fxSlice(e, in, out); break;
        case FX_BARS: fxBars(e, in, out, sel); break;
        case FX_BLOCKS: fxBlocks(e, in, out); break;
        case FX_WAVE: fxWave(e, in, out); break;
        case FX_SWIRL: fxSwirl(e, in, out); break;
        case FX_WARP: fxWarp(e, in, out); break;
        case FX_CRT: fxCrt(e, in, out); break;
        case FX_STATIC: fxStatic(e, in, out); break;
        case FX_HALFTONE: fxHalftone(e, in, out); break;
        case FX_CRUSH: fxCrush(e, in, out); break;
        case FX_ADJUST: fxAdjust(e, in, out); break;
        case FX_PAINT: fxPaint(e, in, out); break;
        default: applyShape(e, in, out);
    }

    // Combine with what was there: blend mode, opacity, mask, threshold.
    const Mask* m = e.mask && e.mask->size() == in.p.size() ? e.mask.get() : nullptr;
    bool gated = !effectDef(e.type).ownThreshold && (e.lo > 0.001f || e.hi < 0.999f || e.invert);
    int blend = e.type == FX_PAINT ? 0 : e.blend;      // paint blends itself, only where there is paint
    if (!m && !gated && e.opacity >= 0.999f && blend == 0) return;
    float lut[256];
    gateTable(e, lut);
    // Things that move pixels must carry selected pixels onto unselected ground, so either side counts.
    bool moves = e.type == FX_SPLIT || e.type == FX_SLICE || e.type == FX_BLOCKS || e.type == FX_WAVE || e.type == FX_SWIRL || e.type == FX_WARP
        || (e.type >= FX_MIRROR && e.type <= FX_SMEAR);
    parallelFor(in.h, [&](int y0, int y1) {
        for (size_t i = (size_t)y0 * in.w; i < (size_t)y1 * in.w; i++) {
            Px a = in.p[i], b = out.p[i];
            float t = e.opacity;
            if (m) t *= (*m)[i] / 255.0f;
            if (gated) { float g = lut[luma(a)]; if (moves) g = std::max(g, lut[luma(b)]); t *= g; }
            if (blend) { b.r = blendCh(blend, a.r, b.r); b.g = blendCh(blend, a.g, b.g); b.b = blendCh(blend, a.b, b.b); }
            Px o = mixPx(a, b, t);
            o.a = u8(mixf(a.a, b.a, t));
            out.p[i] = o;
        }
    });
}

// ---------------------------------------------------------------- text form and presets

// Pixel sort works on mid tones by default. A picture made of pure black and white has none,
// so there it takes every tone, in shorter runs that keep the subject recognizable.
bool fitSort(Effect& e, const Image& im) {
    if (e.type != FX_SORT) return false;
    size_t step = std::max<size_t>(1, im.p.size() / 200000), n = 0, in = 0;
    for (size_t i = 0; i < im.p.size(); i += step) {
        float l = luma(im.p[i]) / 255.0f;
        n++; in += (l >= e.lo && l <= e.hi) != e.invert;
    }
    if (in * 20 >= n) return false;
    e.lo = 0; e.hi = 1; e.invert = false;
    e.touch();
    return true;
}

void centerOnSubject(std::vector<Effect>& fx, const Image& im) {
    double sx = 0, sy = 0, sw = 0;
    size_t step = std::max<size_t>(1, im.p.size() / 200000);
    for (size_t i = 0; i < im.p.size(); i += step) {
        double l = std::max(0, luma(im.p[i]) - 20);
        sx += l * (double)(i % im.w); sy += l * (double)(i / im.w); sw += l;
    }
    if (sw <= 0) return;
    float cx = std::clamp((float)(sx / sw / im.w), 0.15f, 0.85f), cy = std::clamp((float)(sy / sw / im.h), 0.15f, 0.85f);
    // A mirror line runs through the middle of the subject. A kaleidoscope needs something to look at,
    // so it goes to the brightest patch: the middle can be a gap between face and arm.
    const int N = 40, R = 3;
    std::vector<double> cell(N * N, 0), cnt(N * N, 0);
    for (size_t i = 0; i < im.p.size(); i += step) {
        int c = (int)((i / im.w) * N / im.h) * N + (int)((i % im.w) * N / im.w);
        cell[c] += luma(im.p[i]); cnt[c]++;
    }
    float px = cx, py = cy; double best = -1;
    for (int y = R; y < N - R; y++) for (int x = R; x < N - R; x++) {
        double t = 0;
        for (int j = -R; j <= R; j++) for (int i = -R; i <= R; i++) { int c = (y + j) * N + x + i; if (cnt[c] > 0) t += cell[c] / cnt[c]; }
        if (t > best) { best = t; px = (x + 0.5f) / N; py = (y + 0.5f) / N; }
    }
    for (auto& e : fx) {
        if (e.type == FX_MIRROR) { e.set("cx", cx); e.set("cy", cy); }
        if (e.type == FX_KALEIDO) { e.set("cx", px); e.set("cy", py); }
    }
}

std::string stackToText(const std::vector<Effect>& fx, int L) {
    std::string s = "# GlitchBench preset. Lengths are per 1000 px of the image's longer side.\n";
    char b[64];
    auto put = [&](const char* k, float x) { snprintf(b, sizeof b, " %s=%.6g", k, x); s += b; };
    for (auto& e : fx) {
        const EffectDef& d = effectDef(e.type);
        s += d.key;
        put("on", e.on); put("opacity", e.opacity); put("lo", e.lo); put("hi", e.hi);
        put("soft", e.soft); put("invert", e.invert); put("blend", (float)e.blend);
        for (size_t i = 0; i < d.params.size(); i++) {
            if (d.params[i].kind == PK::Color) { snprintf(b, sizeof b, " %s=%d", d.params[i].key, (int)e.v[i]); s += b; }
            else put(d.params[i].key, d.params[i].kind == PK::Px ? e.v[i] / pxScale(L) : e.v[i]);
        }
        s += "\n";
    }
    return s;
}

std::vector<Effect> stackFromText(const std::string& text, int L) {
    std::vector<Effect> out;
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        std::istringstream w(line);
        std::string tok;
        if (!(w >> tok) || tok[0] == '#') continue;
        int type = -1;
        for (int i = 0; i < FX_COUNT; i++) if (tok == effectDef(i).key) type = i;
        if (type < 0) continue;
        Effect e = makeEffect(type, L);
        while (w >> tok) {
            size_t eq = tok.find('=');
            if (eq == std::string::npos) continue;
            std::string k = tok.substr(0, eq);
            float x = (float)atof(tok.c_str() + eq + 1);
            if (!std::isfinite(x)) continue;
            if (k == "on") e.on = x > 0.5f;
            else if (k == "opacity") e.opacity = clamp01(x);
            else if (k == "lo") e.lo = clamp01(x);
            else if (k == "hi") e.hi = clamp01(x);
            else if (k == "soft") e.soft = clamp01(x);
            else if (k == "invert") e.invert = x > 0.5f;
            else if (k == "blend") e.blend = std::clamp((int)x, 0, 6);
            else {
                int i = e.index(k.c_str());
                if (i < 0) continue;
                const ParamDef& d = effectDef(type).params[i];
                if (d.kind == PK::Color) e.v[i] = std::clamp(x, 0.f, 16777215.f);
                else if (d.kind == PK::Choice) e.v[i] = std::clamp(std::floor(x), 0.f, d.hi - 1);
                else { x = std::clamp(x, d.lo, d.hi); e.v[i] = d.kind == PK::Px ? pxValue(d, x, L) : x; }
            }
        }
        e.touch();
        out.push_back(e);
    }
    return out;
}

// Built from the kinds of picture this tool was designed around.
const std::vector<Preset> kPresets = {
    // The first eight follow measurements of the example pictures: offsets, line spacing, strip and row sizes, tints.
    // Order matters in these two: the grain belongs to the picture, and the strips and bars lie on top of it, solid.
    {"Color bars portrait",
     "adjust auto=1 contrast=0.15 sat=0\n"
     "split bands=1 x1=22 x2=0 x3=-7\n"
     "halftone style=4 plates=1 cell=2 hard=1 amount=0.23\n"
     "slice count=20 height=62 shift=170 fringe=110 hold=0.85 melt=30 edge=2 seed=45\n"
     "bars count=9 length=130 height=26 cell=34 wild=0.45 blur=0.5 tail=0.6 lo=0.15 hi=0.6 seed=9\n"},
    {"Scratched signal",
     "adjust auto=1 contrast=0.1 sat=0\n"
     "split bands=1 x1=11 x2=0 x3=-9\n"
     "static grain=0 scratches=90 length=520 seed=3\n"
     "halftone style=4 plates=1 cell=2 hard=1 amount=0.05\n"
     "slice count=16 height=56 shift=220 fringe=230 hold=0.8 melt=30 edge=2 seed=33\n"
     "bars count=5 length=460 height=46 cell=120 wild=0.5 blur=0.7 tail=0.7 seed=12 lo=0.2\n"},
    {"Lost signal",
     "adjust auto=1 contrast=0.05\n"
     "smear length=110 uneven=1 rows=26 drift=34 tint=0.35 seed=8 opacity=0.5\n"
     "split bands=1 x1=10 x3=-4\n"
     "bars count=34 length=120 height=20 cell=36 wild=0.35 blur=0.1 black=0.4 lo=0.15 seed=5\n"
     "static grain=0.03 scratches=4 bands=1 height=90 seed=36\n"},
    {"Red cyan scanlines",
     "adjust auto=1 contrast=0.3 sat=0\n"
     "split bands=1 x1=43 x2=22 x3=0 repeat=22\n"
     "slice count=34 height=60 shift=130 fringe=0 edge=2 seed=11\n"
     "crt period=9.2 thin=0.17 lines=0.5 gain=1.05\n"},
    {"Neon macroblocks",
     "adjust auto=1 contrast=0.15\n"
     "split bands=1 x1=-24 x2=0 x3=24 ragged=10 rows=30 color=0.4\n"
     "blocks w=56 h=26 chance=0.13 clump=0.5 shift=60 tint=0.8 lo=0.05 seed=6\n"
     "streak length=90 density=0.18 thick=12 fade=0.1 lo=0.4 both=1\n"
     "crt period=4 thin=0.5 lines=0.22 gain=1.05\n"},
    {"Dying monitor",
     "adjust auto=1 contrast=0\n"
     "wave shape=0 amp=7 period=150\n"
     "smear length=110 uneven=0.9 rows=24 drift=36 tint=0.75 seed=14 opacity=0.85\n"
     "crt palette=2 pitch=6 dots=0.75 lift=0.25 lines=0 gain=1.35\n"},
    {"Duo double exposure",
     "adjust auto=1 contrast=0.35 bright=0.03\n"
     "split bands=0 palette=0 pair=3 x1=-16 y1=82 x3=16 y3=-82 edge=3\n"},
    {"Cool to warm streaks",
     "adjust auto=1 contrast=0.2 sat=0.6\n"
     "tone bands=1 palette=2 c1=1859071 c2=16726178 c3=16719360 by=1 s1=0.42 s2=0.68 blur=0.2 ragged=120 shade=1 white=0.45\n"
     "streak length=640 density=0.55 thick=5 fade=0.2 lo=0.3 seed=5\n"
     "streak angle=180 length=230 density=0.45 thick=5 fade=0.4 lo=0.3 seed=6\n"
     "crt period=5 thin=0.35 lines=0.22 gain=1.1\n"},
    {"Classic pixel sort", "sort angle=90 lo=0.25 hi=0.8 jitter=0.4\n"},
    {"Butterfly", "adjust auto=1 contrast=0\nmirror style=0\nsplit bands=1 x1=-12 x3=12\n"},
    {"Neon kaleidoscope", "adjust auto=1 contrast=0.2 sat=1.6\nkaleido segments=5 cx=0.4 cy=0.45 zoom=1.2\nsplit bands=1 palette=1 x1=-10 x3=10\ncrt period=6 lines=0.3 gain=1.15\n"},
    {"Shattered screen", "adjust auto=1 contrast=0.05\nglass size=130 shift=45 turn=20 flip=0.25 cracks=3 light=0.3 seed=4\nsplit bands=0 x1=-9 x3=9\nstatic grain=0.06 scratches=12\n"},
    {"Meltdown", "adjust auto=1 contrast=0.2 sat=1.3\nmelt start=0.35 length=420 width=16 uneven=0.9\nsplit bands=1 x1=-8 x3=8 y1=10 y3=-10\n"},
    {"Screen in a screen", "adjust auto=1 contrast=0\necho copies=14 zoom=0.8 turn=7 mode=1\nsplit bands=1 x1=-8 x3=8\ncrt period=5 lines=0.3 gain=1.15\n"},
    {"CMY print error",
     "adjust auto=1 contrast=0\n"
     "split bands=1 palette=1 x1=-16 y1=-6 x2=0 y2=10 x3=16 y3=-4\n"
     "halftone style=0 plates=2 cell=9 hard=0.6\n"},
};
