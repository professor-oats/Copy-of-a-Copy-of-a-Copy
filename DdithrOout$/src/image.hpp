// Image container plus loading / saving.
#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

struct Px { uint8_t r, g, b, a; };

struct Image {
    int w = 0, h = 0;
    std::vector<Px> p;
    Image() = default;
    Image(int w_, int h_) : w(w_), h(h_), p((size_t)w_ * h_) {}
    Px*       row(int y)       { return p.data() + (size_t)y * w; }
    const Px* row(int y) const { return p.data() + (size_t)y * w; }
};

// The format is detected from the file's content, never from its extension.
bool loadImage(const std::filesystem::path& path, Image& out, std::string& err);
// The format is chosen by extension: .png .jpg .jpeg .bmp .tga
bool saveImage(const std::filesystem::path& path, const Image& img, std::string& err);
bool canSaveExtension(const std::filesystem::path& path);
