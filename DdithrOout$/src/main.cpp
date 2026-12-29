// DitherBench - window, canvas and panels.
#include "filedialog.hpp"
#include "font_karla.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_sdlrenderer2.h"
#include "parallel.hpp"
#include "relief.hpp"
#include <cmath>
#include <condition_variable>
#include <deque>
#include <fstream>
#include <iterator>
#include <mutex>

typedef std::shared_ptr<const Image> ImagePtr;
static Uint32 g_wake;

// ---------------------------------------------------------------- background work

struct Job { ImagePtr src; Settings s; bool solid = false; View3D view; int vw = 0, vh = 0; };
struct Result { Rendered out; std::shared_ptr<const Relief> relief; ImagePtr view; double ms = 0; };

class Worker {      // always works on the newest request
public:
    Worker() : th([this] { loop(); }) {}
    ~Worker() { { std::lock_guard<std::mutex> l(m); quit = true; } cv.notify_all(); th.join(); }
    void submit(Job j) { { std::lock_guard<std::mutex> l(m); next = std::move(j); pending = true; } cv.notify_all(); }
    bool take(Result& r) { std::lock_guard<std::mutex> l(m); if (!fresh) return false; r = result; fresh = false; return true; }
    bool busy() { std::lock_guard<std::mutex> l(m); return pending || working; }
    void wait() { std::unique_lock<std::mutex> l(m); idle.wait(l, [this] { return !pending && !working; }); }
private:
    void loop() {
        Renderer ren;
        std::shared_ptr<const Flat> lastFlat;
        std::shared_ptr<const Relief> relief;
        std::vector<float> lastKey;
        std::unique_lock<std::mutex> l(m);
        for (;;) {
            cv.wait(l, [this] { return quit || pending; });
            if (quit) return;
            Job j = std::move(next);
            next = Job(); pending = false; working = true;
            l.unlock();
            Uint64 t0 = SDL_GetPerformanceCounter();
            Result r;
            r.out = ren.render(j.src, j.s);
            if (j.solid) {
                std::vector<float> key;
                for (int p = 0; p < P_COUNT; p++) if (kParams[p].section == S_RELIEF) key.push_back(j.s.v[p]);
                if (r.out.flat != lastFlat || key != lastKey || !relief) { relief = std::make_shared<Relief>(makeRelief(*r.out.flat, j.s)); lastFlat = r.out.flat; lastKey = key; }
                r.relief = relief;
                r.view = std::make_shared<Image>(drawRelief(*relief, j.view, j.vw, j.vh, Px{15, 15, 18, 255}));
            }
            r.ms = (double)(SDL_GetPerformanceCounter() - t0) * 1000 / SDL_GetPerformanceFrequency();
            l.lock();
            result = std::move(r); working = false; fresh = true;
            idle.notify_all();
            SDL_Event e; SDL_zero(e); e.type = g_wake; SDL_PushEvent(&e);
        }
    }
    std::mutex m; std::condition_variable cv, idle;
    bool quit = false, pending = false, working = false, fresh = false;
    Job next; Result result;
    std::thread th;
};

static bool exportFile(const fs::path& p, const Rendered& r, const Settings& s, int scale, bool splitStl, std::string& err) {
    std::string e = p.extension().u8string();
    for (char& c : e) c = (char)tolower((unsigned char)c);
    if (e == ".svg") return saveSvg(p, *r.flat, err);
    if (e == ".stl" || e == ".obj" || e == ".3mf") {
        Relief rel = makeRelief(*r.flat, s);
        return e == ".stl" ? saveStl(p, rel, splitStl, err) : e == ".obj" ? saveObj(p, rel, err) : save3mf(p, rel, err);
    }
    if (scale <= 1) return saveImage(p, *r.img, err);
    Image big(r.img->w * scale, r.img->h * scale);     // whole-number enlargement keeps cells sharp
    parallelFor(big.h, [&](int a, int b) { for (int y = a; y < b; y++) for (int x = 0; x < big.w; x++) big.row(y)[x] = r.img->row(y / scale)[x / scale]; });
    return saveImage(p, big, err);
}

// ---------------------------------------------------------------- application

// Changing a texture's filter binds it in SDL's OpenGL renderers without SDL noticing,
// and whatever is drawn next (our panels) then uses the wrong texture. Updating any
// texture makes SDL forget its record and bind properly again.
static void setFilter(SDL_Renderer* ren, SDL_Texture* t, SDL_ScaleMode mode) {
    SDL_ScaleMode now;
    if (SDL_GetTextureScaleMode(t, &now) == 0 && now == mode) return;
    SDL_SetTextureScaleMode(t, mode);
    static SDL_Texture* dot = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, 1, 1);
    const Uint32 clear = 0;
    if (dot) SDL_UpdateTexture(dot, nullptr, &clear, 4);
}

struct App {
    SDL_Window* win = nullptr;
    SDL_Renderer* ren = nullptr;
    float ui = 1, wantScale = 0;
    int maxTex = 16384;
    bool quit = false, quitAsk = false;

    ImagePtr src;
    fs::path srcPath;
    Settings s, committed, exported;
    std::deque<Settings> undo, redo;
    std::string presetName;

    Worker worker;
    Result shown;
    Job sent;
    bool everSent = false;
    SDL_Texture *tex = nullptr, *orig = nullptr;
    ImagePtr texOf, origOf;                 // what the textures were made from
    int texW = 0, texH = 0, origW = 0, origH = 0;

    bool solid = false;                     // 3D view
    View3D view;
    float zoom = 1; ImVec2 pan{0, 0}, canvasSize{800, 600};
    bool fit = true, tune = true, holdOrig = false, dragging = false;
    int dragButton = 0;
    ImVec2 dragStart;
    Settings before;
    int exportScale = 1; bool splitStl = false;
    FileDialog files;
    fs::path presetDir;
    std::vector<fs::path> mine;
    std::string message; double messageUntil = 0; bool messageBad = false;

    void say(const std::string& t, bool bad = false) { message = t; messageBad = bad; messageUntil = ImGui::GetTime() + (bad ? 8 : 3); }
    int longSide() const { return src ? workLongSide(s, std::max(src->w, src->h)) : 1000; }

    void openImage(const fs::path& p) {
        auto im = std::make_shared<Image>();
        std::string err;
        if (!loadImage(p, *im, err)) { say(err, true); return; }
        int oldL = longSide();
        bool first = !src;
        src = im; srcPath = p;
        files.dir = fs::absolute(p).parent_path();
        if (first) { s = defaultsFor(longSide()); applyText(s, kPresets[0].text, longSide()); presetName = kPresets[0].name; }
        else rescale(s, oldL, longSide());
        committed = exported = s; undo.clear(); redo.clear();
        fit = true;
        SDL_SetWindowTitle(win, (p.filename().u8string() + " - DitherBench").c_str());
        say(p.filename().u8string() + "  " + std::to_string(im->w) + " x " + std::to_string(im->h));
    }

    void usePreset(const std::string& text, const std::string& name) {
        // A look, not a workspace: size, cut-out and print settings stay as they are.
        Settings n = defaultsFor(longSide());
        for (int p : {(int)P_WORK, (int)P_CUT, (int)P_CUTTOL, (int)P_CUTCLEAR}) n.v[p] = s.v[p];
        for (int p = 0; p < P_COUNT; p++) if (kParams[p].section == S_RELIEF) n.v[p] = s.v[p];
        if (!applyText(n, text, longSide())) { say("No settings found in that file", true); return; }
        n.v[P_WORK] = s.v[P_WORK];
        s = n; presetName = name;
    }
    void loadPresetFile(const fs::path& p) {
        std::ifstream f(p);
        usePreset(std::string((std::istreambuf_iterator<char>(f)), {}), p.stem().u8string());
    }
    void listMine() {
        mine.clear();
        std::error_code ec;
        for (fs::directory_iterator it(presetDir, ec), end; !ec && it != end; it.increment(ec)) if (it->path().extension() == ".dither") mine.push_back(it->path());
        std::sort(mine.begin(), mine.end());
    }

    void show(const Result& r) { shown = r; }

    SDL_Texture* upload(SDL_Texture* t, const Image& im) {
        int w = 0, h = 0;
        if (t) SDL_QueryTexture(t, nullptr, nullptr, &w, &h);
        if (w != im.w || h != im.h) {
            if (t) SDL_DestroyTexture(t);
            t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, im.w, im.h);
            if (!t) { say(std::string("Couldn't show the image: ") + SDL_GetError(), true); return nullptr; }
            SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
        }
        SDL_UpdateTexture(t, nullptr, im.p.data(), im.w * 4);
        return t;
    }
    // Dither patterns turn to moire when a texture is squeezed, so reductions are averaged properly here.
    void refresh(SDL_Texture*& t, ImagePtr& of, int& tw, int& th, const ImagePtr& im, bool reduce) {
        int w = im->w, h = im->h;
        float k = std::min({reduce && zoom < 1 ? zoom : 1.f, (float)maxTex / w, (float)maxTex / h});
        if (k < 1) { w = std::max(1, (int)std::lround(w * k)); h = std::max(1, (int)std::lround(h * k)); }
        if (t && of == im && tw == w && th == h) return;
        t = w == im->w && h == im->h ? upload(t, *im) : upload(t, resizeArea(*im, w, h));
        of = im; tw = w; th = h;
    }

    void pump() {
        if (!src) return;
        Job j{src, s, solid, view, 0, 0};
        if (solid) {
            // Drawn at double size and averaged down once the view is at rest.
            int q = dragging ? 1 : 2;
            j.vw = std::max(8, (int)canvasSize.x * q); j.vh = std::max(8, (int)canvasSize.y * q);
        }
        bool same = everSent && j.src == sent.src && j.s == sent.s && j.solid == sent.solid && (!solid || (j.vw == sent.vw && j.vh == sent.vh && !memcmp(&j.view, &sent.view, sizeof(View3D))));
        if (!same) { worker.submit(j); sent = j; everSent = true; }
        Result r;
        if (worker.take(r)) show(r);
    }
    void finishWork() { pump(); worker.wait(); Result r; if (worker.take(r)) show(r); }

    void commit() {
        if (ImGui::IsAnyItemActive() || dragging || ImGui::IsAnyMouseDown() || s == committed) return;
        undo.push_back(committed);
        if (undo.size() > 200) undo.pop_front();
        redo.clear();
        committed = s;
    }
    void step(std::deque<Settings>& from, std::deque<Settings>& to) {
        if (from.empty()) return;
        to.push_back(s);
        s = committed = from.back();
        from.pop_back();
    }

    // ------------------------------------------------------------ canvas

    static void label(ImDrawList* dl, ImVec2 p, const std::string& t, ImU32 border = 0) {
        ImVec2 z = ImGui::CalcTextSize(t.c_str()), a(p.x - 7, p.y - 5), b(p.x + z.x + 7, p.y + z.y + 5);
        dl->AddRectFilled(a, b, IM_COL32(16, 16, 18, 235), 4);
        if (border) dl->AddRect(a, b, border, 4);
        dl->AddText(p, IM_COL32(240, 240, 240, 255), t.c_str());
    }

    int sizeParam() const {
        switch (s.i(P_ENGINE)) {
            case E_HALFTONE: return P_CELL;
            case E_CONTOUR: return P_DENSITY;
            case E_BEAM: case E_FLOW: return P_SPACING;
            case E_ASCII: return P_CHARSIZE;
            default: return P_PIXEL;
        }
    }

    void canvas(ImVec2 pos, ImVec2 size) {
        ImGui::SetNextWindowPos(pos);
        ImGui::SetNextWindowSize(size);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(15, 15, 18, 255));
        ImGui::Begin("canvas", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImGuiIO& io = ImGui::GetIO();
        if (!src) {
            const char* t = "Drop an image here to start";
            ImVec2 ts = ImGui::CalcTextSize(t), bs(170 * ui, 38 * ui);
            ImGui::SetCursorPos(ImVec2((size.x - ts.x) / 2, size.y / 2 - 40 * ui));
            ImGui::TextUnformatted(t);
            ImGui::SetCursorPos(ImVec2((size.x - bs.x) / 2, size.y / 2));
            if (ImGui::Button("Open image...", bs)) files.open(FileDialog::OpenImage, "");
            if (ImGui::GetTime() < messageUntil) label(dl, ImVec2(pos.x + 20 * ui, pos.y + 16 * ui), message, messageBad ? IM_COL32(255, 100, 90, 255) : 0);
        } else {
            ImGui::InvisibleButton("area", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
            bool hover = ImGui::IsItemHovered();
            if (ImGui::IsItemActivated()) {
                dragging = true;
                dragButton = ImGui::IsMouseClicked(0) && !ImGui::IsKeyDown(ImGuiKey_Space) ? 0 : 2;
                dragStart = io.MousePos; before = s;
            }
            if (solid) canvas3D(dl, pos, size, hover); else canvas2D(dl, pos, size, hover);
            if (dragging && !ImGui::IsItemActive()) dragging = false;
            if (ImGui::GetTime() < messageUntil) {
                ImVec2 z = ImGui::CalcTextSize(message.c_str());
                label(dl, ImVec2(pos.x + (size.x - z.x) / 2, pos.y + 16 * ui), message, messageBad ? IM_COL32(255, 100, 90, 255) : 0);
            }
        }
        ImGui::End();
        ImGui::PopStyleColor(); ImGui::PopStyleVar();
    }

    void canvas2D(ImDrawList* dl, ImVec2 pos, ImVec2 size, bool hover) {
        ImGuiIO& io = ImGui::GetIO();
        ImagePtr im = shown.out.img;
        if (!im) return;
        float W = (float)im->w, H = (float)im->h, pad = 24 * ui;
        if (fit) {
            zoom = std::max(0.01f, std::min((size.x - pad) / W, (size.y - pad) / H));
            if (zoom > 1) zoom = std::floor(zoom);
            pan = ImVec2(std::floor((size.x - W * zoom) / 2), std::floor((size.y - H * zoom) / 2));
        }
        if (hover && io.MouseWheel != 0) {
            float nz = std::clamp(zoom * std::pow(1.25f, io.MouseWheel), 0.02f, 40.f);
            if ((zoom < 1) != (nz < 1) && zoom != 1) nz = 1;            // stop at exact pixels on the way past
            ImVec2 m(io.MousePos.x - pos.x, io.MousePos.y - pos.y);
            pan.x = std::floor(m.x - (m.x - pan.x) * nz / zoom); pan.y = std::floor(m.y - (m.y - pan.y) * nz / zoom);
            zoom = nz; fit = false;
        }
        std::string hud;
        if (dragging && (dragButton == 2 || !tune)) {
            pan.x += io.MouseDelta.x; pan.y += io.MouseDelta.y;
            if (io.MouseDelta.x != 0 || io.MouseDelta.y != 0) fit = false;
        } else if (dragging) {
            int p = sizeParam();
            const ParamDef& d = kParams[p];
            float dx = io.MousePos.x - dragStart.x, dy = io.MousePos.y - dragStart.y;
            s.v[p] = std::clamp(std::round(before.v[p] * std::pow(2.f, dx / (160 * ui)) + dx / (60 * ui)), d.lo, paramMax(p, longSide()));
            s.v[P_CUTOFF] = std::fabs(dy) < 6 * ui ? before.v[P_CUTOFF] : std::clamp(before.v[P_CUTOFF] - dy / size.y, -0.5f, 0.5f);
            char b[128];
            snprintf(b, sizeof b, "%s %d\nCutoff %+.2f", d.label, (int)s.v[p], s.v[P_CUTOFF]);
            hud = b;
        }
        ImVec2 a(pos.x + pan.x, pos.y + pan.y), b(a.x + W * zoom, a.y + H * zoom);
        refresh(tex, texOf, texW, texH, im, true);
        if (holdOrig) refresh(orig, origOf, origW, origH, src, true);
        SDL_Texture* t = holdOrig ? orig : tex;
        // checkerboard, seen through transparent parts
        dl->PushClipRect(ImVec2(std::max(a.x, pos.x), std::max(a.y, pos.y)), ImVec2(std::min(b.x, pos.x + size.x), std::min(b.y, pos.y + size.y)));
        if (transparent()) {
            float q = 12 * ui;
            dl->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), IM_COL32(60, 60, 64, 255));
            for (int y = 0; y * q < size.y; y++) for (int x = y & 1; x * q < size.x; x += 2)
                dl->AddRectFilled(ImVec2(pos.x + x * q, pos.y + y * q), ImVec2(pos.x + (x + 1) * q, pos.y + (y + 1) * q), IM_COL32(82, 82, 88, 255));
        }
        if (t) {
            setFilter(ren, t, zoom >= 1 && !holdOrig ? SDL_ScaleModeNearest : SDL_ScaleModeLinear);
            dl->AddImage((ImTextureID)(intptr_t)t, a, b);
        }
        dl->PopClipRect();
        if (hover || dragging) ImGui::SetMouseCursor(dragging && dragButton == 0 && tune ? ImGuiMouseCursor_Arrow : tune && !ImGui::IsKeyDown(ImGuiKey_Space) ? ImGuiMouseCursor_Arrow : ImGuiMouseCursor_ResizeAll);
        if (!hud.empty()) label(dl, ImVec2(io.MousePos.x + 20, io.MousePos.y + 16), hud);
    }
    bool transparent() const {
        if (!s.skip.empty() || (s.on(P_CUT) && s.on(P_CUTCLEAR))) return true;
        return holdOrig || srcAlpha();
    }
    mutable ImagePtr alphaOf; mutable bool alphaIs = false;
    bool srcAlpha() const {
        if (alphaOf != src) { alphaOf = src; alphaIs = std::any_of(src->p.begin(), src->p.end(), [](Px p) { return p.a < 255; }); }
        return alphaIs;
    }

    void canvas3D(ImDrawList* dl, ImVec2 pos, ImVec2 size, bool hover) {
        ImGuiIO& io = ImGui::GetIO();
        float m = std::min(size.x, size.y);
        if (hover && io.MouseWheel != 0) view.zoom = std::clamp(view.zoom * std::pow(1.18f, io.MouseWheel), 0.2f, 40.f);
        if (dragging && dragButton == 0) {
            view.yaw = std::remainder(view.yaw - io.MouseDelta.x * 0.008f, 6.2831853f);
            view.pitch = std::clamp(view.pitch + io.MouseDelta.y * 0.008f, 0.08f, 1.5708f);
        } else if (dragging) { view.panX += io.MouseDelta.x / m; view.panY += io.MouseDelta.y / m; }
        if (shown.view) {
            if (texOf != shown.view) {
                int w = (int)size.x, h = (int)size.y;
                tex = shown.view->w > w ? upload(tex, resizeArea(*shown.view, w, h)) : upload(tex, *shown.view);
                texOf = shown.view;
            }
            if (tex) { setFilter(ren, tex, SDL_ScaleModeLinear); dl->AddImage((ImTextureID)(intptr_t)tex, pos, ImVec2(pos.x + size.x, pos.y + size.y)); }
        }
        if (shown.relief) {
            char b[160];
            const Relief& r = *shown.relief;
            snprintf(b, sizeof b, "%.0f x %.0f x %.1f mm     %d x %d cells     %d heights", r.width(), r.depth(), r.height(), r.nx, r.ny, (int)r.colors.size());
            label(dl, ImVec2(pos.x + 18 * ui, pos.y + size.y - 32 * ui), b);
        }
    }

    // ------------------------------------------------------------ panels

    bool toggle(const char* t, bool on, ImVec2 size = ImVec2(0, 0)) {
        if (on) {
            ImGui::PushStyleColor(ImGuiCol_Button, ACCENT4);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1, .58f, .44f, 1));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ACCENT4);
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(.08f, .07f, .07f, 1));
        }
        bool r = ImGui::Button(t, size);
        if (on) ImGui::PopStyleColor(4);
        return r;
    }
    void rowLabel(const char* t, const char* tip) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(t);
        if (tip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
        ImGui::SameLine(146 * ui);
        ImGui::SetNextItemWidth(-1);
    }

    void param(int p) {
        const ParamDef& d = kParams[p];
        if (!d.show(s)) return;
        float& v = s.v[p];
        float def = defaultsFor(longSide()).v[p];
        ImGui::PushID(p);
        bool reset = false;
        auto after = [&] {
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("Right-click to reset, Ctrl+click to type");
            reset = ImGui::IsItemClicked(ImGuiMouseButton_Right);
        };
        switch (d.kind) {
            case PK::Toggle: { bool b = v > 0.5f; if (ImGui::Checkbox(d.label, &b)) v = b; if (d.tip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", d.tip); break; }
            case PK::Choice: {
                int n = 0; size_t chars = 0;
                for (const char* q = d.options; *q; q += strlen(q) + 1) { n++; chars += strlen(q); }
                rowLabel(d.label, d.tip);
                if (n <= 3 && chars <= 24) {
                    float w = (ImGui::GetContentRegionAvail().x - 4 * ui * (n - 1)) / n;
                    int k = 0;
                    for (const char* q = d.options; *q; q += strlen(q) + 1, k++) { if (k) ImGui::SameLine(0, 4 * ui); if (toggle(q, (int)v == k, ImVec2(w, 0))) v = (float)k; }
                } else {
                    int x = (int)v;
                    if (ImGui::Combo("##v", &x, d.options, 24)) {
                        if (p == P_WORK) { int L = longSide(); v = (float)x; rescale(s, L, longSide()); s.v[P_WORK] = (float)x; }
                        else v = (float)x;
                    }
                }
                break; }
            case PK::Int: case PK::Px: {
                rowLabel(d.label, d.tip);
                int x = (int)v; float hi = paramMax(p, longSide());
                if (ImGui::SliderInt("##v", &x, (int)d.lo, (int)hi, d.kind == PK::Px ? "%d px" : "%d", ImGuiSliderFlags_AlwaysClamp | (hi > 60 ? ImGuiSliderFlags_Logarithmic : 0))) v = (float)x;
                after(); break; }
            case PK::Angle: rowLabel(d.label, d.tip); ImGui::SliderFloat("##v", &v, d.lo, d.hi, "%.0f deg", ImGuiSliderFlags_AlwaysClamp); after(); break;
            case PK::Float: rowLabel(d.label, d.tip); ImGui::SliderFloat("##v", &v, d.lo, d.hi, d.hi >= 20 ? "%.1f" : "%.2f", ImGuiSliderFlags_AlwaysClamp); after(); break;
        }
        if (reset) v = def;
        ImGui::PopID();
    }

    void swatches(const std::vector<uint32_t>& c, float w, float h) {
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        for (size_t i = 0; i < c.size(); i++) dl->AddRectFilled(ImVec2(p.x + w * i / c.size(), p.y), ImVec2(p.x + w * (i + 1) / c.size(), p.y + h), IM_COL32(c[i] >> 16 & 255, c[i] >> 8 & 255, c[i] & 255, 255));
        ImGui::Dummy(ImVec2(w, h));
    }

    void colorSection() {
        param(P_CMODE);
        int mode = s.i(P_CMODE);
        if (mode == C_PALETTE) {
            param(P_PALETTE);
            swatches(rampColors(s), ImGui::GetContentRegionAvail().x, 16 * ui);
        } else if (mode != C_RGB) {
            int kill = -1;
            for (size_t i = 0; i < s.colors.size(); i++) {
                ImGui::PushID((int)i);
                rowLabel(("Color " + std::to_string(i + 1)).c_str(), nullptr);
                uint32_t c = s.colors[i];
                float f[3] = {(c >> 16 & 255) / 255.f, (c >> 8 & 255) / 255.f, (c & 255) / 255.f};
                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - (s.colors.size() > 2 ? 32 * ui : 0));
                if (ImGui::ColorEdit3("##c", f, ImGuiColorEditFlags_DisplayHex)) s.colors[i] = (uint32_t)std::lround(f[0] * 255) << 16 | (uint32_t)std::lround(f[1] * 255) << 8 | (uint32_t)std::lround(f[2] * 255);
                if (s.colors.size() > 2) { ImGui::SameLine(0, 4 * ui); if (ImGui::Button("x", ImVec2(-1, 0))) kill = (int)i; }
                ImGui::PopID();
            }
            if (kill >= 0) s.colors.erase(s.colors.begin() + kill);
            if (s.colors.size() < 8 && ImGui::Button("Add color", ImVec2(-1, 0))) s.colors.push_back(0xFFFFFF);
        }
        for (int p : {(int)P_LEVELS, (int)P_RGBLEVELS, (int)P_MATCH, (int)P_FLIP}) param(p);
        if (shown.out.flat && !shown.out.flat->used.empty()) {
            ImGui::Spacing();
            ImGui::TextDisabled(s.skip.empty() ? "Click a color to leave it out" : "Crossed colors are left out everywhere");
            const auto& used = shown.out.flat->used;
            float q = 24 * ui, right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
            for (size_t i = 0; i < used.size() && i < 32; i++) {
                ImGui::PushID((int)i + 100);
                uint32_t c = used[i];
                auto it = std::find(s.skip.begin(), s.skip.end(), c);
                bool off = it != s.skip.end();
                if (i && ImGui::GetItemRectMax().x + q + 5 * ui < right) ImGui::SameLine(0, 5 * ui);
                if (ImGui::ColorButton("##u", ImVec4((c >> 16 & 255) / 255.f, (c >> 8 & 255) / 255.f, (c & 255) / 255.f, 1), ImGuiColorEditFlags_NoTooltip, ImVec2(q, q))) {
                    if (off) s.skip.erase(it); else s.skip.push_back(c);
                }
                if (off) {
                    ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
                    ImDrawList* dl = ImGui::GetWindowDrawList();
                    dl->AddLine(a, b, IM_COL32(0, 0, 0, 255), 4); dl->AddLine(a, b, IM_COL32(255, 255, 255, 255), 2);
                }
                ImGui::PopID();
            }
        }
    }

    bool section(const char* name, bool open) {
        ImGui::Spacing();
        return ImGui::CollapsingHeader(name, open ? ImGuiTreeNodeFlags_DefaultOpen : 0);
    }

    void sidePanel(ImVec2 pos, ImVec2 size) {
        ImGui::SetNextWindowPos(pos);
        ImGui::SetNextWindowSize(size);
        ImGui::Begin("panel", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus);
        ImGui::BeginDisabled(!src);
        if (ImGui::Button((presetName.empty() ? std::string("Presets") : "Preset: " + presetName).append("###pre").c_str(), ImVec2(-1, 0))) ImGui::OpenPopup("presets");
        if (ImGui::BeginPopup("presets")) { presetMenu(); ImGui::EndPopup(); }

        if (section("Dither", true)) {
            for (int p = 0; p < P_COUNT; p++) {
                if (kParams[p].section != S_DITHER) continue;
                param(p);
                if (p == P_CHARSIZE && s.i(P_ENGINE) == E_ASCII) {
                    char buf[128];
                    snprintf(buf, sizeof buf, "%s", s.chars.c_str());
                    rowLabel("Characters", "Densest first, lightest last. End with a space to leave the darkest parts empty.");
                    if (ImGui::InputText("##chars", buf, sizeof buf)) {
                        std::string c;
                        for (char* q = buf; *q; q++) if (*q >= 32 && *q < 127) c += *q;
                        if (!c.empty()) s.chars = c;
                    }
                }
            }
        }
        if (section("Colors", true)) colorSection();
        if (section("Image", true)) for (int p = 0; p < P_COUNT; p++) if (kParams[p].section == S_IMAGE) param(p);
        if (section("Screen effects", false)) {
            // Each effect is a checkbox; its sliders are the parameters that follow it.
            for (int p = 0; p < P_COUNT; p++) {
                if (kParams[p].section != S_SCREEN) continue;
                bool head = p == P_SCAN || p == P_CURVE || p == P_FRINGE || p == P_MOD || p == P_GLOW || p == P_NOISE;
                if (!head) ImGui::Indent(12 * ui);
                param(p);
                if (!head) ImGui::Unindent(12 * ui);
            }
        }
        if (section("3D relief", false)) reliefSection();
        if (section("Export", true)) exportSection();
        ImGui::EndDisabled();
        ImGui::End();
    }

    void reliefSection() {
        for (int p = 0; p < P_COUNT; p++) if (kParams[p].section == S_RELIEF) param(p);
        static const float beds[][2] = {{0, 0}, {180, 180}, {220, 220}, {250, 210}, {256, 256}};
        const float* bed = beds[std::clamp(s.i(P_BED), 0, 4)];
        const auto& f = shown.out.flat;
        if (!f) return;
        int L = std::max(f->gw, f->gh), n = std::min(s.i(P_DETAIL), L);
        float nx = std::max(1.f, std::round((float)f->gw * n / L)), ny = std::max(1.f, std::round((float)f->gh * n / L));
        float w = nx * s[P_CELLMM], d = ny * s[P_CELLMM];
        ImGui::Text("Print is %.0f x %.0f mm", w, d);
        if (bed[0] > 0) {
            bool fits = (w <= bed[0] && d <= bed[1]) || (w <= bed[1] && d <= bed[0]);
            if (!fits) ImGui::TextColored(ACCENT4, "Too large for this bed");
            if (ImGui::Button("Fit to bed", ImVec2(-1, 0))) {
                float a = bed[0] - 6, b = bed[1] - 6;       // leave a margin for the skirt
                float c = std::max(std::min(a / nx, b / ny), std::min(b / nx, a / ny));
                s[P_CELLMM] = std::clamp(std::floor(c * 100) / 100, kParams[P_CELLMM].lo, kParams[P_CELLMM].hi);
            }
        }
        if (!solid && ImGui::Button("Show in 3D", ImVec2(-1, 0))) solid = true;
    }

    void exportSection() {
        rowLabel("Picture size", "Enlarges PNG, JPG, BMP and TGA by whole steps, keeping cells sharp");
        const char* names[] = {"1x", "2x", "3x", "4x"};
        float w4 = (ImGui::GetContentRegionAvail().x - 12 * ui) / 4;
        for (int i = 0; i < 4; i++) { if (i) ImGui::SameLine(0, 4 * ui); if (toggle(names[i], exportScale == i + 1, ImVec2(w4, 0))) exportScale = i + 1; }
        ImGui::Checkbox("STL: one file per color", &splitStl);
        const char* fm[] = {"PNG", "SVG", "STL", "OBJ", "3MF"};
        const char* ext[] = {".png", ".svg", ".stl", ".obj", ".3mf"};
        const char* tips[] = {"The picture as shown, with screen effects", "Vector rectangles, one path per color, without screen effects",
                              "3D relief for any slicer, without color", "3D relief with a color file beside it", "3D relief with colors painted on"};
        float w5 = (ImGui::GetContentRegionAvail().x - 16 * ui) / 5;
        for (int i = 0; i < 5; i++) {
            if (i) ImGui::SameLine(0, 4 * ui);
            if (ImGui::Button(fm[i], ImVec2(w5, 0))) askExport(ext[i]);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", tips[i]);
        }
    }

    void presetMenu() {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        for (auto& p : kPresets) {
            Settings t; applyText(t, p.text, 1000);
            swatches(rampColors(t).size() > 16 ? std::vector<uint32_t>{0xFF0000, 0x00FF00, 0x0000FF} : rampColors(t), 44 * ui, ImGui::GetTextLineHeight());
            ImGui::SameLine();
            if (ImGui::MenuItem(p.name)) usePreset(p.text, p.name);
        }
        if (!mine.empty()) {
            ImGui::SeparatorText("Yours");
            for (auto& f : mine) if (ImGui::MenuItem(f.stem().u8string().c_str())) loadPresetFile(f);
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Save as preset...")) askSavePreset();
        if (ImGui::MenuItem("Load from file...")) files.open(FileDialog::OpenPreset, "");
    }
    void askSavePreset() { imageDir = files.dir; files.dir = presetDir; files.open(FileDialog::SavePreset, "my look.dither"); }
    fs::path imageDir;
    void askExport(const char* ext) { files.open(FileDialog::Export, srcPath.stem().u8string() + "_dither" + ext); }
    void askQuit() { if (src && s != exported) quitAsk = true; else quit = true; }

    void exportTo(const fs::path& p) {
        finishWork();
        if (!shown.out.img) return;
        std::string err;
        if (!exportFile(p, shown.out, s, exportScale, splitStl, err)) { say(err, true); return; }
        exported = s;
        say("Saved " + p.filename().u8string());
    }

    void toolbar(ImVec2 pos, ImVec2 size) {
        ImGui::SetNextWindowPos(pos);
        ImGui::SetNextWindowSize(size);
        ImGui::Begin("tools", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus);
        if (toggle("Picture", !solid)) solid = false;
        ImGui::SameLine(0, 4 * ui);
        if (toggle("3D relief", solid)) solid = true;
        ImGui::SameLine(0, 24 * ui);
        if (!solid) {
            if (toggle("Drag to tune", tune)) tune = true;
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("Drag sideways on the image for pattern size, up and down for cutoff (1)");
            ImGui::SameLine(0, 4 * ui);
            if (toggle("Pan", !tune)) tune = false;
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("Move the view (2). Middle-drag or Space works in either mode.");
            ImGui::SameLine(0, 24 * ui);
            if (ImGui::Button("Fit")) fit = true;
            ImGui::SameLine(0, 4 * ui);
            if (ImGui::Button("1:1")) actualSize();
        } else {
            if (ImGui::Button("From above")) { view = View3D(); view.yaw = 0; view.pitch = 1.5708f; }
            ImGui::SameLine(0, 4 * ui);
            if (ImGui::Button("Angled")) view = View3D();
            ImGui::SameLine(0, 12 * ui);
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("Drag to turn, right-drag to move, wheel to zoom");
        }
        ImGui::End();
    }
    void actualSize() {
        if (!shown.out.img) return;
        fit = false; zoom = 1;
        pan = ImVec2(std::floor((canvasSize.x - shown.out.img->w) / 2), std::floor((canvasSize.y - shown.out.img->h) / 2));
    }

    void menuBar() {
        if (!ImGui::BeginMainMenuBar()) return;
        if (ImGui::BeginMenu("File")) {
            if (ImGui::MenuItem("Open image...", "Ctrl+O")) files.open(FileDialog::OpenImage, "");
            if (ImGui::MenuItem("Export...", "Ctrl+S", false, !!src)) askExport(".png");
            ImGui::Separator();
            if (ImGui::MenuItem("Quit", "Ctrl+Q")) askQuit();
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Edit")) {
            if (ImGui::MenuItem("Undo", "Ctrl+Z", false, !undo.empty())) step(undo, redo);
            if (ImGui::MenuItem("Redo", "Ctrl+Y", false, !redo.empty())) step(redo, undo);
            ImGui::Separator();
            if (ImGui::MenuItem("Reset everything", nullptr, false, !!src)) { s = defaultsFor(std::max(src->w, src->h)); presetName.clear(); }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Presets", !!src)) { presetMenu(); ImGui::EndMenu(); }
        if (ImGui::BeginMenu("View")) {
            if (ImGui::MenuItem("Fit to window", "F")) fit = true;
            if (ImGui::MenuItem("Actual size", "A", false, !!src)) actualSize();
            if (ImGui::MenuItem("3D relief", "R", solid, !!src)) solid = !solid;
            ImGui::MenuItem("Show original (hold O)", nullptr, false, false);
            ImGui::Separator();
            if (ImGui::MenuItem("Larger interface", "Ctrl++")) wantScale = ui * 1.15f;
            if (ImGui::MenuItem("Smaller interface", "Ctrl+-")) wantScale = ui / 1.15f;
            ImGui::EndMenu();
        }
        ImGui::EndMainMenuBar();
    }

    void keys() {
        ImGuiIO& io = ImGui::GetIO();
        holdOrig = false;
        if (io.WantTextInput || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup)) return;
        auto hit = [](ImGuiKey k, bool rep = false) { return ImGui::IsKeyPressed(k, rep); };
        if (io.KeyCtrl) {
            if (hit(ImGuiKey_O)) files.open(FileDialog::OpenImage, "");
            if (hit(ImGuiKey_S) && src) askExport(".png");
            if (hit(ImGuiKey_Q)) askQuit();
            if (!dragging && hit(ImGuiKey_Z, true)) { if (io.KeyShift) step(redo, undo); else step(undo, redo); }
            if (!dragging && hit(ImGuiKey_Y, true)) step(redo, undo);
            if (hit(ImGuiKey_Equal) || hit(ImGuiKey_KeypadAdd)) wantScale = ui * 1.15f;
            if (hit(ImGuiKey_Minus) || hit(ImGuiKey_KeypadSubtract)) wantScale = ui / 1.15f;
            return;
        }
        if (!src) return;
        if (hit(ImGuiKey_1)) tune = true;
        if (hit(ImGuiKey_2)) tune = false;
        if (hit(ImGuiKey_F)) fit = true;
        if (hit(ImGuiKey_A)) actualSize();
        if (hit(ImGuiKey_R) && !dragging) solid = !solid;
        holdOrig = ImGui::IsKeyDown(ImGuiKey_O) && !solid;
    }

    void setScale(float k) {
        ui = std::clamp(k, 0.7f, 3.f);
        ImGui::GetStyle() = ImGuiStyle();
        ImGuiStyle& y = ImGui::GetStyle();
        ImGui::StyleColorsDark();
        y.WindowBorderSize = 0; y.WindowRounding = 0; y.FrameRounding = 2; y.GrabRounding = 2; y.PopupRounding = 3;
        y.WindowPadding = ImVec2(12, 10); y.FramePadding = ImVec2(8, 4); y.ItemSpacing = ImVec2(8, 6); y.GrabMinSize = 10;
        auto c = [&](int i, int r, int g, int b, int a = 255) { y.Colors[i] = ImColor(r, g, b, a); };
        c(ImGuiCol_WindowBg, 28, 27, 31); c(ImGuiCol_PopupBg, 36, 35, 40); c(ImGuiCol_MenuBarBg, 28, 27, 31);
        c(ImGuiCol_Text, 234, 232, 230); c(ImGuiCol_TextDisabled, 154, 151, 156);
        c(ImGuiCol_FrameBg, 46, 45, 51); c(ImGuiCol_FrameBgHovered, 58, 56, 64); c(ImGuiCol_FrameBgActive, 64, 62, 71);
        c(ImGuiCol_Button, 54, 52, 60); c(ImGuiCol_ButtonHovered, 70, 68, 78); c(ImGuiCol_ButtonActive, 84, 81, 93);
        c(ImGuiCol_Header, 40, 39, 45); c(ImGuiCol_HeaderHovered, 56, 54, 62); c(ImGuiCol_HeaderActive, 66, 64, 73);
        c(ImGuiCol_SliderGrab, 142, 78, 60); c(ImGuiCol_SliderGrabActive, 190, 96, 70); c(ImGuiCol_CheckMark, 255, 122, 84);
        c(ImGuiCol_Separator, 60, 58, 66); c(ImGuiCol_TitleBgActive, 36, 35, 40); c(ImGuiCol_NavCursor, 255, 122, 84);
        c(ImGuiCol_TextSelectedBg, 130, 66, 48); c(ImGuiCol_ModalWindowDimBg, 0, 0, 0, 130); c(ImGuiCol_ResizeGrip, 60, 58, 66);
        y.ScaleAllSizes(ui);
        ImGuiIO& io = ImGui::GetIO();
        io.Fonts->Clear();
        io.Fonts->AddFontFromMemoryCompressedBase85TTF(Karla_compressed_data_base85, std::floor(16 * ui));
        ImGui_ImplSDLRenderer2_DestroyFontsTexture();
        ImGui_ImplSDLRenderer2_CreateFontsTexture();
    }

    void frame() {
        ImVec2 d = ImGui::GetIO().DisplaySize;
        keys();
        menuBar();
        float top = ImGui::GetFrameHeight(), side = std::min(350 * ui, d.x * 0.5f);
        float bar = ImGui::GetFrameHeight() + 2 * ImGui::GetStyle().WindowPadding.y, foot = ImGui::GetTextLineHeight() + 10 * ui;
        toolbar(ImVec2(0, top), ImVec2(d.x - side, bar));
        canvasSize = ImVec2(std::max(50.f, d.x - side), std::max(50.f, d.y - top - bar - foot));
        canvas(ImVec2(0, top + bar), canvasSize);
        sidePanel(ImVec2(d.x - side, top), ImVec2(side, d.y - top));
        ImGui::SetNextWindowPos(ImVec2(0, d.y - foot));
        ImGui::SetNextWindowSize(ImVec2(d.x - side, foot));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12 * ui, 5 * ui));
        ImGui::Begin("status", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs);
        if (src && shown.out.img) ImGui::TextDisabled("%s   %d x %d   zoom %.0f%%   %s", srcPath.filename().u8string().c_str(), shown.out.img->w, shown.out.img->h, zoom * 100,
                                worker.busy() ? "working..." : (std::to_string((int)std::lround(shown.ms)) + " ms").c_str());
        ImGui::End();
        ImGui::PopStyleVar();

        fs::path chosen;
        if (files.draw(chosen, ui)) {
            if (files.purpose == FileDialog::OpenImage) openImage(chosen);
            else if (files.purpose == FileDialog::Export) { exportPath = chosen; exportIn = 3; say("Exporting " + chosen.filename().u8string() + "..."); }
            else if (files.purpose == FileDialog::SavePreset) {
                std::ofstream f(chosen);
                f << settingsToText(s, longSide());
                f.close();
                say(f ? "Saved " + chosen.filename().u8string() : "Couldn't write that file", !f);
                if (f) presetName = chosen.stem().u8string();
                files.dir = imageDir;
                listMine();
            } else loadPresetFile(chosen);
        }
        if (quitAsk) { ImGui::OpenPopup("Quit?"); quitAsk = false; }
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        if (ImGui::BeginPopupModal("Quit?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted("The latest version of this image hasn't been exported.");
            ImGui::Spacing();
            if (ImGui::Button("Export...")) { ImGui::CloseCurrentPopup(); askExport(".png"); }
            ImGui::SameLine();
            if (ImGui::Button("Quit without exporting")) quit = true;
            ImGui::SameLine();
            if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        commit();
        pump();
        if (exportIn > 0 && --exportIn == 0) exportTo(exportPath);     // big meshes take seconds; the notice shows first
    }
    fs::path exportPath; int exportIn = 0;
};

// ---------------------------------------------------------------- entry points

static int batch(int argc, char** argv) {
    auto src = std::make_shared<Image>();
    std::string err;
    if (!loadImage(fs::u8path(argv[0]), *src, err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    fs::path out = fs::u8path(argv[1]);
    if (!canExport(out)) { fprintf(stderr, "Output must end in .png .jpg .bmp .tga .svg .stl .obj or .3mf\n"); return 1; }
    int L = std::max(src->w, src->h);
    std::string text;
    for (int i = 2; i < argc; i++) {        // preset names, preset files and key=value pairs, applied in order
        std::string a = argv[i];
        bool known = false;
        for (auto& p : kPresets) if (a == p.name) { text += std::string(p.text) + "\n"; known = true; }
        if (known) continue;
        std::ifstream f(fs::u8path(a));
        if (f) { text += std::string((std::istreambuf_iterator<char>(f)), {}) + "\n"; continue; }
        size_t eq = a.find('=');
        std::string k = a.substr(0, eq);
        for (auto& d : kParams) known |= k == d.key;
        if (eq == std::string::npos || !(known || k == "colors" || k == "skip" || k == "chars")) { fprintf(stderr, "Not a preset, file or setting: %s\n", a.c_str()); return 1; }
        text += a + "\n";
    }
    Settings probe;
    applyText(probe, text, 1000);           // the working size decides how lengths scale
    int W = workLongSide(probe, L);
    Settings s = defaultsFor(W);
    applyText(s, text, W);
    Renderer r;
    if (!exportFile(out, r.render(src, s), s, 1, false, err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    return 0;
}

int main(int argc, char** argv) {
    const char* file = nullptr;
    float scale = 0;
    initGlyphs();
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--batch" && i + 2 < argc) return batch(argc - i - 1, argv + i + 1);
        if (a == "--presets") { for (auto& p : kPresets) printf("%s\n", p.name); return 0; }
        if (a == "--settings") {
            for (auto& d : kParams) {
                printf("%-14s %g..%g  default %g  %s\n", d.key, d.lo, d.kind == PK::Choice ? paramMax((int)(&d - kParams), 1000) - 1 : d.hi, d.def, d.label);
                int k = 0;
                if (d.options) for (const char* q = d.options; *q; q += strlen(q) + 1) printf("%18d = %s\n", k++, q);
            }
            return 0;
        }
        if (a == "--scale" && i + 1 < argc) { scale = (float)atof(argv[++i]); continue; }
        if (a[0] == '-') {
            printf("ditherbench [--scale 1.5] [image]\n"
                   "ditherbench --batch INPUT OUTPUT [preset name | file.dither | setting=value]...\n"
                   "            OUTPUT may be .png .jpg .bmp .tga .svg .stl .obj or .3mf\n"
                   "ditherbench --presets      list the built-in presets\n"
                   "ditherbench --settings     list every setting with its range\n");
            return a == "--help" || a == "-h" ? 0 : 1;
        }
        file = argv[i];
    }
    SDL_SetHint(SDL_HINT_IME_SHOW_UI, "1");
    if (SDL_Init(SDL_INIT_VIDEO) != 0) { fprintf(stderr, "SDL couldn't start: %s\n", SDL_GetError()); return 1; }
    g_wake = SDL_RegisterEvents(1);
    {
        App app;
        app.win = SDL_CreateWindow("DitherBench", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1280, 820, SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
        if (app.win) app.ren = SDL_CreateRenderer(app.win, -1, SDL_RENDERER_PRESENTVSYNC);
        if (!app.win || !app.ren) { fprintf(stderr, "Couldn't open a window: %s\n", SDL_GetError()); return 1; }
        SDL_SetWindowMinimumSize(app.win, 760, 480);
        SDL_RendererInfo info;
        if (SDL_GetRendererInfo(app.ren, &info) == 0 && info.max_texture_width > 0) app.maxTex = std::min(info.max_texture_width, 16384);
        if (char* p = SDL_GetPrefPath("", "ditherbench")) { app.presetDir = fs::u8path(p); SDL_free(p); }
        app.listMine();

        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        ImGui_ImplSDL2_InitForSDLRenderer(app.win, app.ren);
        ImGui_ImplSDLRenderer2_Init(app.ren);
        if (scale <= 0) {
            float dpi = 96;
            if (SDL_GetDisplayDPI(SDL_GetWindowDisplayIndex(app.win), nullptr, &dpi, nullptr) != 0) dpi = 96;
            int ww, rw;
            SDL_GetWindowSize(app.win, &ww, nullptr);
            SDL_GetRendererOutputSize(app.ren, &rw, nullptr);
            scale = rw > ww ? 1 : dpi > 130 ? std::min(dpi / 96, 2.5f) : 1;
        }
        app.setScale(scale);
        if (file) app.openImage(fs::u8path(file));

        int hot = 4;                    // frames left to draw before sleeping
        while (!app.quit) {
            SDL_Event ev;
            bool got = hot > 0 ? SDL_PollEvent(&ev) : SDL_WaitEventTimeout(&ev, 400);
            if (got || hot <= 0) hot = std::max(hot, got ? 4 : 1);
            while (got) {
                ImGui_ImplSDL2_ProcessEvent(&ev);
                if (ev.type == SDL_QUIT) app.askQuit();
                if (ev.type == SDL_DROPFILE) { app.openImage(fs::u8path(ev.drop.file)); SDL_free(ev.drop.file); }
                got = SDL_PollEvent(&ev);
            }
            if (app.wantScale > 0) { app.setScale(app.wantScale); app.wantScale = 0; hot = 4; }
            ImGui_ImplSDLRenderer2_NewFrame();
            ImGui_ImplSDL2_NewFrame();
            ImGui::NewFrame();
            app.frame();
            ImGui::Render();
            SDL_RenderSetScale(app.ren, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
            SDL_SetRenderDrawColor(app.ren, 15, 15, 18, 255);
            SDL_RenderClear(app.ren);
            ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), app.ren);
            SDL_RenderPresent(app.ren);
            if (app.exportIn > 0) hot = 4; else hot--;
        }
        app.worker.wait();
        ImGui_ImplSDLRenderer2_Shutdown();
        ImGui_ImplSDL2_Shutdown();
        ImGui::DestroyContext();
        SDL_DestroyRenderer(app.ren);
        SDL_DestroyWindow(app.win);
    }
    SDL_Quit();
    return 0;
}
