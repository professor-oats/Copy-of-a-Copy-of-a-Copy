#include "relief.hpp"
#include "parallel.hpp"
#include "stb_image_write.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>

namespace fs = std::filesystem;
STBIWDEF unsigned char* stbi_zlib_compress(unsigned char* data, int data_len, int* out_len, int quality);

static const int kMaxLevels = 16;           // what common multi-material slicers accept
static float lum(Px p) { return 0.299f * p.r + 0.587f * p.g + 0.114f * p.b; }

float Relief::height() const {
    int m = 0;
    for (uint8_t l : level) m = std::max(m, (int)l);
    return top(m);
}

Relief makeRelief(const Flat& f, const Settings& s) {
    Relief r;
    r.cell = s[P_CELLMM]; r.base = s[P_BASEMM]; r.step = s[P_STEPMM]; r.byLayer = s.on(P_BYLAYER);
    int L = std::max(f.gw, f.gh), n = std::min(s.i(P_DETAIL), L);
    r.nx = std::max(1, (int)std::lround((double)f.gw * n / L));
    r.ny = std::max(1, (int)std::lround((double)f.gh * n / L));
    size_t cells = (size_t)r.nx * r.ny;
    // Each cell takes the most common color it covers.
    std::vector<uint16_t> pick(cells);
    parallelFor(r.ny, [&](int a, int b) {
        std::vector<int> count(f.pal.size() + 1, 0);
        std::vector<uint16_t> seen;
        for (int y = a; y < b; y++) for (int x = 0; x < r.nx; x++) {
            int x0 = (int)((int64_t)x * f.gw / r.nx), x1 = std::max(x0 + 1, (int)((int64_t)(x + 1) * f.gw / r.nx));
            int y0 = (int)((int64_t)y * f.gh / r.ny), y1 = std::max(y0 + 1, (int)((int64_t)(y + 1) * f.gh / r.ny));
            seen.clear();
            uint16_t best = f.idx[(size_t)((y0 + y1) / 2) * f.gw + (x0 + x1) / 2];     // the middle wins ties
            for (int j = y0; j < y1; j++) for (int i = x0; i < x1; i++) {
                uint16_t k = f.idx[(size_t)j * f.gw + i];
                int c = k == HOLE ? (int)f.pal.size() : k;
                if (!count[c]++) seen.push_back(k);
            }
            auto cnt = [&](uint16_t k) -> int& { return count[k == HOLE ? f.pal.size() : k]; };
            for (uint16_t k : seen) if (cnt(k) > cnt(best)) best = k;
            for (uint16_t k : seen) cnt(k) = 0;
            pick[(size_t)y * r.nx + x] = best;
        }
    });
    std::vector<uint32_t> count(f.pal.size(), 0);
    for (uint16_t k : pick) if (k != HOLE) count[k]++;
    std::vector<int> keep;
    for (size_t i = 0; i < count.size(); i++) if (count[i]) keep.push_back((int)i);
    std::stable_sort(keep.begin(), keep.end(), [&](int a, int b) { return count[a] > count[b]; });
    if ((int)keep.size() > kMaxLevels) keep.resize(kMaxLevels);
    std::stable_sort(keep.begin(), keep.end(), [&](int a, int b) { return lum(f.pal[a]) < lum(f.pal[b]); });
    if (s.on(P_RELINV)) std::reverse(keep.begin(), keep.end());
    std::vector<uint8_t> map(f.pal.size(), 0);
    for (size_t i = 0; i < f.pal.size(); i++) {         // rarer colors join the closest one kept
        int best = 0, bd = 1 << 30;
        for (size_t k = 0; k < keep.size(); k++) {
            Px a = f.pal[i], b = f.pal[keep[k]];
            int d = (a.r - b.r) * (a.r - b.r) + (a.g - b.g) * (a.g - b.g) + (a.b - b.b) * (a.b - b.b);
            if (d < bd) { bd = d; best = (int)k; }
        }
        map[i] = (uint8_t)(best + 1);
    }
    for (int k : keep) r.colors.push_back(f.pal[k]);
    r.level.resize(cells);
    for (size_t i = 0; i < cells; i++) r.level[i] = pick[i] == HOLE ? 0 : map[pick[i]];
    return r;
}

// ---------------------------------------------------------------- preview

struct P2 { float x, y; };

static void fillQuad(Image& im, const P2 q[4], Px c, int bandTop, int bandEnd) {
    float minx = std::min({q[0].x, q[1].x, q[2].x, q[3].x}), maxx = std::max({q[0].x, q[1].x, q[2].x, q[3].x});
    float miny = std::min({q[0].y, q[1].y, q[2].y, q[3].y}), maxy = std::max({q[0].y, q[1].y, q[2].y, q[3].y});
    if (maxx < 0 || minx >= im.w) return;
    int y0 = std::max(bandTop, (int)std::ceil(miny - 0.5f)), y1 = std::min(bandEnd - 1, (int)std::floor(maxy - 0.5f));
    for (int y = y0; y <= y1; y++) {
        float cy = y + 0.5f, l = 1e9f, r = -1e9f;
        for (int k = 0; k < 4; k++) {               // convex, so one span per row
            P2 a = q[k], b = q[(k + 1) & 3];
            if ((a.y <= cy) == (b.y <= cy)) continue;
            float x = a.x + (b.x - a.x) * (cy - a.y) / (b.y - a.y);
            l = std::min(l, x); r = std::max(r, x);
        }
        int x0 = std::max(0, (int)std::ceil(l - 0.5f)), x1 = std::min(im.w - 1, (int)std::ceil(r - 0.5f) - 1);
        Px* row = im.row(y);
        for (int x = x0; x <= x1; x++) row[x] = c;
    }
}

Image drawRelief(const Relief& r, const View3D& v, int w, int h, Px background) {
    Image im(w, h);
    std::fill(im.p.begin(), im.p.end(), background);
    if (!r.nx || r.level.empty()) return im;
    float cy = std::cos(v.yaw), sy = std::sin(v.yaw), sp = std::sin(v.pitch), cp = std::cos(v.pitch);
    float W = r.width(), D = r.depth(), H = r.height();
    float k = std::min(w, h) / (std::sqrt(W * W + D * D + H * H) * 1.02f) * v.zoom;
    float ox = w * 0.5f + v.panX * std::min(w, h), oy = h * 0.5f + v.panY * std::min(w, h) + H * 0.5f * cp * k;
    // Straight-on view: x right, y away from the viewer, z up.
    auto proj = [&](float X, float Y, float Z) {
        float sx = X * cy - Y * sy, d = X * sy + Y * cy;
        return P2{ox + sx * k, oy - (d * sp + Z * cp) * k};
    };
    auto shade = [](Px c, float m) { return Px{(uint8_t)(c.r * m), (uint8_t)(c.g * m), (uint8_t)(c.b * m), 255}; };
    int L = (int)r.colors.size();
    std::vector<Px> top(L + 1), sideX(L + 1), sideY(L + 1);
    for (int l = 1; l <= L; l++) {
        Px c = r.colors[l - 1];
        Px lift{(uint8_t)std::max<int>(c.r, 26), (uint8_t)std::max<int>(c.g, 26), (uint8_t)std::max<int>(c.b, 28), 255};     // keep black shapes readable
        top[l] = lift; sideX[l] = shade(lift, 0.62f); sideY[l] = shade(lift, 0.78f);
    }
    auto at = [&](int i, int j) { return i < 0 || j < 0 || i >= r.nx || j >= r.ny ? 0 : (int)r.level[(size_t)j * r.nx + i]; };
    int bands = std::max(1, h / 48);
    // Painter's order: far cells first. Each thread paints its own strip of the screen.
    parallelFor(bands * 32, [&](int a, int b) {
        for (int bi = (a + 31) / 32; bi * 32 < b; bi++) {
            int y0 = h * bi / bands, y1 = h * (bi + 1) / bands;
            for (int jj = 0; jj < r.ny; jj++) {
                int j = cy > 0 ? jj : r.ny - 1 - jj;                // row 0 is the picture's top, farthest at yaw 0
                float Yb = D * 0.5f - j * r.cell, Ya = Yb - r.cell;
                // Skip rows that can't touch this strip.
                P2 e[4] = {proj(-W / 2, Ya, 0), proj(W / 2, Ya, 0), proj(-W / 2, Yb, 0), proj(W / 2, Yb, 0)};
                float lo = std::min({e[0].y, e[1].y, e[2].y, e[3].y}) - H * cp * k, hi = std::max({e[0].y, e[1].y, e[2].y, e[3].y});
                if (hi < y0 || lo > y1) continue;
                for (int ii = 0; ii < r.nx; ii++) {
                    int i = sy > 0 ? r.nx - 1 - ii : ii;
                    int l = at(i, j);
                    if (!l) continue;
                    float Xa = i * r.cell - W * 0.5f, Xb = Xa + r.cell, z = r.top(l);
                    auto wall = [&](int nb, float X0, float Y0, float X1, float Y1, const std::vector<Px>& col) {
                        if (nb >= l && !(nb == 0)) return;
                        if (nb && r.flat()) return;
                        float from = r.top(nb);
                        for (int m = r.byLayer && !r.flat() ? nb + 1 : l; m <= l; m++) {
                            float z0 = r.byLayer && !r.flat() ? std::max(from, r.top(m - 1)) : from, z1 = r.top(m);
                            P2 q[4] = {proj(X0, Y0, z0), proj(X1, Y1, z0), proj(X1, Y1, z1), proj(X0, Y0, z1)};
                            fillQuad(im, q, col[m], y0, y1);
                        }
                    };
                    if (sy > 0) wall(at(i - 1, j), Xa, Ya, Xa, Yb, sideX); else if (sy < 0) wall(at(i + 1, j), Xb, Ya, Xb, Yb, sideX);
                    if (cy > 0) wall(at(i, j + 1), Xa, Ya, Xb, Ya, sideY); else wall(at(i, j - 1), Xa, Yb, Xb, Yb, sideY);
                    P2 q[4] = {proj(Xa, Ya, z), proj(Xb, Ya, z), proj(Xb, Yb, z), proj(Xa, Yb, z)};
                    fillQuad(im, q, top[l], y0, y1);
                }
            }
        }
    });
    return im;
}

// ---------------------------------------------------------------- mesh

struct Mesh {
    struct V { float x, y, z; };
    struct T { uint32_t v[3]; uint8_t color; };
    std::vector<V> v;
    std::vector<T> t;
};

// Closed surface around the filled cells. All corners lie on one lattice, so
// edges always meet exactly. Where two blocks touch only along an edge the
// corner is duplicated, which keeps every edge shared by exactly two triangles.
static Mesh buildMesh(const Relief& r, int only) {
    int nx = r.nx, ny = r.ny, L = r.flat() ? 1 : (int)r.colors.size();
    auto owner = [&](int i, int j, int k) -> int {      // color filling a block, 0 = air
        if (i < 0 || j < 0 || i >= nx || j >= ny || k < 0 || k >= L) return 0;
        int l = r.level[(size_t)j * nx + i];
        if (r.flat()) return l && (!only || l == only) ? l : 0;
        if (l < k + 1) return 0;
        int c = r.byLayer ? k + 1 : l;
        return !only || c == only ? c : 0;
    };
    Mesh m;
    size_t plane = (size_t)(nx + 1) * (ny + 1);
    std::vector<int> head(plane * (L + 1), -1), next;
    std::vector<uint8_t> comp;
    auto vertex = [&](int x, int y, int z, int bi, int bj, int bk) -> uint32_t {
        // Which of the 8 blocks around this corner hang together with the block that owns the face?
        int full = 0;
        for (int q = 0; q < 8; q++) if (owner(x - 1 + (q & 1), y - 1 + (q >> 1 & 1), z - 1 + (q >> 2))) full |= 1 << q;
        int grp = 1 << ((bi - x + 1) | (bj - y + 1) << 1 | (bk - z + 1) << 2);
        for (int old = 0; old != grp;) {
            old = grp;
            for (int q = 0; q < 8; q++) if (grp >> q & 1) grp |= full & (1 << (q ^ 1) | 1 << (q ^ 2) | 1 << (q ^ 4));
        }
        size_t slot = plane * z + (size_t)y * (nx + 1) + x;
        for (int i = head[slot]; i >= 0; i = next[i]) if (comp[i] == grp) return (uint32_t)i;
        m.v.push_back({x * r.cell, (ny - y) * r.cell, z == 0 ? 0 : r.top(z)});
        next.push_back(head[slot]); comp.push_back((uint8_t)grp);
        head[slot] = (int)m.v.size() - 1;
        return (uint32_t)head[slot];
    };
    // Corner offsets of each face, counter-clockwise seen from outside (y is mirrored on output).
    static const int dir[6][3] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
    static const int quad[6][4][3] = {
        {{1,1,0},{1,0,0},{1,0,1},{1,1,1}}, {{0,0,0},{0,1,0},{0,1,1},{0,0,1}},
        {{0,1,0},{1,1,0},{1,1,1},{0,1,1}}, {{1,0,0},{0,0,0},{0,0,1},{1,0,1}},
        {{0,1,1},{1,1,1},{1,0,1},{0,0,1}}, {{0,0,0},{1,0,0},{1,1,0},{0,1,0}}};
    for (int k = 0; k < L; k++) for (int j = 0; j < ny; j++) for (int i = 0; i < nx; i++) {
        int c = owner(i, j, k);
        if (!c) continue;
        for (int d = 0; d < 6; d++) {
            if (owner(i + dir[d][0], j + dir[d][1], k + dir[d][2])) continue;
            uint32_t q[4];
            for (int n = 0; n < 4; n++) q[n] = vertex(i + quad[d][n][0], j + quad[d][n][1], k + quad[d][n][2], i, j, k);
            m.t.push_back({{q[0], q[1], q[2]}, (uint8_t)c});
            m.t.push_back({{q[0], q[2], q[3]}, (uint8_t)c});
        }
    }
    return m;
}

static bool finish(std::ofstream& f, std::string& err) {
    f.close();
    if (!f) { err = "Writing the file failed (disk full?)"; return false; }
    return true;
}
static std::string hex(Px p) { char b[8]; snprintf(b, sizeof b, "%02x%02x%02x", p.r, p.g, p.b); return b; }

static bool writeStl(const fs::path& p, const Mesh& m, std::string& err) {
    std::ofstream f(p, std::ios::binary);
    if (!f) { err = "Can't write to " + p.u8string(); return false; }
    std::vector<char> out(84 + m.t.size() * 50, 0);
    memcpy(out.data(), "DitherBench relief, millimeters", 31);
    uint32_t n = (uint32_t)m.t.size();
    memcpy(&out[80], &n, 4);
    char* o = &out[84];
    for (auto& t : m.t) {
        const Mesh::V &a = m.v[t.v[0]], &b = m.v[t.v[1]], &c = m.v[t.v[2]];
        float ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z, vx = c.x - a.x, vy = c.y - a.y, vz = c.z - a.z;
        float q[12] = {uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx, a.x, a.y, a.z, b.x, b.y, b.z, c.x, c.y, c.z};
        float l = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
        if (l > 0) for (int i = 0; i < 3; i++) q[i] /= l;
        memcpy(o, q, 48);
        o += 50;
    }
    f.write(out.data(), (std::streamsize)out.size());
    return finish(f, err);
}

static bool checkEmpty(const Relief& r, std::string& err) {
    if (!r.colors.empty()) return false;
    err = "Nothing to export: every color is left out";
    return true;
}

bool saveStl(const fs::path& p, const Relief& r, bool split, std::string& err) {
    if (checkEmpty(r, err)) return false;
    if (!split) return writeStl(p, buildMesh(r, 0), err);
    for (int c = 1; c <= (int)r.colors.size(); c++) {
        Mesh m = buildMesh(r, c);
        if (m.t.empty()) continue;
        fs::path q = p;
        q.replace_filename(fs::u8path(p.stem().u8string() + "_" + std::to_string(c) + "_" + hex(r.colors[c - 1]) + ".stl"));
        if (!writeStl(q, m, err)) return false;
    }
    return true;
}

bool saveObj(const fs::path& p, const Relief& r, std::string& err) {
    if (checkEmpty(r, err)) return false;
    Mesh m = buildMesh(r, 0);
    fs::path mp = p; mp.replace_extension(".mtl");
    std::ofstream f(p, std::ios::binary), g(mp, std::ios::binary);
    if (!f || !g) { err = "Can't write to " + p.u8string(); return false; }
    char b[128];
    std::string s = "# DitherBench relief, millimeters\nmtllib " + mp.filename().u8string() + "\n";
    for (auto& v : m.v) { snprintf(b, sizeof b, "v %.7g %.7g %.7g\n", v.x, v.y, v.z); s += b; }
    for (int c = 1; c <= (int)r.colors.size(); c++) {
        Px q = r.colors[c - 1];
        snprintf(b, sizeof b, "newmtl c%d_%s\nKd %.4f %.4f %.4f\n", c, hex(q).c_str(), q.r / 255., q.g / 255., q.b / 255.);
        g << b;
        s += "usemtl c" + std::to_string(c) + "_" + hex(q) + "\n";
        for (auto& t : m.t) if (t.color == c) { snprintf(b, sizeof b, "f %u %u %u\n", t.v[0] + 1, t.v[1] + 1, t.v[2] + 1); s += b; }
    }
    f << s;
    return finish(g, err) && finish(f, err);
}

// ---------------------------------------------------------------- 3MF (a zip of XML)

static uint32_t crc32(const std::string& s) {
    static const std::vector<uint32_t> t = [] {
        std::vector<uint32_t> t(256);
        for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ c >> 1 : c >> 1; t[i] = c; }
        return t;
    }();
    uint32_t c = 0xFFFFFFFFu;
    for (unsigned char x : s) c = t[(c ^ x) & 255] ^ c >> 8;
    return ~c;
}

bool save3mf(const fs::path& p, const Relief& r, std::string& err) {
    if (checkEmpty(r, err)) return false;
    Mesh m = buildMesh(r, 0);
    char b[256];
    std::string s = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<model unit=\"millimeter\" xml:lang=\"en-US\" xmlns=\"http://schemas.microsoft.com/3dmanufacturing/core/2015/02\" xmlns:slic3rpe=\"http://schemas.slic3r.org/3mf/2017/06\">\n"
        "<metadata name=\"Application\">DitherBench</metadata>\n<metadata name=\"slic3rpe:MmPaintingVersion\">1</metadata>\n<resources>\n<basematerials id=\"1\">\n";
    for (size_t i = 0; i < r.colors.size(); i++) s += "<base name=\"Color " + std::to_string(i + 1) + "\" displaycolor=\"#" + hex(r.colors[i]) + "FF\"/>\n";
    s += "</basematerials>\n<object id=\"2\" type=\"model\" pid=\"1\" pindex=\"0\"><mesh>\n<vertices>\n";
    for (auto& v : m.v) { snprintf(b, sizeof b, "<vertex x=\"%.7g\" y=\"%.7g\" z=\"%.7g\"/>\n", v.x, v.y, v.z); s += b; }
    s += "</vertices>\n<triangles>\n";
    for (auto& t : m.t) {
        // Standard material index, plus the per-triangle filament codes that PrusaSlicer and Bambu/Orca use.
        char code[4];
        if (t.color <= 2) snprintf(code, sizeof code, "%X", t.color * 4); else snprintf(code, sizeof code, "%XC", (unsigned)(t.color - 3) & 15u);
        snprintf(b, sizeof b, "<triangle v1=\"%u\" v2=\"%u\" v3=\"%u\" pid=\"1\" p1=\"%d\" slic3rpe:mmu_segmentation=\"%s\" paint_color=\"%s\"/>\n", t.v[0], t.v[1], t.v[2], t.color - 1, code, code);
        s += b;
    }
    s += "</triangles>\n</mesh></object>\n</resources>\n<build><item objectid=\"2\"/></build>\n</model>\n";
    const std::pair<std::string, std::string> files[] = {
        {"[Content_Types].xml", "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"model\" ContentType=\"application/vnd.ms-package.3dmanufacturing-3dmodel+xml\"/></Types>\n"},
        {"_rels/.rels", "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Target=\"/3D/3dmodel.model\" Id=\"rel0\" Type=\"http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel\"/></Relationships>\n"},
        {"3D/3dmodel.model", std::move(s)}};
    if (files[2].second.size() > 1900000000u) { err = "Too much detail for one 3MF file. Lower Detail."; return false; }
    std::ofstream f(p, std::ios::binary);
    if (!f) { err = "Can't write to " + p.u8string(); return false; }
    std::string dir;
    uint32_t pos = 0;
    auto le = [](std::string& o, uint32_t x, int n) { for (int i = 0; i < n; i++) o += (char)(x >> 8 * i & 255); };
    for (auto& e : files) {
        int zn = 0;
        unsigned char* z = stbi_zlib_compress((unsigned char*)e.second.data(), (int)e.second.size(), &zn, 5);
        if (!z) { err = "Out of memory"; return false; }
        std::string info;                                   // shared by both zip headers
        le(info, 20, 2); le(info, 0, 2); le(info, 8, 2); le(info, 0, 2); le(info, 0x21, 2);
        le(info, crc32(e.second), 4); le(info, (uint32_t)zn - 6, 4); le(info, (uint32_t)e.second.size(), 4); le(info, (uint32_t)e.first.size(), 2); le(info, 0, 2);
        std::string head = "PK\3\4" + info + e.first;
        f << head;
        f.write((const char*)z + 2, zn - 6);                // zlib wrapper removed: 2 bytes before, 4 after
        dir += "PK\1\2"; le(dir, 20, 2); dir += info; le(dir, 0, 2); le(dir, 0, 2); le(dir, 0, 2); le(dir, 0, 4); le(dir, pos, 4); dir += e.first;
        pos += (uint32_t)(head.size() + zn - 6);
        free(z);
    }
    std::string end = "PK\5\6";
    le(end, 0, 4); le(end, 3, 2); le(end, 3, 2); le(end, (uint32_t)dir.size(), 4); le(end, pos, 4); le(end, 0, 2);
    f << dir << end;
    return finish(f, err);
}

// ---------------------------------------------------------------- SVG

bool saveSvg(const fs::path& p, const Flat& f, std::string& err) {
    std::ofstream o(p, std::ios::binary);
    if (!o) { err = "Can't write to " + p.u8string(); return false; }
    // Runs of equal cells become rectangles, stretched down while the row below matches.
    struct Run { int x0, x1, y0; uint16_t k; };
    std::vector<std::string> path(f.pal.size());
    std::vector<Run> open, now;
    char b[96];
    auto close = [&](const Run& r, int y) {
        int X = r.x0 * f.px, Y = r.y0 * f.px, W = std::min(f.w, r.x1 * f.px) - X, H = std::min(f.h, y * f.px) - Y;
        snprintf(b, sizeof b, "M%d %dh%dv%dh-%dz", X, Y, W, H, W);
        path[r.k] += b;
    };
    for (int y = 0; y <= f.gh; y++) {
        now.clear();
        if (y < f.gh) for (int x = 0; x < f.gw;) {
            uint16_t k = f.idx[(size_t)y * f.gw + x];
            int e = x + 1;
            while (e < f.gw && f.idx[(size_t)y * f.gw + e] == k) e++;
            if (k != HOLE) now.push_back({x, e, y, k});
            x = e;
        }
        size_t a = 0;
        for (auto& r : now) {
            while (a < open.size() && open[a].x0 < r.x0) close(open[a++], y);
            if (a < open.size() && open[a].x0 == r.x0) {
                if (open[a].x1 == r.x1 && open[a].k == r.k) r.y0 = open[a].y0; else close(open[a], y);
                a++;
            }
        }
        while (a < open.size()) close(open[a++], y);
        open = now;
    }
    o << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << f.w << "\" height=\"" << f.h << "\" viewBox=\"0 0 " << f.w << " " << f.h << "\" shape-rendering=\"crispEdges\">\n";
    for (size_t k = 0; k < path.size(); k++) if (!path[k].empty()) o << "<path fill=\"#" << hex(f.pal[k]) << "\" d=\"" << path[k] << "\"/>\n";
    o << "</svg>\n";
    return finish(o, err);
}
