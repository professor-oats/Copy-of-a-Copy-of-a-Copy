#include "image.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#ifdef HAVE_WEBP
#include <webp/decode.h>
#endif
#ifdef HAVE_AVIF
#include <avif/avif.h>
#endif

namespace fs = std::filesystem;
typedef std::vector<uint8_t> Bytes;

static bool readFile(const fs::path& path, Bytes& out) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    std::streamoff n = f.tellg();
    if (n <= 0) return false;
    out.resize((size_t)n);
    f.seekg(0);
    return (bool)f.read((char*)out.data(), n);
}

// Phones store photos sideways and note the rotation in EXIF; stb ignores it.
static int exifOrientation(const Bytes& d) {
    if (d.size() < 4 || d[0] != 0xFF || d[1] != 0xD8) return 1;
    size_t i = 2;
    while (i + 4 <= d.size() && d[i] == 0xFF) {
        int marker = d[i + 1];
        size_t len = (size_t)d[i + 2] << 8 | d[i + 3];
        if (marker == 0xDA || len < 2) break;
        size_t end = std::min(d.size(), i + 2 + len);
        size_t t = i + 10;                                  // start of the TIFF header
        if (marker == 0xE1 && t + 8 <= end && !memcmp(&d[i + 4], "Exif\0", 5)) {
            bool le = d[t] == 'I';
            auto u16 = [&](size_t o) -> uint32_t {
                if (o + 2 > end) return 0;
                return le ? d[o] | d[o + 1] << 8 : d[o] << 8 | d[o + 1];
            };
            auto u32 = [&](size_t o) -> uint32_t {
                return le ? u16(o) | u16(o + 2) << 16 : u16(o) << 16 | u16(o + 2);
            };
            size_t ifd = t + u32(t + 4);
            uint32_t n = u16(ifd);
            for (uint32_t k = 0; k < n; k++) {
                size_t e = ifd + 2 + (size_t)k * 12;
                if (e + 12 > end) break;
                if (u16(e) == 0x0112) {
                    int o = (int)u16(e + 8);
                    return o >= 1 && o <= 8 ? o : 1;
                }
            }
        }
        i += 2 + len;
    }
    return 1;
}

static void applyOrientation(Image& im, int o) {
    if (o <= 1) return;
    bool swap = o >= 5;
    Image r(swap ? im.h : im.w, swap ? im.w : im.h);
    for (int y = 0; y < r.h; y++)
        for (int x = 0; x < r.w; x++) {
            int sx = swap ? y : x, sy = swap ? x : y;
            if (o == 2 || o == 3 || o == 7 || o == 8) sx = im.w - 1 - sx;
            if (o == 3 || o == 4 || o == 6 || o == 7) sy = im.h - 1 - sy;
            r.row(y)[x] = im.row(sy)[sx];
        }
    im = std::move(r);
}

bool loadImage(const fs::path& path, Image& out, std::string& err) {
    Bytes d;
    if (!readFile(path, d)) { err = "Can't read " + path.filename().u8string(); return false; }

    if (d.size() > 12 && !memcmp(&d[0], "RIFF", 4) && !memcmp(&d[8], "WEBP", 4)) {
#ifdef HAVE_WEBP
        int w = 0, h = 0;
        if (!WebPGetInfo(d.data(), d.size(), &w, &h)) { err = "Damaged WebP file"; return false; }
        Image im(w, h);
        if (!WebPDecodeRGBAInto(d.data(), d.size(), (uint8_t*)im.p.data(), im.p.size() * 4, w * 4)) {
            err = "Couldn't decode this WebP (animated files aren't supported)"; return false;
        }
        out = std::move(im);
        return true;
#else
        err = "This is a WebP file, whatever its extension says. Install libwebp and rebuild with make.";
        return false;
#endif
    }
    if (d.size() > 12 && !memcmp(&d[4], "ftyp", 4)) {
#ifdef HAVE_AVIF
        avifDecoder* dec = avifDecoderCreate();
        avifImage* av = avifImageCreateEmpty();
        avifResult res = avifDecoderReadMemory(dec, av, d.data(), d.size());
        if (res == AVIF_RESULT_OK) {
            Image im((int)av->width, (int)av->height);
            avifRGBImage rgb;
            avifRGBImageSetDefaults(&rgb, av);
            rgb.format = AVIF_RGB_FORMAT_RGBA;
            rgb.depth = 8;
            rgb.pixels = (uint8_t*)im.p.data();
            rgb.rowBytes = av->width * 4;
            res = avifImageYUVToRGB(av, &rgb);
            if (res == AVIF_RESULT_OK) out = std::move(im);
        }
        avifImageDestroy(av);
        avifDecoderDestroy(dec);
        if (res != AVIF_RESULT_OK) { err = std::string("Couldn't decode AVIF/HEIF: ") + avifResultToString(res); return false; }
        return true;
#else
        err = "This is an AVIF file, whatever its extension says. Install libavif and rebuild with make.";
        return false;
#endif
    }

    int w, h, n;
    uint8_t* px = stbi_load_from_memory(d.data(), (int)d.size(), &w, &h, &n, 4);
    if (!px) { err = "Not an image this program can read: " + path.filename().u8string(); return false; }
    Image im(w, h);
    memcpy(im.p.data(), px, im.p.size() * 4);
    stbi_image_free(px);
    applyOrientation(im, exifOrientation(d));
    out = std::move(im);
    return true;
}

static std::string lowerExt(const fs::path& p) {
    std::string e = p.extension().u8string();
    for (char& c : e) c = (char)tolower((unsigned char)c);
    return e;
}

bool canSaveExtension(const fs::path& p) {
    std::string e = lowerExt(p);
    return e == ".png" || e == ".jpg" || e == ".jpeg" || e == ".bmp" || e == ".tga";
}

bool saveImage(const fs::path& path, const Image& im, std::string& err) {
    std::string e = lowerExt(path);
    if (!canSaveExtension(path)) { err = "Use a .png, .jpg, .bmp or .tga file name"; return false; }
    std::ofstream f(path, std::ios::binary);
    if (!f) { err = "Can't write to " + path.u8string(); return false; }
    auto wr = [](void* c, void* data, int n) { ((std::ofstream*)c)->write((const char*)data, n); };
    int ok;
    if (e == ".png")      ok = stbi_write_png_to_func(wr, &f, im.w, im.h, 4, im.p.data(), im.w * 4);
    else if (e == ".bmp") ok = stbi_write_bmp_to_func(wr, &f, im.w, im.h, 4, im.p.data());
    else if (e == ".tga") ok = stbi_write_tga_to_func(wr, &f, im.w, im.h, 4, im.p.data());
    else                  ok = stbi_write_jpg_to_func(wr, &f, im.w, im.h, 4, im.p.data(), 95);
    f.close();
    if (!ok || !f) { err = "Writing the file failed (disk full?)"; return false; }
    return true;
}
