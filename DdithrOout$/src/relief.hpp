// Stepped 3D relief from the dithered picture, its preview, and vector / mesh export.
#pragma once
#include "render.hpp"

struct Relief {
    int nx = 0, ny = 0;
    std::vector<uint8_t> level;     // per cell: 0 = empty, 1..colors.size()
    std::vector<Px> colors;         // color of each level, lowest first
    float cell = 0.5f, base = 2, step = 1;
    bool byLayer = true;
    bool flat() const { return step < 0.005f; }
    float top(int l) const { return l <= 0 ? 0 : flat() ? base : base + (l - 1) * step; }
    float width() const { return nx * cell; }
    float depth() const { return ny * cell; }
    float height() const;
};

struct View3D { float yaw = 0.5f, pitch = 0.9f, zoom = 1, panX = 0, panY = 0; };

Relief makeRelief(const Flat& f, const Settings& s);
Image drawRelief(const Relief& r, const View3D& v, int w, int h, Px background);

bool saveSvg(const std::filesystem::path& p, const Flat& f, std::string& err);
bool saveStl(const std::filesystem::path& p, const Relief& r, bool splitColors, std::string& err);
bool saveObj(const std::filesystem::path& p, const Relief& r, std::string& err);   // writes the .mtl beside it
bool save3mf(const std::filesystem::path& p, const Relief& r, std::string& err);
