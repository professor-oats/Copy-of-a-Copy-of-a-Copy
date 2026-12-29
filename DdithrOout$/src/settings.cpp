#include "settings.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

const std::vector<Palette> kPalettes = {
    {"Handheld green", {0x0F380F, 0x306230, 0x8BAC0F, 0x9BBC0F}},
    {"CGA cyan", {0x000000, 0xFF55FF, 0x55FFFF, 0xFFFFFF}},
    {"CGA red", {0x000000, 0xFF5555, 0x55FF55, 0xFFFF55}},
    {"Home computer 16", {0x000000, 0xFFFFFF, 0x813338, 0x75CEC8, 0x8E3C97, 0x56AC4D, 0x2E2C9B, 0xEDF171, 0x8E5029, 0x553800, 0xC46C71, 0x4A4A4A, 0x7B7B7B, 0xA9FF9F, 0x706DEB, 0xB2B2B2}},
    {"Bright 8", {0x000000, 0x0000D7, 0xD70000, 0xD700D7, 0x00D700, 0x00D7D7, 0xD7D700, 0xFFFFFF}},
    {"Newsprint", {0x1C1B1A, 0x6F6B63, 0xB8B2A4, 0xEFE8D8}},
    {"Sepia", {0x2B1A0E, 0x7A4E2B, 0xC99A62, 0xF6E6C8}},
    {"Heat camera", {0x05020F, 0x3B0A57, 0xA3195B, 0xF0552B, 0xFDB827, 0xFFFBE0}},
    {"Amber terminal", {0x140A00, 0x6B3B00, 0xD98200, 0xFFC04D}},
    {"Green terminal", {0x00120A, 0x005A2B, 0x12B85A, 0xA8FFC4}},
    {"Neon night", {0x0B0620, 0x5B1FA8, 0xFF2E93, 0x35F2FF}},
    {"Riso", {0x23366F, 0xF15060, 0xFFB511, 0xF7F3E8}},
    {"Blueprint", {0x0B2A5B, 0x2F62B5, 0x9CC2F0, 0xF4F9FF}},
    {"Rainbow", {0x2B0B5E, 0x2A4BD7, 0x12A8B8, 0x35C04A, 0xF2D024, 0xF58220, 0xE8283B, 0xFFE9F0}},
    {"Black and white", {0x000000, 0xFFFFFF}},
};
static std::string paletteOptions() {
    std::string s;
    for (auto& p : kPalettes) { s += p.name; s += '\0'; }
    s += '\0';
    return s;
}
static const std::string g_paletteOptions = paletteOptions();
const char* const kPaletteOptions = g_paletteOptions.c_str();

static int eng(const Settings& s) { return s.i(P_ENGINE); }
static bool showAlways(const Settings&) { return true; }
static bool showPattern(const Settings& s) { return eng(s) > E_THRESHOLD && eng(s) < E_HALFTONE; }
static bool showDiffusion(const Settings& s) { return eng(s) >= E_FLOYD && eng(s) <= E_JARVIS; }
static bool showRandom(const Settings& s) { return eng(s) == E_RANDOM || eng(s) == E_BEAM || eng(s) == E_FLOW; }
static bool showHalftone(const Settings& s) { return eng(s) == E_HALFTONE; }
static bool showAscii(const Settings& s) { return eng(s) == E_ASCII; }
static bool showContour(const Settings& s) { return eng(s) == E_CONTOUR; }
static bool showBeam(const Settings& s) { return eng(s) == E_BEAM; }
static bool showFlow(const Settings& s) { return eng(s) == E_FLOW; }
static bool showLines(const Settings& s) { return showBeam(s) || showFlow(s); }
static bool showSmooth(const Settings& s) { return showLines(s) || showContour(s); }
static bool showDotted(const Settings& s) { return showSmooth(s); }
static bool showDotSize(const Settings& s) { return showDotted(s) && s.on(P_DOTTED); }
static bool showMarks(const Settings& s) { return eng(s) >= E_HALFTONE; }
static bool showPalette(const Settings& s) { return s.i(P_CMODE) == C_PALETTE; }
static bool showGradient(const Settings& s) { return s.i(P_CMODE) == C_GRADIENT; }
static bool showRgb(const Settings& s) { return s.i(P_CMODE) == C_RGB; }
static bool showMatch(const Settings& s) { return !showRgb(s); }
static bool showRamp(const Settings& s) { return !showRgb(s) && s.i(P_MATCH) == 0; }
static bool showCut(const Settings& s) { return s.on(P_CUT); }
static bool showScan(const Settings& s) { return s.on(P_SCAN); }
static bool showCurve(const Settings& s) { return s.on(P_CURVE); }
static bool showFringe(const Settings& s) { return s.on(P_FRINGE); }
static bool showMod(const Settings& s) { return s.on(P_MOD); }
static bool showGlow(const Settings& s) { return s.on(P_GLOW); }
static bool showNoise(const Settings& s) { return s.on(P_NOISE); }
static bool showRoll(const Settings& s) { return showNoise(s) && s.on(P_ROLL); }

const ParamDef kParams[P_COUNT] = {
#define X(id, key, label, section, kind, lo, hi, def, options, show, tip) {key, label, section, PK::kind, (float)(lo), (float)(hi), (float)(def), options, show, tip},
    PARAMS(X)
#undef X
};

Settings::Settings() { for (auto& d : kParams) v.push_back(d.def); }

static float scaleOf(int L) { return L > 0 ? L / 1000.0f : 1; }
static float topOf(int p) { return p == P_PALETTE ? (float)kPalettes.size() : kParams[p].hi; }
static float scaled(int p, float x, float k) {
    const ParamDef& d = kParams[p];
    return d.kind == PK::Px ? std::max(d.lo, std::round(x * k)) : x;
}
float paramMax(int p, int L) { return kParams[p].kind == PK::Px ? std::max(kParams[p].lo + 4, std::ceil(kParams[p].hi * scaleOf(L))) : topOf(p); }

Settings defaultsFor(int L) {
    Settings s;
    for (int p = 0; p < P_COUNT; p++) s.v[p] = scaled(p, s.v[p], scaleOf(L));
    return s;
}
void rescale(Settings& s, int from, int to) {
    for (int p = 0; p < P_COUNT; p++) s.v[p] = scaled(p, s.v[p], scaleOf(to) / scaleOf(from));
}

std::string settingsToText(const Settings& s, int L) {
    std::string t = "# DitherBench preset. Sizes in px are per 1000 px of the image's longer side.\n";
    char b[96];
    for (int p = 0; p < P_COUNT; p++) {
        snprintf(b, sizeof b, "%s=%.6g\n", kParams[p].key, kParams[p].kind == PK::Px ? s.v[p] / scaleOf(L) : s.v[p]);
        t += b;
    }
    t += "chars=";
    for (unsigned char c : s.chars) { snprintf(b, sizeof b, "%02x", c); t += b; }      // hex keeps spaces and # safe
    auto list = [&](const char* k, const std::vector<uint32_t>& c) {
        t += std::string("\n") + k + "=";
        for (size_t i = 0; i < c.size(); i++) { snprintf(b, sizeof b, "%s%06x", i ? "," : "", c[i]); t += b; }
    };
    list("colors", s.colors);
    list("skip", s.skip);
    return t + "\n";
}

static std::vector<uint32_t> parseColors(const std::string& s) {
    std::vector<uint32_t> out;
    std::istringstream in(s);
    std::string c;
    while (std::getline(in, c, ',')) if (!c.empty()) out.push_back((uint32_t)strtoul(c.c_str(), nullptr, 16) & 0xFFFFFF);
    return out;
}

bool applyText(Settings& s, const std::string& text, int L) {
    std::istringstream lines(text);
    std::string line, tok;
    bool any = false;
    while (std::getline(lines, line)) {
        if (!line.empty() && line[0] == '#') continue;
        std::istringstream words(line);
        while (words >> tok) {
            size_t eq = tok.find('=');
            if (eq == std::string::npos) continue;
            std::string k = tok.substr(0, eq), val = tok.substr(eq + 1);
            if (k == "chars") {
                std::string c;
                for (size_t i = 0; i + 1 < val.size(); i += 2) {
                    int x = (int)strtol(val.substr(i, 2).c_str(), nullptr, 16);
                    if (x >= 32 && x < 127) c += (char)x;
                }
                if (!c.empty()) { s.chars = c; any = true; }
            } else if (k == "colors") {
                auto c = parseColors(val);
                if (c.size() > 8) c.resize(8);
                if (c.size() >= 2) { s.colors = c; any = true; }
            } else if (k == "skip") s.skip = parseColors(val);
            else for (int p = 0; p < P_COUNT; p++) if (k == kParams[p].key) {
                const ParamDef& d = kParams[p];
                float x = (float)atof(val.c_str());
                if (!std::isfinite(x)) break;
                if (d.kind == PK::Choice) x = std::clamp(std::floor(x), 0.f, topOf(p) - 1);
                else x = std::clamp(x, d.lo, d.hi);
                if (d.kind == PK::Int || d.kind == PK::Toggle) x = std::round(x);
                s.v[p] = scaled(p, x, scaleOf(L));
                any = true;
                break;
            }
        }
    }
    return any;
}

const std::vector<Preset> kPresets = {
    {"Ember grid", "engine=4 pixel=3 colormode=0 colors=101018,ff6e4a contrast=0.1"},
    {"Pocket console", "engine=3 pixel=6 colormode=3 palette=0 auto=1"},
    {"Four-color PC", "engine=3 pixel=4 colormode=3 palette=1 contrast=0.15 scan=1 scangap=4 scanamount=0.25"},
    {"Heat camera", "engine=4 pixel=4 colormode=3 palette=7 auto=1"},
    {"Old computer, 16 colors", "engine=7 pixel=5 colormode=3 palette=3 match=1 saturation=1.5"},
    {"Morning paper", "engine=16 pixel=1 cell=9 dotangle=45 invertmarks=1 colormode=0 colors=1c1b1a,efe8d8 contrast=0.15"},
    {"Classic desktop", "engine=9 pixel=2 colormode=0 colors=000000,ffffff contrast=0.15 sharpen=0.8"},
    {"Fine grain", "engine=6 pixel=2 colormode=1 levels=3 colors=1b1026,e8dccb"},
    {"Bent beams", "engine=18 pixel=1 spacing=9 thickness=5 bend=26 tonewidth=0.7 smooth=4 colormode=0 colors=0a0a12,8f7bff,f0e9ff glow=1 glowamount=0.7"},
    {"Cross weave", "engine=18 pixel=1 direction=2 spacing=8 thickness=4 bend=12 tonewidth=0.9 smooth=2 colormode=0 colors=120914,ff3d7f,5ce1e6"},
    {"Contour map", "engine=17 pixel=1 density=11 linewidth=0.3 smooth=9 auto=1 colormode=0 colors=0b2a5b,9cc2f0,f4f9ff"},
    {"Engraving", "engine=20 pixel=1 spacing=4 thickness=2.4 tonewidth=0.8 range=0.35 smooth=4 comb=0.05 combdir=45 invertmarks=1 auto=1 colormode=0 colors=1b1a17,f1e8d2"},
    {"Terminal text", "engine=19 pixel=1 charsize=12 colormode=3 palette=9 auto=1 glow=1 glowamount=0.6 glowmin=0.3"},
    {"Arcade tube", "engine=4 pixel=3 colormode=2 rgblevels=3 saturation=1.4 scan=1 scangap=6 curve=1 fringe=1 glow=1 static=1 staticamount=0.08"},
    {"Bad reception", "engine=13 pixel=3 colormode=3 palette=10 wave=1 wavecount=7 waveamount=16 waveflux=0.6 wavephase=0.4 scan=1 scangap=5 static=1 roll=1"},
};
