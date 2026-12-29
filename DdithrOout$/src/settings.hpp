// Every control is one line in PARAMS. The enum, the panels, preset files,
// undo and the command line are all generated from that list.
#pragma once
#include "image.hpp"
#include <string>
#include <vector>

enum Engine { E_THRESHOLD, E_RANDOM, E_BAYER2, E_BAYER4, E_BAYER8, E_CLUSTER, E_BLUE,
              E_FLOYD, E_FALSEFLOYD, E_ATKINSON, E_BURKES, E_STUCKI, E_SIERRA, E_SIERRA2, E_SIERRALITE, E_JARVIS,
              E_HALFTONE, E_CONTOUR, E_BEAM, E_ASCII, E_FLOW, E_COUNT };
enum ColorMode { C_CUSTOM, C_GRADIENT, C_RGB, C_PALETTE };
enum class PK { Float, Int, Px, Angle, Choice, Toggle };
enum Section { S_DITHER, S_COLOR, S_IMAGE, S_SCREEN, S_RELIEF, S_COUNT };

struct Settings;
typedef bool (*ShowFn)(const Settings&);

#define ENGINE_NAMES "Threshold (no dither)\0Random noise\0Bayer 2x2\0Bayer 4x4\0Bayer 8x8\0Clustered dot\0Blue noise\0" \
    "Floyd-Steinberg\0False Floyd-Steinberg\0Atkinson\0Burkes\0Stucki\0Sierra\0Sierra two-row\0Sierra Lite\0Jarvis-Judice-Ninke\0" \
    "Halftone dots\0Contour lines\0Beam scan\0ASCII art\0Flow field\0"
extern const char* const kPaletteOptions;

// id, key, label, section, kind, min, max, default, options, shown when, tip
#define PARAMS(X) \
 X(ENGINE,"engine","Engine",S_DITHER,Choice,0,E_COUNT,E_BAYER8,ENGINE_NAMES,showAlways,nullptr) \
 X(PIXEL,"pixel","Pixel size",S_DITHER,Px,1,40,2,nullptr,showAlways,"Size of one dithered pixel. The other lengths here are counted in these pixels.") \
 X(STRENGTH,"strength","Pattern strength",S_DITHER,Float,0,2,1,nullptr,showPattern,"0 gives flat posterized tones") \
 X(CUTOFF,"cutoff","Cutoff",S_DITHER,Float,-0.5f,0.5f,0,nullptr,showAlways,"Shifts the point where tones switch, towards light or dark") \
 X(SERPENTINE,"serpentine","Serpentine scan",S_DITHER,Toggle,0,1,1,nullptr,showDiffusion,"Alternates direction each row, which avoids diagonal worms") \
 X(SEED,"seed","Seed",S_DITHER,Int,0,999,1,nullptr,showRandom,nullptr) \
 X(CELL,"cell","Dot grid size",S_DITHER,Int,3,60,6,nullptr,showHalftone,nullptr) \
 X(DOTSCALE,"dotscale","Dot scale",S_DITHER,Float,0.2f,2,1,nullptr,showHalftone,nullptr) \
 X(DOTSHAPE,"dotshape","Dot shape",S_DITHER,Choice,0,4,0,"Circle\0Square\0Diamond\0Line\0",showHalftone,nullptr) \
 X(DOTANGLE,"dotangle","Grid angle",S_DITHER,Angle,0,90,45,nullptr,showHalftone,nullptr) \
 X(CHARSIZE,"charsize","Character size",S_DITHER,Int,5,60,9,nullptr,showAscii,nullptr) \
 X(DENSITY,"density","Number of lines",S_DITHER,Int,2,80,16,nullptr,showContour,"Contour levels between black and white") \
 X(PHASEW,"linewidth","Line thickness",S_DITHER,Float,0.05f,0.95f,0.35f,nullptr,showContour,"Share of each step that is line") \
 X(DIR,"direction","Direction",S_DITHER,Choice,0,3,0,"Across\0Down\0Both\0",showBeam,nullptr) \
 X(SPACING,"spacing","Line spacing",S_DITHER,Int,2,60,5,nullptr,showLines,nullptr) \
 X(THICK,"thickness","Line thickness",S_DITHER,Float,0.5f,30,2,nullptr,showLines,nullptr) \
 X(TONEWIDTH,"tonewidth","Thin by tone",S_DITHER,Float,0,1,0.5f,nullptr,showLines,"How much lines thin out in the darker tones") \
 X(BEND,"bend","Bend amount",S_DITHER,Float,-80,80,10,nullptr,showBeam,"How far tones push the lines. Negative bends the other way.") \
 X(FLUX,"flux","Wobble",S_DITHER,Float,0,1,0,nullptr,showBeam,nullptr) \
 X(RANGE,"range","Spread by tone",S_DITHER,Float,0,1,0.6f,nullptr,showFlow,"0 spaces lines evenly, 1 spreads them up to 7 times apart in the dark") \
 X(COMBDIR,"combdir","Comb direction",S_DITHER,Angle,0,180,90,nullptr,showFlow,nullptr) \
 X(COMB,"comb","Comb strength",S_DITHER,Float,0,1,0.05f,nullptr,showFlow,"0 follows the picture, 1 ignores it and runs straight") \
 X(SMOOTH,"smooth","Smoothing",S_DITHER,Float,0,30,3,nullptr,showSmooth,"Softens the picture before the lines follow it") \
 X(DOTTED,"dotted","Break into dots",S_DITHER,Toggle,0,1,0,nullptr,showDotted,nullptr) \
 X(DOTSIZE,"dotsize","Dot size",S_DITHER,Int,2,20,3,nullptr,showDotSize,nullptr) \
 X(INVMARKS,"invertmarks","Dark on light",S_DITHER,Toggle,0,1,0,nullptr,showMarks,"Draws the dark tones as marks on the lightest color") \
 X(CMODE,"colormode","Mode",S_COLOR,Choice,0,4,C_CUSTOM,"Custom colors\0Gradient\0Reduced RGB\0Palette\0",showAlways,nullptr) \
 X(PALETTE,"palette","Palette",S_COLOR,Choice,0,99,0,kPaletteOptions,showPalette,nullptr) \
 X(LEVELS,"levels","Steps",S_COLOR,Int,2,16,4,nullptr,showGradient,"How many flat colors the gradient is cut into") \
 X(RGBLEVELS,"rgblevels","Levels per channel",S_COLOR,Int,2,8,2,nullptr,showRgb,nullptr) \
 X(MATCH,"match","Choose color by",S_COLOR,Choice,0,2,0,"Brightness\0Closest\0",showMatch,"Brightness runs through the colors dark to light. Closest looks for the most similar color.") \
 X(FLIP,"flip","Reverse colors",S_COLOR,Toggle,0,1,0,nullptr,showRamp,nullptr) \
 X(WORK,"worksize","Work at",S_IMAGE,Choice,0,6,0,"Original size\000512 px\0001024 px\0002048 px\0003000 px\0004096 px\0",showAlways,"Resizes the longer side before dithering") \
 X(AUTO,"auto","Auto contrast",S_IMAGE,Toggle,0,1,0,nullptr,showAlways,nullptr) \
 X(BRIGHT,"brightness","Brightness",S_IMAGE,Float,-1,1,0,nullptr,showAlways,nullptr) \
 X(CONTRAST,"contrast","Contrast",S_IMAGE,Float,-1,1,0,nullptr,showAlways,nullptr) \
 X(GAMMA,"gamma","Gamma",S_IMAGE,Float,0.2f,3,1,nullptr,showAlways,"Lightens or darkens the midtones only") \
 X(SATURATION,"saturation","Saturation",S_IMAGE,Float,0,3,1,nullptr,showAlways,nullptr) \
 X(BLUR,"blur","Pre-blur",S_IMAGE,Px,0,40,0,nullptr,showAlways,nullptr) \
 X(SHARP,"sharpen","Sharpen",S_IMAGE,Float,0,3,0,nullptr,showAlways,"Dithering softens detail; a little of this brings it back") \
 X(NEGATIVE,"negative","Invert tones",S_IMAGE,Toggle,0,1,0,nullptr,showAlways,nullptr) \
 X(CUT,"cutout","Cut out background",S_IMAGE,Toggle,0,1,0,nullptr,showAlways,"Removes what joins up with the edges of the frame. Works best on plain backdrops.") \
 X(CUTTOL,"cuttolerance","Tolerance",S_IMAGE,Float,0.02f,1,0.3f,nullptr,showCut,nullptr) \
 X(CUTCLEAR,"cutclear","Make it transparent",S_IMAGE,Toggle,0,1,0,nullptr,showCut,nullptr) \
 X(SCAN,"scan","Scan lines",S_SCREEN,Toggle,0,1,0,nullptr,showAlways,nullptr) \
 X(SCANGAP,"scangap","Line spacing",S_SCREEN,Px,2,30,4,nullptr,showScan,nullptr) \
 X(SCANAMT,"scanamount","Intensity",S_SCREEN,Float,0,1,0.5f,nullptr,showScan,nullptr) \
 X(CURVE,"curve","Curved glass",S_SCREEN,Toggle,0,1,0,nullptr,showAlways,nullptr) \
 X(BULGE,"bulge","Bulge",S_SCREEN,Float,0,1,0.25f,nullptr,showCurve,nullptr) \
 X(VIGNETTE,"vignette","Dark corners",S_SCREEN,Float,0,1,0.4f,nullptr,showCurve,nullptr) \
 X(FRINGE,"fringe","Color fringe",S_SCREEN,Toggle,0,1,0,nullptr,showAlways,nullptr) \
 X(FRINGEAMT,"fringeamount","Shift at the edges",S_SCREEN,Px,0,60,5,nullptr,showFringe,nullptr) \
 X(MOD,"wave","Signal wave",S_SCREEN,Toggle,0,1,0,nullptr,showAlways,nullptr) \
 X(MODDIR,"wavedir","Direction",S_SCREEN,Angle,0,360,0,nullptr,showMod,nullptr) \
 X(MODFREQ,"wavecount","Waves across",S_SCREEN,Float,0.5f,80,10,nullptr,showMod,nullptr) \
 X(MODAMP,"waveamount","Strength",S_SCREEN,Px,0,100,6,nullptr,showMod,nullptr) \
 X(MODFLUX,"waveflux","Unevenness",S_SCREEN,Float,0,1,0.3f,nullptr,showMod,nullptr) \
 X(MODPHASE,"wavephase","Color phase",S_SCREEN,Float,0,1,0.3f,nullptr,showMod,"Lets red, green and blue ride the wave separately") \
 X(GLOW,"glow","Glow",S_SCREEN,Toggle,0,1,0,nullptr,showAlways,nullptr) \
 X(GLOWMIN,"glowmin","From brightness",S_SCREEN,Float,0,1,0.5f,nullptr,showGlow,nullptr) \
 X(GLOWRAD,"glowradius","Radius",S_SCREEN,Px,1,80,8,nullptr,showGlow,nullptr) \
 X(GLOWAMT,"glowamount","Intensity",S_SCREEN,Float,0,3,0.8f,nullptr,showGlow,nullptr) \
 X(NOISE,"static","Static",S_SCREEN,Toggle,0,1,0,nullptr,showAlways,nullptr) \
 X(NOISEAMT,"staticamount","Intensity",S_SCREEN,Float,0,1,0.15f,nullptr,showNoise,nullptr) \
 X(NOISECOL,"staticcolor","Colored grain",S_SCREEN,Toggle,0,1,0,nullptr,showNoise,nullptr) \
 X(ROLL,"roll","Rolling bar",S_SCREEN,Toggle,0,1,0,nullptr,showNoise,nullptr) \
 X(ROLLPOS,"rollpos","Bar position",S_SCREEN,Float,0,1,0.35f,nullptr,showRoll,nullptr) \
 X(DETAIL,"detail","Detail",S_RELIEF,Int,16,900,240,nullptr,showAlways,"Cells along the longer side. More cells, larger files.") \
 X(CELLMM,"cellmm","Cell size (mm)",S_RELIEF,Float,0.1f,5,0.5f,nullptr,showAlways,"Sets how large the print is") \
 X(BASEMM,"basemm","Base (mm)",S_RELIEF,Float,0.2f,10,2,nullptr,showAlways,nullptr) \
 X(STEPMM,"stepmm","Step per tone (mm)",S_RELIEF,Float,0,5,1,nullptr,showAlways,"0 prints flat") \
 X(RELINV,"reliefinvert","Dark is high",S_RELIEF,Toggle,0,1,0,nullptr,showAlways,nullptr) \
 X(BYLAYER,"bylayer","Color by layer",S_RELIEF,Toggle,0,1,1,nullptr,showAlways,"Each height is one filament, so colors only change between layers. Off, every column keeps its own color all the way down.") \
 X(BED,"bed","Printer bed",S_RELIEF,Choice,0,5,0,"Not set\000180 x 180 mm\000220 x 220 mm\000250 x 210 mm\000256 x 256 mm\0",showAlways,nullptr)

enum Param {
#define X(id, ...) P_##id,
    PARAMS(X)
#undef X
    P_COUNT
};

struct ParamDef {
    const char* key; const char* label; Section section; PK kind;
    float lo, hi, def;              // Px values are for an image 1000 px long and scale with it
    const char* options; ShowFn show; const char* tip;
};
extern const ParamDef kParams[P_COUNT];

struct Settings {
    std::vector<float> v;
    std::string chars = "@%#*+=-:. ";       // densest first
    std::vector<uint32_t> colors{0x101018, 0xFF6E4A};
    std::vector<uint32_t> skip;             // colors left out (transparent)
    Settings();
    float operator[](Param p) const { return v[p]; }
    float& operator[](Param p) { return v[p]; }
    bool on(Param p) const { return v[p] > 0.5f; }
    int i(Param p) const { return (int)v[p]; }
    bool operator==(const Settings& o) const { return v == o.v && chars == o.chars && colors == o.colors && skip == o.skip; }
    bool operator!=(const Settings& o) const { return !(*this == o); }
};

struct Palette { const char* name; std::vector<uint32_t> colors; };
extern const std::vector<Palette> kPalettes;

float paramMax(int p, int longSide);
Settings defaultsFor(int longSide);
void rescale(Settings& s, int fromLongSide, int toLongSide);
std::string settingsToText(const Settings& s, int longSide);
bool applyText(Settings& s, const std::string& text, int longSide);     // false if nothing was recognized

struct Preset { const char* name; const char* text; };
extern const std::vector<Preset> kPresets;
