// Hand-painted color layer and the brushes that draw on it.
#pragma once
#include "image.hpp"
#include <array>
#include <cstdint>
#include <memory>
#include <set>
#include <vector>

enum BrushKind { B_PENCIL, B_ROUND, B_MARKER, B_SPRAY, B_PIXEL, B_BARS, B_DITHER, B_ERASER };
enum BrushColors { BC_ONE, BC_BLEND, BC_RGB, BC_CMY, BC_RAINBOW };

// Stored in tiles that copies share until one of them changes, so an undo
// step costs only the tiles its stroke touched.
struct PaintLayer {
    static const int S = 128;
    typedef std::array<Px, S * S> Tile;
    int w, h, tw, th;
    std::vector<std::shared_ptr<Tile>> tiles;       // null = nothing painted there
    PaintLayer(int w_, int h_) : w(w_), h(h_), tw((w_ + S - 1) / S), th((h_ + S - 1) / S), tiles((size_t)tw * th) {}
    bool empty() const { for (auto& t : tiles) if (t) return false; return true; }
};

struct Brush {
    int kind = B_PENCIL, colors = BC_ONE;
    float size = 4;                 // diameter
    float strength = 1, soft = 0.5f, angle = 45;
    int block = 6;                  // cell size of the pixel and dither brushes
    Px c1{255, 46, 147, 255}, c2{53, 242, 255, 255};
    float cycle = 200;              // distance over which colors change
    int unit = 1;                   // texture grain size, larger on large images
};

// One stroke, from button down to button up. Overlaps within a stroke don't build up.
class Stroke {
public:
    void begin(std::shared_ptr<const PaintLayer> base, const Brush& b, uint32_t seed);
    void to(float x, float y);      // continues smoothly to this point
    void line(float x0, float y0, float x1, float y1);
    void hold();                    // brush kept still: the spray can keeps spraying
    void finish();                  // draws the last stretch that smoothing held back
    std::shared_ptr<PaintLayer> result();   // base plus everything drawn so far
private:
    struct P { float x, y; };
    void travel(P a, P b);
    void stamp(P p);
    void dab(int x, int y, float cover, Px c);
    Px colorNow() const;
    std::shared_ptr<const PaintLayer> base;
    std::shared_ptr<PaintLayer> out;
    std::unique_ptr<PaintLayer> ink;
    std::set<size_t> dirty;
    Brush b;
    uint32_t seed = 0, count = 0;
    int points = 0;
    P prev{0, 0}, mid{0, 0};
    float gone = 0, left = 0;
};
