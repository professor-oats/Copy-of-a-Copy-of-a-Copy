// Effect definitions. Every effect is described by a table of parameters, so
// the UI, preset files and undo all work from the same data.
#pragma once
#include "paint.hpp"
#include <memory>
#include <string>
#include <vector>

enum class PK { Float, Int, Px, Angle, Choice, Toggle, Color, Seed };

struct ParamDef {
    const char* key;
    const char* label;
    PK kind;
    float lo, hi, def;                  // Px values are for an image 1000 px long; they scale with the image
    const char* options = nullptr;      // Choice: "A\0B\0"
    const char* showKey = nullptr;      // only show when this param...
    int showMask = 0;                   // ...has a value whose bit is set here
    const char* tip = nullptr;
};

enum FxType { FX_SORT, FX_STREAK, FX_SPLIT, FX_TONE, FX_SLICE, FX_BARS, FX_BLOCKS, FX_WAVE,
              FX_SWIRL, FX_WARP, FX_CRT, FX_STATIC, FX_HALFTONE, FX_CRUSH, FX_ADJUST,
              FX_MIRROR, FX_KALEIDO, FX_POLAR, FX_TILES, FX_ECHO, FX_GLASS, FX_MELT, FX_DISPLACE, FX_STRETCH, FX_SMEAR,
              FX_PAINT, FX_COUNT };

struct EffectDef {
    const char* key;
    const char* name;
    const char* group;
    const char* about;
    const char* dragHelp;               // what the Drag tool does for this effect
    bool ownThreshold;                  // uses the threshold itself (to find spans / origins)
    std::vector<ParamDef> params;
};
const EffectDef& effectDef(int type);

enum WarpMode { WARP_PUSH, WARP_SLABS, WARP_TWIRL, WARP_BLOAT, WARP_PINCH, WARP_RESTORE };

// Displacement painted by hand: out(p) = in(p + d(p)). Stored on a coarser grid for big images.
struct WarpField {
    int gw = 0, gh = 0, step = 1;
    std::vector<float> d;
    WarpField(int w, int h);
    void sample(float x, float y, float& dx, float& dy) const;      // image pixels
    void stamp(int mode, float cx, float cy, float mx, float my, float radius, float strength, float slab, int seed);
};

typedef std::vector<uint8_t> Mask;

struct Effect {
    int type = 0;
    bool on = true;
    float opacity = 1, lo = 0, hi = 1, soft = 0.05f;
    bool invert = false;
    int blend = 0;
    std::vector<float> v;
    std::shared_ptr<Mask> mask;         // null = everywhere
    std::shared_ptr<WarpField> warp;
    std::shared_ptr<const PaintLayer> paint;
    uint64_t rev = 0;                   // changes whenever anything above does
    void touch();
    float get(const char* key) const;
    void set(const char* key, float value);
    int index(const char* key) const;
};

Brush brushOf(const Effect& e, int imageLongSide);      // the Brush effect's current settings

extern const char* const kBlendNames;   // "Normal\0Lighten\0..."

Effect makeEffect(int type, int imageLongSide);
float paramMax(const ParamDef& d, int imageLongSide);
void applyShape(const Effect& fx, const Image& in, Image& out);     // shapes.cpp
void applyEffect(const Effect& fx, const Image& in, Image& out);
void centerOnSubject(std::vector<Effect>& fx, const Image& in);     // moves mirror centers onto the bright part of the picture
bool fitSort(Effect& fx, const Image& in);       // true if the threshold had to be widened
// 0..255 per pixel: how strongly the threshold and mask select it.
void selection(const Effect& fx, const Image& in, std::vector<uint8_t>& out);

// Text form, one effect per line: "sort angle=90 lo=0.3". Painted masks and warps are not included.
std::string stackToText(const std::vector<Effect>& fx, int imageLongSide);
std::vector<Effect> stackFromText(const std::string& text, int imageLongSide);

struct Preset { const char* name; const char* text; };
extern const std::vector<Preset> kPresets;

uint32_t hash32(uint32_t a, uint32_t b = 0, uint32_t c = 0);
