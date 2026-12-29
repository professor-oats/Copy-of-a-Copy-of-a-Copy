// GlitchBench - window, canvas tools and panels.
#include "engine.hpp"
#include "font_droid.h"
#include "font_karla.h"
#include "imgui.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_sdlrenderer2.h"
#include <SDL.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <fstream>
#include <iterator>
#include <random>

namespace fs = std::filesystem;

static const ImU32 ACCENT = IM_COL32(255, 206, 61, 255);
static const ImVec4 ACCENT4(1.0f, 0.81f, 0.24f, 1.0f);

enum Tool { T_DRAG, T_THRESH, T_PAINT, T_BOX, T_PAN, T_COUNT };
static const char* const TOOL_NAMES[] = {"Drag effect", "Threshold", "Area brush", "Area box", "Pan"};

// ---------------------------------------------------------------- file browser

struct FileDialog {
    enum Purpose { OpenImage, ExportImage, OpenPreset, SavePreset } purpose = OpenImage;
    bool wantOpen = false, confirm = false;
    fs::path dir;
    char name[512] = "";
    std::string error;
    struct Entry { std::string name; bool isDir; };
    std::vector<Entry> list;

    bool saving() const { return purpose == ExportImage || purpose == SavePreset; }
    const char* title() const {
        return purpose == OpenImage ? "Open image###files" : purpose == ExportImage ? "Export image###files"
             : purpose == OpenPreset ? "Load preset###files" : "Save preset###files";
    }
    void open(Purpose p, const std::string& suggested) {
        purpose = p; wantOpen = true; confirm = false; error.clear();
        snprintf(name, sizeof name, "%s", suggested.c_str());
        std::error_code ec;
        if (dir.empty() || !fs::is_directory(dir, ec)) dir = fs::current_path(ec);
        refresh();
    }
    void refresh() {
        list.clear();
        std::error_code ec;
        for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
            std::string n = it->path().filename().u8string();
            if (n.empty() || n[0] == '.') continue;
            std::error_code e2;
            bool d = it->is_directory(e2);
            std::string x = it->path().extension().u8string();
            for (char& c : x) c = (char)tolower((unsigned char)c);
            bool preset = purpose == OpenPreset || purpose == SavePreset;
            static const char* const img[] = {".png", ".jpg", ".jpeg", ".jfif", ".webp", ".avif", ".bmp", ".tga", ".gif", ".psd", ".hdr", ".pnm", ".ppm"};
            bool ok = preset ? x == ".glitch" : std::any_of(std::begin(img), std::end(img), [&](const char* i) { return x == i; });
            if (d || ok) list.push_back({n, d});
        }
        std::sort(list.begin(), list.end(), [](const Entry& a, const Entry& b) { return a.isDir != b.isDir ? a.isDir : a.name < b.name; });
    }
    // Returns true when a file has been chosen.
    bool draw(fs::path& chosen, float scale) {
        if (wantOpen) { ImGui::OpenPopup("###files"); wantOpen = false; }
        ImGui::SetNextWindowSize(ImVec2(620 * scale, 480 * scale), ImGuiCond_Appearing);
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        bool open = true, done = false;
        if (!ImGui::BeginPopupModal(title(), &open)) return false;
        if (ImGui::Button("Up") && dir.has_parent_path()) { dir = dir.parent_path(); refresh(); }
        ImGui::SameLine();
        if (ImGui::Button("Home")) if (const char* h = SDL_getenv("HOME") ? SDL_getenv("HOME") : SDL_getenv("USERPROFILE")) { dir = fs::u8path(h); refresh(); }
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(dir.u8string().c_str());

        float foot = ImGui::GetFrameHeightWithSpacing() * 2 + ImGui::GetTextLineHeightWithSpacing();
        ImGui::BeginChild("list", ImVec2(0, -foot), ImGuiChildFlags_Borders);
        fs::path enter;
        if (list.empty()) ImGui::TextDisabled("Nothing to show in this folder.");
        for (auto& e : list) {
            std::string label = e.isDir ? e.name + "/" : e.name;
            if (e.isDir) ImGui::PushStyleColor(ImGuiCol_Text, ACCENT4);
            if (ImGui::Selectable(label.c_str(), e.name == name, ImGuiSelectableFlags_AllowDoubleClick | ImGuiSelectableFlags_NoAutoClosePopups)) {
                bool dbl = ImGui::IsMouseDoubleClicked(0);
                if (e.isDir) { if (dbl) enter = dir / fs::u8path(e.name); }
                else { snprintf(name, sizeof name, "%s", e.name.c_str()); confirm = false; if (dbl && !saving()) done = true; }
            }
            if (e.isDir) ImGui::PopStyleColor();
        }
        ImGui::EndChild();
        if (!enter.empty()) { dir = enter; refresh(); }

        ImGui::SetNextItemWidth(-1);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        if (ImGui::InputTextWithHint("##name", saving() ? "File name" : "File name or full path", name, sizeof name, ImGuiInputTextFlags_EnterReturnsTrue)) done = true;
        else if (!ImGui::IsItemActive() && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))) done = true;
        if (ImGui::IsItemEdited()) { confirm = false; error.clear(); }
        if (!error.empty()) ImGui::TextColored(ImVec4(1, .45f, .4f, 1), "%s", error.c_str());
        else if (confirm) ImGui::TextColored(ACCENT4, "That file exists. Press Replace to overwrite it.");
        else ImGui::TextDisabled("%s", purpose == ExportImage ? "Type .png, .jpg, .bmp or .tga to pick the format." : purpose == SavePreset ? "Saves effects and settings. Brush strokes, areas and hand warps are not included." : "Double-click to open.");
        if (ImGui::Button(confirm ? "Replace" : saving() ? "Save" : "Open", ImVec2(110 * scale, 0))) done = true;
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(110 * scale, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();

        bool result = false;
        if (done && name[0]) {
            fs::path p = fs::u8path(name);
            if (p.is_relative()) p = dir / p;
            std::error_code ec;
            if (fs::is_directory(p, ec)) { dir = p; name[0] = 0; refresh(); }
            else {
                if (purpose == ExportImage && !p.has_extension()) p += ".png";
                if (purpose == SavePreset && p.extension() != ".glitch") p += ".glitch";
                if (purpose == ExportImage && !canSaveExtension(p)) error = "Use a .png, .jpg, .bmp or .tga file name.";
                else if (!saving() && !fs::exists(p, ec)) error = "No such file.";
                else if (saving() && !confirm && fs::exists(p, ec)) confirm = true;
                else { chosen = p; result = true; ImGui::CloseCurrentPopup(); }
            }
        }
        ImGui::EndPopup();
        return result;
    }
};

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

struct State { std::vector<Effect> fx; int sel = -1; };

static bool sameState(const State& a, const State& b) {
    if (a.fx.size() != b.fx.size()) return false;
    for (size_t i = 0; i < a.fx.size(); i++) if (a.fx[i].rev != b.fx[i].rev) return false;
    return true;
}

static Uint32 g_wake;

struct App {
    SDL_Window* win = nullptr;
    SDL_Renderer* ren = nullptr;
    float ui = 1;
    int maxTex = 16384;
    bool quit = false, quitAsk = false;

    ImagePtr src;
    fs::path srcPath;
    State st, committed;
    std::deque<State> undo, redo;
    std::vector<uint64_t> exported;             // revs at last export

    Engine engine{[] { SDL_Event e; SDL_zero(e); e.type = g_wake; SDL_PushEvent(&e); }};
    Result shown;
    std::vector<uint64_t> submitted;
    SDL_Texture *tex = nullptr, *orig = nullptr, *over = nullptr;
    int texW = 0, texH = 0;

    float zoom = 1;
    ImVec2 pan{0, 0};
    bool fit = true;
    int tool = T_DRAG;
    float brush = 60, brushSoft = 0.5f, brushPower = 1, brushMax = 500;
    bool showSel = false, selHot = false, holdOrig = false;
    bool dragging = false;
    int dragButton = 0;
    ImVec2 dragStart, dragLast;
    Effect before;                              // selected effect when the drag began
    FileDialog files;
    std::string message;
    double messageUntil = 0;
    bool messageBad = false;

    void say(const std::string& s, bool bad = false) { message = s; messageBad = bad; messageUntil = ImGui::GetTime() + (bad ? 8 : 4); }
    int longSide() const { return src ? std::max(src->w, src->h) : 1000; }
    Effect* cur() { return st.sel >= 0 && st.sel < (int)st.fx.size() ? &st.fx[st.sel] : nullptr; }
    std::vector<uint64_t> revs() const { std::vector<uint64_t> r; for (auto& e : st.fx) r.push_back(e.rev); return r; }

    SDL_Texture* upload(SDL_Texture* old, const Image& im) {
        // Images larger than the GPU allows are shown reduced; processing and export stay full size.
        int k = std::max(1, (std::max(im.w, im.h) + maxTex - 1) / maxTex);
        int w = std::max(1, im.w / k), h = std::max(1, im.h / k), ow = 0, oh = 0;
        if (old) SDL_QueryTexture(old, nullptr, nullptr, &ow, &oh);
        if (ow != w || oh != h) {
            if (old) SDL_DestroyTexture(old);
            old = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
            if (!old) { say(std::string("Couldn't show the image: ") + SDL_GetError(), true); return nullptr; }
            SDL_SetTextureBlendMode(old, SDL_BLENDMODE_BLEND);
        }
        if (k == 1) SDL_UpdateTexture(old, nullptr, im.p.data(), im.w * 4);
        else {
            Image s(w, h);
            for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) s.row(y)[x] = im.row(y * k)[x * k];
            SDL_UpdateTexture(old, nullptr, s.p.data(), w * 4);
        }
        return old;
    }

    void openImage(const fs::path& p) {
        auto im = std::make_shared<Image>();
        std::string err;
        if (!loadImage(p, *im, err)) { say(err, true); return; }
        // Carry the current look over, rescaled to the new size. Painted areas belong to the old picture.
        std::string look = stackToText(st.fx, longSide());
        bool hadLook = !st.fx.empty();
        src = im; srcPath = p;
        files.dir = fs::absolute(p).parent_path();
        st.fx = hadLook ? stackFromText(look, longSide()) : std::vector<Effect>();
        st.sel = std::min(st.sel, (int)st.fx.size() - 1);
        committed = st; undo.clear(); redo.clear(); exported = revs(); submitted.clear();
        shown = Result{src, nullptr, 0, {}};
        hasEnd = false; picking = false;
        orig = upload(orig, *src);
        tex = upload(tex, *src);
        fit = true;
        brush = longSide() * 0.06f; brushMax = longSide() * 0.5f;
        SDL_SetWindowTitle(win, (p.filename().u8string() + " - GlitchBench").c_str());
        say(p.filename().u8string() + "  " + std::to_string(im->w) + " x " + std::to_string(im->h));
    }

    void exportImage(const fs::path& p) {
        pump();
        engine.wait();
        Result r;
        if (engine.take(r)) show(r);
        std::string err;
        if (!saveImage(p, *shown.img, err)) { say(err, true); return; }
        exported = revs();
        say("Saved " + p.filename().u8string());
    }

    void fitToPicture(Effect& e, bool shorten) {
        if (!src || !fitSort(e, shown.img ? *shown.img : *src)) return;
        if (shorten) { put(e, "length", longSide() * 0.15f); e.touch(); }
    }

    void applyPreset(const std::string& text, const char* name, bool builtIn = false) {
        st.fx = stackFromText(text, longSide());
        if (builtIn && src) centerOnSubject(st.fx, *src);
        shown = Result{src, nullptr, 0, {}};
        if (st.fx.size() == 1) fitToPicture(st.fx[0], true);
        st.sel = (int)st.fx.size() - 1;
        for (int i = 0; i < (int)st.fx.size(); i++) if (st.fx[i].type != FX_ADJUST && st.fx[i].type != FX_CRT && st.fx[i].type != FX_STATIC && st.fx[i].type != FX_HALFTONE) { st.sel = i; break; }
        if (st.fx.empty()) say("No effects found in that preset", true); else say(name);
    }

    void addEffect(int type) {
        int at = st.sel >= 0 ? st.sel + 1 : (int)st.fx.size();
        st.fx.insert(st.fx.begin() + at, makeEffect(type, longSide()));
        st.sel = at;
        fitToPicture(st.fx[at], true);
        if (type == FX_WARP || type == FX_PAINT) tool = T_DRAG;
        say(effectDef(type).dragHelp);
    }

    void show(const Result& r) {
        shown = r;
        tex = upload(tex, *r.img);
        if (r.overlay) {
            Image o(r.img->w, r.img->h);
            for (size_t i = 0; i < o.p.size(); i++) o.p[i] = Px{255, 206, 61, (uint8_t)((*r.overlay)[i] * 3 / 5)};
            over = upload(over, o);
        }
    }

    // Send work to the engine when something changed, and pick up finished work.
    void pump() {
        if (!src) return;
        std::vector<uint64_t> want = revs();
        int ov = (showSel || selHot) && cur() ? st.sel : -1;
        want.push_back((uint64_t)(ov + 1));
        if (want != submitted) { engine.submit(Job{src, st.fx, ov}); submitted = want; }
        Result r;
        if (engine.take(r)) show(r);
    }

    void commit() {     // one undo step per finished gesture
        if (ImGui::IsAnyItemActive() || dragging || ImGui::IsAnyMouseDown() || sameState(st, committed)) return;
        undo.push_back(committed);
        if (undo.size() > 100) undo.pop_front();
        redo.clear();
        committed = st;
    }
    void step(std::deque<State>& from, std::deque<State>& to) {
        if (from.empty()) return;
        to.push_back(st);
        State now = std::move(st);
        st = committed = from.back();
        from.pop_back();
        // Undo takes back strokes, not the brush in your hand.
        Effect* held = now.sel >= 0 && now.sel < (int)now.fx.size() && now.fx[now.sel].type == FX_PAINT ? &now.fx[now.sel] : nullptr;
        if (held) for (auto* s : {&st, &committed}) for (auto& e : s->fx) if (e.type == FX_PAINT) e.v = held->v;
        hasEnd = false;
    }

    void swapPalettes() {
        int n = 0;
        for (auto& e : st.fx) {
            const char* k = e.type == FX_HALFTONE ? "plates" : e.type == FX_PAINT ? "colors" : "palette";
            int i = e.index(k);
            if (i < 0) continue;
            int base = e.type == FX_HALFTONE ? 1 : e.type == FX_PAINT ? BC_RGB : 0, x = (int)e.v[i] - base;
            if (x == 0 || x == 1) { e.v[i] = (float)(base + 1 - x); e.touch(); n++; }
        }
        say(n ? "Swapped RGB and CMY" : "No effect here uses an RGB or CMY palette", n == 0);
    }

    // ------------------------------------------------------------ canvas

    Mask& editMask(Effect& e, uint8_t fill) {
        size_t n = src->p.size();
        if (!e.mask || e.mask->size() != n) e.mask = std::make_shared<Mask>(n, fill);
        else if (e.mask.use_count() > 1) e.mask = std::make_shared<Mask>(*e.mask);
        std::atomic_thread_fence(std::memory_order_acquire);
        return *e.mask;
    }

    void paintStroke(Effect& e, ImVec2 a, ImVec2 b, bool erase) {
        if (erase && !e.mask) editMask(e, 255);
        Mask& m = editMask(e, 0);
        float dist = std::hypot(b.x - a.x, b.y - a.y), R = std::max(0.6f, brush);
        int n = std::max(1, (int)(dist / std::max(1.f, R * 0.2f)));
        for (int k = 0; k <= n; k++) {
            float cx = a.x + (b.x - a.x) * k / n, cy = a.y + (b.y - a.y) * k / n;
            for (int y = std::max(0, (int)(cy - R)); y <= std::min(src->h - 1, (int)(cy + R)); y++)
                for (int x = std::max(0, (int)(cx - R)); x <= std::min(src->w - 1, (int)(cx + R)); x++) {
                    float r = std::hypot(x + 0.5f - cx, y + 0.5f - cy) / R;
                    if (r >= 1) continue;
                    float f = brushPower * (r < 1 - brushSoft ? 1 : (1 - r) / brushSoft);
                    uint8_t& q = m[(size_t)y * src->w + x];
                    if (erase) q = (uint8_t)std::min<int>(q, (int)(255 * (1 - f)));
                    else q = (uint8_t)std::max<int>(q, (int)(255 * f));
                }
        }
        e.touch();
    }

    void boxArea(Effect& e, ImVec2 a, ImVec2 b, bool add, bool erase) {
        int x0 = std::clamp((int)std::min(a.x, b.x), 0, src->w), x1 = std::clamp((int)std::ceil(std::max(a.x, b.x)), 0, src->w);
        int y0 = std::clamp((int)std::min(a.y, b.y), 0, src->h), y1 = std::clamp((int)std::ceil(std::max(a.y, b.y)), 0, src->h);
        if (x1 - x0 < 2 || y1 - y0 < 2) return;
        if (!add && !erase) e.mask.reset();
        Mask& m = editMask(e, erase ? 255 : 0);
        for (int y = y0; y < y1; y++) std::fill_n(m.begin() + (size_t)y * src->w + x0, x1 - x0, erase ? 0 : 255);
        e.touch();
    }

    void put(Effect& e, const char* key, float x) {
        int i = e.index(key);
        const ParamDef& d = effectDef(e.type).params[i];
        float hi = paramMax(d, longSide()), lo = d.lo < 0 && d.kind == PK::Px ? -hi : d.lo;
        if (d.kind != PK::Float && d.kind != PK::Angle) x = std::round(x);
        e.v[i] = std::clamp(x, lo, hi);
    }

    // What dragging on the picture does, per effect. dx, dy are image pixels since the drag began.
    void dragEffect(Effect& e, ImVec2 at, float dx, float dy, bool shift) {
        const Effect& b = before;
        float W = (float)src->w, H = (float)src->h, up = -dy;
        switch (e.type) {
            case FX_SORT: case FX_STREAK: case FX_DISPLACE: {
                float d = std::hypot(dx, dy);
                if (d < 4 / zoom) return;
                float a = std::atan2(dy, dx) * 57.29578f;
                if (a < 0) a += 360;
                float snap = std::round(a / 45) * 45;
                put(e, "angle", std::fabs(a - snap) < 4 ? std::fmod(snap, 360.f) : a);
                put(e, e.type == FX_DISPLACE ? "amount" : "length", d);
                break; }
            case FX_SPLIT:
                put(e, "x1", b.get("x1") + dx); put(e, "y1", b.get("y1") + dy);
                if (!shift) { put(e, "x3", b.get("x3") - dx); put(e, "y3", b.get("y3") - dy); }
                break;
            case FX_TONE:
                put(e, "s1", b.get("s1") + dx / W);
                if (b.get("bands") > 0.5f) put(e, "s2", b.get("s2") + up / H); else put(e, "blur", b.get("blur") + up / H);
                break;
            case FX_SLICE: put(e, "shift", b.get("shift") + dx); put(e, "height", b.get("height") + up); break;
            case FX_BARS: put(e, "length", b.get("length") + dx); put(e, "height", b.get("height") + up * 0.5f); break;
            case FX_BLOCKS: {
                put(e, "shift", b.get("shift") + dx); put(e, "h", b.get("h") + up * 0.25f);
                put(e, "w", b.get("w") * e.get("h") / std::max(1.f, b.get("h")));
                break; }
            case FX_WAVE: put(e, "amp", b.get("amp") + dx * 0.4f); put(e, "period", b.get("period") + up); break;
            case FX_SWIRL:
                if (shift) put(e, "radius", std::hypot(at.x - e.get("cx") * W, at.y - e.get("cy") * H));
                else { put(e, "cx", at.x / W); put(e, "cy", at.y / H); }
                break;
            case FX_MIRROR: case FX_KALEIDO: case FX_POLAR:
                if (shift && e.type == FX_POLAR) put(e, "radius", std::hypot(at.x - e.get("cx") * W, at.y - e.get("cy") * H));
                else if (shift) {
                    float a = std::atan2(at.y - b.get("cy") * H, at.x - b.get("cx") * W) * 57.29578f;
                    if (a < 0) a += 360;
                    float snap = std::round(a / 45) * 45;
                    put(e, "angle", std::fabs(a - snap) < 4 ? std::fmod(snap, 360.f) : a);
                } else if (e.type == FX_MIRROR && b.get("style") > 2) break;
                else { put(e, "cx", at.x / W); put(e, "cy", at.y / H); }
                break;
            case FX_TILES: put(e, "cols", b.get("cols") + dx / W * 16); put(e, "rows", b.get("rows") + up / H * 16); break;
            case FX_ECHO:
                if (shift) { put(e, "turn", b.get("turn") + dx / W * 90); put(e, "zoom", b.get("zoom") + up / H * 0.6f); }
                else { put(e, "x", b.get("x") + dx * 0.25f); put(e, "y", b.get("y") + dy * 0.25f); }
                break;
            case FX_SMEAR: put(e, "length", b.get("length") + dx * 0.6f); put(e, "tint", b.get("tint") + up / H); break;
            case FX_GLASS: put(e, "shift", b.get("shift") + dx * 0.5f); put(e, "size", b.get("size") + up * 0.5f); break;
            case FX_MELT: {
                int d = (int)b.get("dir");      // along the way it runs: where it starts; across: how far
                put(e, "start", d == 0 ? at.y / H : d == 1 ? 1 - at.y / H : d == 2 ? at.x / W : 1 - at.x / W);
                put(e, "length", b.get("length") + (d < 2 ? dx : up));
                break; }
            case FX_STRETCH: {
                bool vert = b.get("dir") > 1.5f;
                put(e, "pos", vert ? at.y / H : at.x / W);
                put(e, "ragged", b.get("ragged") + (vert ? dx : up) * 0.5f);
                break; }
            case FX_CRT:
                put(e, "period", b.get("period") + up * 0.05f);
                put(e, "pitch", b.get("pitch") + dx * 0.05f);
                if (std::fabs(dx) > W * 0.04f && b.get("dots") <= 0) put(e, "dots", 0.6f);
                break;
            case FX_STATIC:
                put(e, "length", b.get("length") + dx); put(e, "height", b.get("height") + up * 0.5f);
                if (std::fabs(dy) > H * 0.04f && b.get("bands") <= 0) put(e, "bands", 1);
                break;
            case FX_HALFTONE: put(e, "cell", b.get("cell") + dx * 0.06f); put(e, "amount", b.get("amount") + up / H); break;
            case FX_CRUSH: put(e, "mosaic", b.get("mosaic") + dx * 0.08f); put(e, "bits", b.get("bits") + up / H * 8); break;
            case FX_ADJUST: put(e, "contrast", b.get("contrast") + dx / W); put(e, "bright", b.get("bright") + up / H); break;
        }
        if (e.v != before.v || e.rev != before.rev) e.touch();
    }

    void warpStroke(Effect& e, ImVec2 a, ImVec2 b) {
        if (!e.warp) e.warp = std::make_shared<WarpField>(src->w, src->h);
        else if (e.warp.use_count() > 1) e.warp = std::make_shared<WarpField>(*e.warp);
        std::atomic_thread_fence(std::memory_order_acquire);
        int mode = (int)e.get("mode");
        float dx = b.x - a.x, dy = b.y - a.y;
        int n = std::max(1, (int)(std::hypot(dx, dy) / std::max(1.f, brush * 0.15f)));
        if (mode <= WARP_SLABS && dx == 0 && dy == 0) return;
        for (int k = 1; k <= n; k++)
            e.warp->stamp(mode, a.x + dx * k / n, a.y + dy * k / n, dx / n, dy / n, std::max(2.f, brush), brushPower, e.get("slab"), (int)e.get("seed"));
        e.touch();
    }

    static void label(ImDrawList* dl, ImVec2 p, const std::string& s) {
        ImVec2 t = ImGui::CalcTextSize(s.c_str());
        dl->AddRectFilled(ImVec2(p.x - 7, p.y - 5), ImVec2(p.x + t.x + 7, p.y + t.y + 5), IM_COL32(16, 16, 18, 235), 4);
        dl->AddText(p, IM_COL32(240, 240, 240, 255), s.c_str());
    }

    static std::string fmt(const ParamDef& d, float v) {
        char b[96];
        snprintf(b, sizeof b, d.kind == PK::Float ? "%s %.2f" : d.kind == PK::Px ? "%s %.0f px" : d.kind == PK::Angle ? "%s %.0f deg" : "%s %.0f", d.label, v);
        return b;
    }

    void canvas(ImVec2 pos, ImVec2 size) {
        ImGui::SetNextWindowPos(pos);
        ImGui::SetNextWindowSize(size);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(13, 13, 14, 255));
        ImGui::Begin("canvas", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImGuiIO& io = ImGui::GetIO();
        selHot = false;

        if (!src) {
            const char* t = "Drop an image here to start";
            ImVec2 ts = ImGui::CalcTextSize(t), bs(170 * ui, 38 * ui);
            ImGui::SetCursorPos(ImVec2((size.x - ts.x) / 2, size.y / 2 - 40 * ui));
            ImGui::TextUnformatted(t);
            ImGui::SetCursorPos(ImVec2((size.x - bs.x) / 2, size.y / 2));
            if (ImGui::Button("Open image...", bs)) files.open(FileDialog::OpenImage, "");
            ImGui::End();
            ImGui::PopStyleColor(); ImGui::PopStyleVar();
            return;
        }

        float W = (float)src->w, H = (float)src->h, pad = 24 * ui;
        if (fit) {
            zoom = std::max(0.01f, std::min((size.x - pad) / W, (size.y - pad) / H));
            pan = ImVec2((size.x - W * zoom) / 2, (size.y - H * zoom) / 2);
        }
        ImGui::InvisibleButton("area", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
        bool hover = ImGui::IsItemHovered();

        if (hover && io.MouseWheel != 0) {
            float k = std::pow(1.18f, io.MouseWheel), nz = std::clamp(zoom * k, 0.02f, 40.f);
            ImVec2 m(io.MousePos.x - pos.x, io.MousePos.y - pos.y);
            pan.x = m.x - (m.x - pan.x) * nz / zoom; pan.y = m.y - (m.y - pan.y) * nz / zoom;
            zoom = nz; fit = false;
        }
        auto toImg = [&](ImVec2 p) { return ImVec2((p.x - pos.x - pan.x) / zoom, (p.y - pos.y - pan.y) / zoom); };
        auto toScr = [&](float x, float y) { return ImVec2(pos.x + pan.x + x * zoom, pos.y + pan.y + y * zoom); };
        ImVec2 at = toImg(io.MousePos);
        Effect* e = cur();
        bool panMode = tool == T_PAN || ImGui::IsKeyDown(ImGuiKey_Space);

        if (ImGui::IsItemActivated()) {
            dragging = true;
            dragButton = ImGui::IsMouseClicked(0) ? 0 : ImGui::IsMouseClicked(1) ? 1 : 2;
            if (dragButton == 0 && panMode) dragButton = 2;
            dragStart = dragLast = at;
            if (e) before = *e;
            if (!e && dragButton != 2) say("Add an effect first, then drag here to shape it", true);
        }
        bool act = dragging && e && dragButton != 2;
        if (dragging && dragButton == 2) {
            pan.x += io.MouseDelta.x; pan.y += io.MouseDelta.y;
            if (io.MouseDelta.x != 0 || io.MouseDelta.y != 0) fit = false;
        }
        std::string hud;
        bool colorTool = tool == T_DRAG && isPaint(e);
        bool brushTool = colorTool || tool == T_PAINT || (tool == T_DRAG && e && e->type == FX_WARP);
        bool moved = io.MouseDelta.x != 0 || io.MouseDelta.y != 0 || ImGui::IsItemActivated();
        if (act) {
            float dx = at.x - dragStart.x, dy = at.y - dragStart.y;
            if (tool == T_PAINT) { if (moved) paintStroke(*e, dragLast, at, dragButton == 1 || io.KeyAlt); }
            else if (tool == T_BOX) {
                ImVec2 a = toScr(dragStart.x, dragStart.y);
                hud = std::to_string((int)std::fabs(dx)) + " x " + std::to_string((int)std::fabs(dy)) + (io.KeyShift ? "  add" : dragButton == 1 ? "  remove" : "");
                (void)a;
            } else if (tool == T_THRESH) {
                if (moved) {
                    e->lo = std::clamp(before.lo + dx * zoom / size.x * 1.4f, 0.f, 1.f);
                    e->hi = std::clamp(before.hi - dy * zoom / size.y * 1.4f, 0.f, 1.f);
                    if (e->lo > e->hi) { if (std::fabs(dx) > std::fabs(dy)) e->hi = e->lo; else e->lo = e->hi; }
                    e->touch();
                }
                char b[96];
                snprintf(b, sizeof b, "Brightness %.2f to %.2f", e->lo, e->hi);
                hud = b;
                selHot = true;
            } else if (tool == T_DRAG && e->type == FX_WARP) {
                warpStroke(*e, dragLast, at);
            } else if (colorTool) {
                if (ImGui::IsItemActivated()) {
                    if (picking || (io.KeyAlt && dragButton == 0)) pickColor(*e, at);
                    else paintStart(*e, at, dragButton == 1, io.KeyShift);
                } else if (painting) paintMove(*e, at, moved);
            } else if (tool == T_DRAG) {
                if (moved) dragEffect(*e, at, dx, dy, io.KeyShift);
                const auto& ps = effectDef(e->type).params;
                for (size_t i = 0; i < ps.size(); i++)
                    if (e->v[i] != before.v[i]) hud += (hud.empty() ? "" : "\n") + fmt(ps[i], e->v[i]);
            }
            dragLast = at;
        }

        // picture
        ImVec2 p0 = toScr(0, 0), p1 = toScr(W, H);
        SDL_Texture* t = holdOrig ? orig : tex;
        if (t) {
            setFilter(ren, t, zoom >= 2 ? SDL_ScaleModeNearest : SDL_ScaleModeLinear);
            dl->AddImage((ImTextureID)(intptr_t)t, p0, p1);
        }
        if ((selHot || showSel) && shown.overlay && over && !holdOrig) dl->AddImage((ImTextureID)(intptr_t)over, p0, p1);
        dl->AddRect(ImVec2(p0.x - 1, p0.y - 1), ImVec2(p1.x + 1, p1.y + 1), IM_COL32(60, 60, 64, 255));

        // tool feedback
        if (act && tool == T_BOX) {
            ImVec2 a = toScr(dragStart.x, dragStart.y);
            dl->AddRect(a, io.MousePos, IM_COL32(0, 0, 0, 200), 0, 0, 3);
            dl->AddRect(a, io.MousePos, ACCENT);
        }
        if (act && tool == T_DRAG && (e->type == FX_SORT || e->type == FX_STREAK)) {
            ImVec2 a = toScr(dragStart.x, dragStart.y);
            dl->AddLine(a, io.MousePos, IM_COL32(0, 0, 0, 200), 4);
            dl->AddLine(a, io.MousePos, ACCENT, 1.5f);
            dl->AddCircleFilled(a, 4, ACCENT);
        }
        if (e && tool == T_DRAG && e->type == FX_SWIRL && (hover || act)) {
            ImVec2 c = toScr(e->get("cx") * W, e->get("cy") * H);
            dl->AddCircle(c, e->get("radius") * zoom, ACCENT, 0, 1);
            dl->AddCircleFilled(c, 4, ACCENT);
        }
        if (e && tool == T_DRAG && (hover || act) && (e->type == FX_MIRROR || e->type == FX_KALEIDO || e->type == FX_POLAR) && !(e->type == FX_MIRROR && e->get("style") > 2)) {
            ImVec2 c = toScr(e->get("cx") * W, e->get("cy") * H);
            if (e->type == FX_MIRROR) {
                float a = e->get("angle") * 0.01745329f, l = (W + H) * zoom, ux = -std::sin(a) * l, uy = std::cos(a) * l;
                dl->PushClipRect(p0, p1, true);
                dl->AddLine(ImVec2(c.x - ux, c.y - uy), ImVec2(c.x + ux, c.y + uy), ACCENT);
                if (e->get("style") == 1) dl->AddLine(ImVec2(c.x - uy, c.y + ux), ImVec2(c.x + uy, c.y - ux), ACCENT);
                dl->PopClipRect();
            }
            dl->AddCircleFilled(c, 6, IM_COL32(0, 0, 0, 200));
            dl->AddCircleFilled(c, 4, ACCENT);
        }
        if (hover && e && brushTool && !panMode) {
            float r = std::max(2.f, (colorTool ? e->get("size") * 0.5f : brush) * zoom);
            dl->AddCircle(io.MousePos, r, IM_COL32(0, 0, 0, 180), 0, 3);
            dl->AddCircle(io.MousePos, r, IM_COL32(255, 255, 255, 230), 0, 1);
            if (colorTool && (picking || io.KeyAlt) && shown.img && at.x >= 0 && at.y >= 0 && at.x < W && at.y < H) {
                Px p = shown.img->row((int)at.y)[(int)at.x];
                ImVec2 a(io.MousePos.x + 16, io.MousePos.y - 40);
                dl->AddRectFilled(ImVec2(a.x - 2, a.y - 2), ImVec2(a.x + 30, a.y + 30), IM_COL32(255, 255, 255, 255));
                dl->AddRectFilled(a, ImVec2(a.x + 28, a.y + 28), IM_COL32(p.r, p.g, p.b, 255));
            }
        }
        if (hover || dragging) ImGui::SetMouseCursor(panMode || dragButton == 2 ? ImGuiMouseCursor_ResizeAll : ImGuiMouseCursor_Arrow);
        if (!hud.empty()) label(dl, ImVec2(io.MousePos.x + 20, io.MousePos.y + 16), hud);
        if (ImGui::GetTime() < messageUntil) {
            ImVec2 ts = ImGui::CalcTextSize(message.c_str());
            ImVec2 q(pos.x + (size.x - ts.x) / 2, pos.y + 16 * ui);
            label(dl, q, message);
            if (messageBad) dl->AddRect(ImVec2(q.x - 7, q.y - 5), ImVec2(q.x + ts.x + 7, q.y + ts.y + 5), IM_COL32(255, 100, 90, 255), 4);
        }

        if (dragging && !ImGui::IsItemActive()) {
            if (painting && act && colorTool) paintEnd(*e, at);
            painting = false;
            if (act && tool == T_BOX) boxArea(*e, dragStart, at, io.KeyShift, dragButton == 1);
            dragging = false;
            dragButton = 0;
        }
        ImGui::End();
        ImGui::PopStyleColor(); ImGui::PopStyleVar();
    }

    // ------------------------------------------------------------ panels

    bool shownParam(const Effect& e, const ParamDef& d) {
        if (!d.showKey) return true;
        if (!strcmp(d.showKey, "pairshow")) {
            if (e.get("bands") > 0.5f) return false;
            if (d.showMask == 4) return e.get("palette") < 0.5f && e.get("pair") == 3;      // the two tints
            return ((1 << (int)e.get("palette")) & d.showMask) != 0;
        }
        return ((1 << (int)e.get(d.showKey)) & d.showMask) != 0;
    }

    void rowLabel(const char* text, const char* tip) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(text);
        if (tip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
        ImGui::SameLine(136 * ui);
        ImGui::SetNextItemWidth(-1);
    }

    static bool isDefaultClick() {
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("Right-click to reset, Ctrl+click to type");
        return ImGui::IsItemClicked(ImGuiMouseButton_Right);
    }

    bool paramWidget(Effect& e, size_t i) {
        const ParamDef& d = effectDef(e.type).params[i];
        float& v = e.v[i];
        float def = makeEffect(e.type, longSide()).v[i];
        bool ch = false;
        ImGui::PushID((int)i);
        rowLabel(d.label, d.tip);
        switch (d.kind) {
            case PK::Float:
                ch = ImGui::SliderFloat("##v", &v, d.lo, d.hi, d.hi > 50 ? "%.0f" : "%.2f", ImGuiSliderFlags_AlwaysClamp);
                if (isDefaultClick()) { v = def; ch = true; }
                break;
            case PK::Angle:
                ch = ImGui::SliderFloat("##v", &v, 0, 360, "%.0f deg", ImGuiSliderFlags_AlwaysClamp);
                if (isDefaultClick()) { v = def; ch = true; }
                break;
            case PK::Int: case PK::Px: {
                float hi = paramMax(d, longSide()), lo = d.lo < 0 && d.kind == PK::Px ? -hi : d.lo;
                int x = (int)v;
                ImGuiSliderFlags fl = ImGuiSliderFlags_AlwaysClamp | (d.kind == PK::Px && hi > 40 ? ImGuiSliderFlags_Logarithmic : 0);
                ch = ImGui::SliderInt("##v", &x, (int)lo, (int)hi, d.kind == PK::Px ? "%d px" : "%d", fl);
                if (ch) v = (float)x;
                if (isDefaultClick()) { v = def; ch = true; }
                break; }
            case PK::Choice: {
                // Two or three short options read faster as buttons than as a menu.
                int n = 0; size_t chars = 0;
                for (const char* p = d.options; *p; p += strlen(p) + 1) { n++; chars += strlen(p); }
                if (n <= 3 && chars <= 19) {
                    float w = (ImGui::GetContentRegionAvail().x - 4 * ui * (n - 1)) / n;
                    int k = 0;
                    for (const char* p = d.options; *p; p += strlen(p) + 1, k++) {
                        if (k) ImGui::SameLine(0, 4 * ui);
                        if (toggle(p, (int)v == k, ImVec2(w, 0))) { v = (float)k; ch = true; }
                    }
                } else {
                    int x = (int)v;
                    if (ImGui::Combo("##v", &x, d.options)) { v = (float)x; ch = true; }
                }
                break; }
            case PK::Toggle: { bool b = v > 0.5f; if (ImGui::Checkbox("##v", &b)) { v = b; ch = true; } break; }
            case PK::Color: {
                int c = (int)v;
                float f[3] = {(c >> 16 & 255) / 255.f, (c >> 8 & 255) / 255.f, (c & 255) / 255.f};
                if (ImGui::ColorEdit3("##v", f)) {
                    v = (float)((int)std::lround(f[0] * 255) << 16 | (int)std::lround(f[1] * 255) << 8 | (int)std::lround(f[2] * 255));
                    ch = true;
                }
                break; }
            case PK::Seed: {
                int x = (int)v;
                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 78 * ui);
                if (ImGui::DragInt("##v", &x, 0.2f, 0, 9999, "%d", ImGuiSliderFlags_AlwaysClamp)) { v = (float)x; ch = true; }
                ImGui::SameLine(0, 4 * ui);
                if (ImGui::Button("Reroll", ImVec2(-1, 0))) { v = (float)(rng() % 10000); ch = true; }
                break; }
        }
        ImGui::PopID();
        return ch;
    }

    std::mt19937 rng{std::random_device{}()};

    // ------------------------------------------------------------ painting

    Stroke stroke;
    bool painting = false, picking = false, hasEnd = false;
    ImVec2 strokeEnd;                       // where the last stroke ended, for straight lines
    static bool isPaint(const Effect* e) { return e && e->type == FX_PAINT; }

    void useBrush() {       // go to the nearest Brush effect, or start one on top of everything
        tool = T_DRAG;
        if (!src || isPaint(cur())) return;
        for (int i = (int)st.fx.size() - 1; i >= 0; i--) if (st.fx[i].type == FX_PAINT) { st.sel = i; return; }
        st.sel = (int)st.fx.size() - 1;
        addEffect(FX_PAINT);
    }
    void pickColor(Effect& e, ImVec2 at) {
        const Image& im = *shown.img;
        Px p = im.row(std::clamp((int)std::floor(at.y), 0, im.h - 1))[std::clamp((int)std::floor(at.x), 0, im.w - 1)];
        setColor(e, "c1", (uint32_t)p.r << 16 | (uint32_t)p.g << 8 | p.b);
        picking = false;
    }
    void setColor(Effect& e, const char* key, uint32_t c) {     // brush settings don't change the picture, so no touch()
        e.v[e.index(key)] = (float)c;
        int m = e.index("colors"), k = e.index("brush");
        if (!strcmp(key, "c2")) e.v[m] = BC_BLEND; else if (e.v[m] > BC_BLEND) e.v[m] = BC_ONE;
        if (e.v[k] == B_ERASER) e.v[k] = B_PENCIL;
    }
    void paintStart(Effect& e, ImVec2 at, bool erase, bool straight) {
        if (!e.paint || e.paint->w != src->w || e.paint->h != src->h) e.paint = std::make_shared<PaintLayer>(src->w, src->h);
        Brush b = brushOf(e, longSide());
        if (erase) b.kind = B_ERASER;
        if (b.kind == B_ERASER) b.colors = BC_ONE;
        stroke.begin(e.paint, b, rng());
        painting = true;
        if (straight && hasEnd) stroke.line(strokeEnd.x, strokeEnd.y, at.x, at.y); else stroke.to(at.x, at.y);
        e.paint = stroke.result(); e.touch();
    }
    void paintMove(Effect& e, ImVec2 at, bool moved) {
        if (moved) stroke.to(at.x, at.y); else stroke.hold();
        if (moved || e.get("brush") == B_SPRAY) { e.paint = stroke.result(); e.touch(); }
        strokeEnd = at;
    }
    void paintEnd(Effect& e, ImVec2 at) {
        stroke.finish();
        e.paint = stroke.result(); e.touch();
        painting = false; strokeEnd = at; hasEnd = true;
    }
    void swatchRow(Effect& e) {
        static const uint32_t c[] = {0x000000, 0xFFFFFF, 0x808080, 0xFF0028, 0xFF7A00, 0xFFF000, 0x00FF3C, 0x00F0FF, 0x1E32FF, 0x8A2BFF, 0xFF00EB, 0xFF2E93, 0x7A3B1E, 0xF4C9A3};
        float q = 22 * ui, right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
        for (size_t i = 0; i < sizeof c / sizeof *c; i++) {
            ImGui::PushID((int)i + 500);
            if (i && ImGui::GetItemRectMax().x + q + 4 * ui < right) ImGui::SameLine(0, 4 * ui);
            if (ImGui::ColorButton("##s", ImVec4((c[i] >> 16 & 255) / 255.f, (c[i] >> 8 & 255) / 255.f, (c[i] & 255) / 255.f, 1), ImGuiColorEditFlags_NoTooltip, ImVec2(q, q))) setColor(e, "c1", c[i]);
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) setColor(e, "c2", c[i]);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("Click for the color, right-click for the second color");
            ImGui::PopID();
        }
    }

    void randomize(Effect& e) {
        const auto& ps = effectDef(e.type).params;
        for (size_t i = 0; i < ps.size(); i++) {
            const ParamDef& d = ps[i];
            float u = (rng() % 10001) / 10000.0f, hi = paramMax(d, longSide());
            if (!strcmp(d.key, "gain") || !strcmp(d.key, "amount") || !strcmp(d.key, "gamma") || !strcmp(d.key, "negative")) continue;
            switch (d.kind) {
                case PK::Choice: e.v[i] = (float)(rng() % (unsigned)d.hi); break;
                case PK::Toggle: e.v[i] = u < 0.3f; break;
                case PK::Color: e.v[i] = (float)(rng() & 0xFFFFFF); break;
                case PK::Px: e.v[i] = std::round(d.lo < 0 ? hi * (u * 2 - 1) * 0.35f : d.lo + (hi - d.lo) * u * u); break;    // lean towards small
                case PK::Angle: e.v[i] = 45.0f * (float)(rng() % 8); break;
                case PK::Int: case PK::Seed: e.v[i] = std::round(d.lo + (d.hi - d.lo) * u); break;
                case PK::Float: e.v[i] = d.lo + (d.hi - d.lo) * u; break;
            }
        }
        e.touch();
    }

    bool toggle(const char* text, bool on, ImVec2 size = ImVec2(0, 0)) {
        if (on) {
            ImGui::PushStyleColor(ImGuiCol_Button, ACCENT4);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1, .87f, .42f, 1));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ACCENT4);
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(.08f, .08f, .08f, 1));
        }
        bool r = ImGui::Button(text, size);
        if (on) ImGui::PopStyleColor(4);
        return r;
    }

    void leaveBrush() {     // back to the nearest effect that isn't a Brush
        for (int i = (int)st.fx.size() - 1; i >= 0; i--) if (st.fx[i].type != FX_PAINT) { st.sel = i; return; }
    }
    void toolbar(ImVec2 pos, ImVec2 size) {
        ImGui::SetNextWindowPos(pos);
        ImGui::SetNextWindowSize(size);
        ImGui::Begin("tools", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus);
        static const char* const tips[] = {
            "Drag on the image to shape the selected effect (1)",
            "Drag right to raise the low limit, down to lower the high limit (2)",
            "Paint where the effect applies; right-drag erases (3)",
            "Drag a box where the effect applies; Shift adds, right-drag removes (4)",
            "Move the view; also middle-drag or hold Space (5)"};
        for (int i = 0; i < T_COUNT; i++) {
            if (i) ImGui::SameLine(0, 4 * ui);
            if (toggle(TOOL_NAMES[i], tool == i && !(i == T_DRAG && isPaint(cur())))) { tool = i; if (i == T_DRAG && isPaint(cur())) leaveBrush(); }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", tips[i]);
        }
        ImGui::SameLine(0, 4 * ui);
        ImGui::BeginDisabled(!src);
        if (toggle("Brush", tool == T_DRAG && isPaint(cur()))) useBrush();
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("Paint in color (B). Choose brush and color on the right.");
        Effect* e = cur();
        if (tool == T_PAINT || (tool == T_DRAG && e && e->type == FX_WARP)) {
            float w = 104 * ui;
            ImGui::SameLine(0, 16 * ui); ImGui::SetNextItemWidth(w);
            ImGui::SliderFloat("##size", &brush, 1, brushMax, "Size %.0f", ImGuiSliderFlags_Logarithmic);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("Brush radius ( [ and ] )");
            if (tool == T_PAINT) { ImGui::SameLine(0, 4 * ui); ImGui::SetNextItemWidth(w); ImGui::SliderFloat("##soft", &brushSoft, 0.01f, 1, "Soft %.2f"); }
            ImGui::SameLine(0, 4 * ui); ImGui::SetNextItemWidth(w);
            ImGui::SliderFloat("##pow", &brushPower, 0.05f, 1, "Strength %.2f");
        }
        ImGui::End();
    }

    void sidePanel(ImVec2 pos, ImVec2 size) {
        ImGui::SetNextWindowPos(pos);
        ImGui::SetNextWindowSize(size);
        ImGui::Begin("panel", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus);
        ImGui::BeginDisabled(!src);
        float half = (ImGui::GetContentRegionAvail().x - 6 * ui) / 2;
        if (ImGui::Button("Add effect", ImVec2(half, 0))) ImGui::OpenPopup("add");
        ImGui::SameLine(0, 6 * ui);
        if (ImGui::Button("Presets", ImVec2(half, 0))) ImGui::OpenPopup("presets");
        if (ImGui::BeginPopup("add")) { addMenu(); ImGui::EndPopup(); }
        if (ImGui::BeginPopup("presets")) { presetMenu(); ImGui::EndPopup(); }

        int kill = -1;
        for (int i = 0; i < (int)st.fx.size(); i++) {
            Effect& e = st.fx[i];
            ImGui::PushID(i);
            if (ImGui::Checkbox("##on", &e.on)) e.touch();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("Turn this effect on or off");
            ImGui::SameLine();
            std::string n = effectDef(e.type).name;
            if (e.mask) n += "  (area)";
            ImGui::PushStyleColor(ImGuiCol_Text, e.on ? ImGui::GetStyleColorVec4(ImGuiCol_Text) : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0, 0.5f));
            if (ImGui::Selectable(n.c_str(), st.sel == i, 0, ImVec2(ImGui::GetContentRegionAvail().x - 34 * ui, ImGui::GetFrameHeight()))) st.sel = i;
            ImGui::PopStyleVar(); ImGui::PopStyleColor();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal) && !ImGui::IsItemActive()) ImGui::SetTooltip("Drag to reorder. Effects run from top to bottom.");
            if (ImGui::IsItemActive() && !ImGui::IsItemHovered()) {
                int to = i + (ImGui::GetMouseDragDelta(0).y < 0 ? -1 : 1);
                if (to >= 0 && to < (int)st.fx.size()) {
                    std::swap(st.fx[i], st.fx[to]);
                    if (st.sel == i) st.sel = to; else if (st.sel == to) st.sel = i;
                    ImGui::ResetMouseDragDelta();
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("x", ImVec2(-1, 0))) kill = i;
            ImGui::PopID();
        }
        if (kill >= 0) { st.fx.erase(st.fx.begin() + kill); if (st.sel >= kill) st.sel = std::max(st.sel - 1, st.fx.empty() ? -1 : 0); }
        if (st.fx.empty()) {
            ImGui::Spacing();
            ImGui::PushTextWrapPos(0);
            ImGui::TextDisabled("Start from a preset, or add an effect and drag it on the image.");
            ImGui::PopTextWrapPos();
        }
        ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
        if (Effect* e = cur()) { ImGui::PushID(st.sel); effectPanel(*e); ImGui::PopID(); }
        ImGui::EndDisabled();
        ImGui::End();
    }

    void effectPanel(Effect& e) {
        const EffectDef& d = effectDef(e.type);
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted(d.about);
        ImGui::TextColored(ACCENT4, "%s", d.dragHelp);
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        bool ch = false;
        if (std::find(shown.idle.begin(), shown.idle.end(), e.rev) != shown.idle.end() && !(e.type == FX_WARP && !e.warp) && !(e.type == FX_PAINT && (!e.paint || e.paint->empty()))) {
            bool byColor = e.type == FX_SORT && (e.get("key") == 1 || e.get("key") == 2);
            bool narrow = e.lo > 0 || e.hi < 1 || e.invert;
            ImGui::PushTextWrapPos(0);
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, .62f, .45f, 1));
            if (byColor) ImGui::TextUnformatted("No change. This picture has no color here to sort by.");
            else if (narrow) ImGui::TextUnformatted("No change. The threshold range below finds nothing to work with in this picture.");
            else if (e.mask) ImGui::TextUnformatted("No change with these settings inside the chosen area.");
            else ImGui::TextUnformatted("No change with these settings.");
            ImGui::PopStyleColor();
            ImGui::PopTextWrapPos();
            if (byColor && ImGui::Button("Sort by brightness", ImVec2(-1, 0))) { e.set("key", 0); fitToPicture(e, false); ch = true; }
            if (!byColor && narrow && ImGui::Button(e.type == FX_STREAK ? "Use the lighter half" : "Use every tone", ImVec2(-1, 0))) {
                e.lo = e.type == FX_STREAK ? 0.5f : 0; e.hi = 1; e.invert = false; ch = true;
            }
            ImGui::Spacing();
        }
        if (e.type == FX_PAINT) {
            for (size_t i = 0; i < d.params.size(); i++) {
                if (!strcmp(d.params[i].key, "c1") && e.get("brush") != B_ERASER) swatchRow(e);
                if (shownParam(e, d.params[i]) && (e.get("brush") != B_ERASER || i < 4)) paramWidget(e, i);
            }
            float w = (ImGui::GetContentRegionAvail().x - 6 * ui) / 2;
            if (toggle(picking ? "Click the picture" : "Pick from picture", picking, ImVec2(w, 0))) picking = !picking;
            ImGui::SameLine(0, 6 * ui);
            ImGui::BeginDisabled(!e.paint);
            if (ImGui::Button("Erase all paint", ImVec2(-1, 0))) { e.paint.reset(); ch = true; }
            ImGui::EndDisabled();
        } else
        for (size_t i = 0; i < d.params.size(); i++) if (shownParam(e, d.params[i])) ch |= paramWidget(e, i);

        if (e.type == FX_WARP) {
            ImGui::BeginDisabled(!e.warp);
            if (ImGui::Button("Undo all warping", ImVec2(-1, 0))) { e.warp.reset(); ch = true; }
            ImGui::EndDisabled();
        }

        ImGui::SeparatorText(d.ownThreshold ? "Threshold (picks the pixels to use)" : "Threshold (where it applies)");
        rowLabel("Brightness", "Only pixels between these two values are affected");
        if (ImGui::DragFloatRange2("##range", &e.lo, &e.hi, 0.004f, 0, 1, "from %.2f", "to %.2f", ImGuiSliderFlags_AlwaysClamp)) ch = true;
        if (ImGui::IsItemHovered() || ImGui::IsItemActive()) selHot = true;
        rowLabel("Softness", "How gradually the effect fades in at the limits");
        ch |= ImGui::SliderFloat("##soft", &e.soft, 0, 0.5f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        rowLabel("Opposite", "Affect everything outside the range instead");
        ch |= ImGui::Checkbox("##inv", &e.invert);
        ImGui::SameLine(0, 18 * ui);
        ImGui::Checkbox("Show selection", &showSel);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("Highlight the selected pixels in yellow (V)");

        ImGui::SeparatorText("Area");
        if (!e.mask) ImGui::TextDisabled("Whole image. Use Area brush or Area box to limit it.");
        else {
            float w = (ImGui::GetContentRegionAvail().x - 6 * ui) / 2;
            if (ImGui::Button("Whole image", ImVec2(w, 0))) { e.mask.reset(); ch = true; }
            ImGui::SameLine(0, 6 * ui);
            if (ImGui::Button("Invert area", ImVec2(w, 0)) && e.mask) { for (auto& q : editMask(e, 0)) q = (uint8_t)(255 - q); ch = true; }
        }

        ImGui::SeparatorText("Mix");
        rowLabel("Opacity", nullptr);
        ch |= ImGui::SliderFloat("##op", &e.opacity, 0, 1, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        rowLabel("Blend", nullptr);
        ch |= ImGui::Combo("##bl", &e.blend, kBlendNames);
        ImGui::Spacing();
        float w = (ImGui::GetContentRegionAvail().x - 12 * ui) / 3;
        if (ImGui::Button("Randomize", ImVec2(w, 0))) randomize(e);
        ImGui::SameLine(0, 6 * ui);
        if (ImGui::Button("Reset", ImVec2(w, 0))) { Effect f = makeEffect(e.type, longSide()); f.mask = e.mask; f.warp = e.warp; f.paint = e.paint; e = f; fitToPicture(e, true); }
        ImGui::SameLine(0, 6 * ui);
        if (ch) e.touch();
        if (ImGui::Button("Duplicate", ImVec2(w, 0))) {
            Effect f = e;
            f.touch();
            st.fx.insert(st.fx.begin() + st.sel + 1, f);
            st.sel++;
        }
    }

    void addMenu() {
        for (const char* g : {"Distort", "Mirror and shape", "Color", "Texture"}) {
            ImGui::TextColored(ACCENT4, "%s", g);
            for (int i = 0; i < FX_COUNT; i++) {
                if (strcmp(effectDef(i).group, g)) continue;
                if (ImGui::MenuItem(effectDef(i).name)) addEffect(i);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", effectDef(i).about);
            }
        }
    }
    void presetMenu() {
        for (auto& p : kPresets) if (ImGui::MenuItem(p.name)) applyPreset(p.text, p.name, true);
        ImGui::Separator();
        if (ImGui::MenuItem("Load from file...")) files.open(FileDialog::OpenPreset, "");
        if (ImGui::MenuItem("Save to file...", nullptr, false, !st.fx.empty())) files.open(FileDialog::SavePreset, "look.glitch");
    }

    void askExport() { files.open(FileDialog::ExportImage, srcPath.stem().u8string() + "_glitch.png"); }
    void askQuit() { if (src && !st.fx.empty() && revs() != exported) quitAsk = true; else quit = true; }

    void menuBar() {
        if (!ImGui::BeginMainMenuBar()) return;
        if (ImGui::BeginMenu("File")) {
            if (ImGui::MenuItem("Open image...", "Ctrl+O")) files.open(FileDialog::OpenImage, "");
            if (ImGui::MenuItem("Export image...", "Ctrl+S", false, !!src)) askExport();
            ImGui::Separator();
            if (ImGui::MenuItem("Load preset...", nullptr, false, !!src)) files.open(FileDialog::OpenPreset, "");
            if (ImGui::MenuItem("Save preset...", nullptr, false, !st.fx.empty())) files.open(FileDialog::SavePreset, "look.glitch");
            ImGui::Separator();
            if (ImGui::MenuItem("Quit", "Ctrl+Q")) askQuit();
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Edit")) {
            if (ImGui::MenuItem("Undo", "Ctrl+Z", false, !undo.empty())) step(undo, redo);
            if (ImGui::MenuItem("Redo", "Ctrl+Y", false, !redo.empty())) step(redo, undo);
            ImGui::Separator();
            if (ImGui::MenuItem("Swap RGB and CMY everywhere", "X", false, !st.fx.empty())) swapPalettes();
            if (ImGui::MenuItem("Remove all effects", nullptr, false, !st.fx.empty())) { st.fx.clear(); st.sel = -1; }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Effects", !!src)) { addMenu(); ImGui::EndMenu(); }
        if (ImGui::BeginMenu("Presets", !!src)) { presetMenu(); ImGui::EndMenu(); }
        if (ImGui::BeginMenu("View")) {
            if (ImGui::MenuItem("Fit to window", "F")) fit = true;
            if (ImGui::MenuItem("Actual size", "A", false, !!src)) actualSize();
            ImGui::MenuItem("Show selection", "V", &showSel);
            ImGui::MenuItem("Show original (hold O)", nullptr, false, false);
            ImGui::Separator();
            if (ImGui::MenuItem("Larger interface", "Ctrl++")) wantScale = ui * 1.15f;
            if (ImGui::MenuItem("Smaller interface", "Ctrl+-")) wantScale = ui / 1.15f;
            ImGui::EndMenu();
        }
        ImGui::EndMainMenuBar();
    }

    float wantScale = 0;
    ImVec2 canvasSize{800, 600};
    void actualSize() {
        fit = false; zoom = 1;
        pan = ImVec2(std::floor((canvasSize.x - src->w) / 2), std::floor((canvasSize.y - src->h) / 2));
    }

    void keys() {
        ImGuiIO& io = ImGui::GetIO();
        holdOrig = false;
        if (io.WantTextInput || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup)) return;
        if (io.KeyCtrl) {
            if (ImGui::IsKeyPressed(ImGuiKey_O, false)) files.open(FileDialog::OpenImage, "");
            if (ImGui::IsKeyPressed(ImGuiKey_S, false) && src) askExport();
            if (ImGui::IsKeyPressed(ImGuiKey_Q, false)) askQuit();
            if (!dragging && ImGui::IsKeyPressed(ImGuiKey_Z)) { if (io.KeyShift) step(redo, undo); else step(undo, redo); }
            if (!dragging && ImGui::IsKeyPressed(ImGuiKey_Y)) step(redo, undo);
            if (ImGui::IsKeyPressed(ImGuiKey_Equal) || ImGui::IsKeyPressed(ImGuiKey_KeypadAdd)) wantScale = ui * 1.15f;
            if (ImGui::IsKeyPressed(ImGuiKey_Minus) || ImGui::IsKeyPressed(ImGuiKey_KeypadSubtract)) wantScale = ui / 1.15f;
            return;
        }
        for (int i = 0; i < T_COUNT; i++) if (!dragging && ImGui::IsKeyPressed((ImGuiKey)(ImGuiKey_1 + i), false)) tool = i;
        int step = (int)ImGui::IsKeyPressed(ImGuiKey_RightBracket) - (int)ImGui::IsKeyPressed(ImGuiKey_LeftBracket);
        if (step && tool == T_DRAG && isPaint(cur())) { float z = cur()->get("size"); put(*cur(), "size", step > 0 ? std::max(z + 1, z * 1.15f) : std::min(z - 1, z / 1.15f)); }
        else if (step) brush = std::clamp(step > 0 ? brush * 1.15f : brush / 1.15f, 1.f, brushMax);
        if (ImGui::IsKeyPressed(ImGuiKey_B, false) && src && !dragging) useBrush();
        if (ImGui::IsKeyPressed(ImGuiKey_F, false)) fit = true;
        if (ImGui::IsKeyPressed(ImGuiKey_A, false) && src) actualSize();
        if (ImGui::IsKeyPressed(ImGuiKey_V, false)) showSel = !showSel;
        if (ImGui::IsKeyPressed(ImGuiKey_X, false) && !dragging) swapPalettes();
        if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) && cur() && !dragging) { st.fx.erase(st.fx.begin() + st.sel); st.sel = std::min(st.sel, (int)st.fx.size() - 1); }
        holdOrig = ImGui::IsKeyDown(ImGuiKey_O);
    }

    void setScale(float s) {
        ui = std::clamp(s, 0.7f, 3.f);
        ImGui::GetStyle() = ImGuiStyle();
        ImGuiStyle& y = ImGui::GetStyle();
        ImGui::StyleColorsDark();
        y.WindowBorderSize = 0; y.WindowRounding = 0; y.FrameRounding = 3; y.GrabRounding = 3; y.PopupRounding = 4;
        y.WindowPadding = ImVec2(12, 10); y.FramePadding = ImVec2(8, 4); y.ItemSpacing = ImVec2(8, 6);
        y.SeparatorTextBorderSize = 1; y.SeparatorTextPadding = ImVec2(0, 4); y.GrabMinSize = 10;
        auto c = [&](int i, int r, int g, int b, int a = 255) { y.Colors[i] = ImColor(r, g, b, a); };
        c(ImGuiCol_WindowBg, 27, 27, 29); c(ImGuiCol_PopupBg, 34, 34, 37); c(ImGuiCol_MenuBarBg, 27, 27, 29);
        c(ImGuiCol_Text, 232, 232, 230); c(ImGuiCol_TextDisabled, 150, 150, 152);
        c(ImGuiCol_FrameBg, 44, 44, 48); c(ImGuiCol_FrameBgHovered, 56, 56, 61); c(ImGuiCol_FrameBgActive, 62, 62, 68);
        c(ImGuiCol_Button, 52, 52, 57); c(ImGuiCol_ButtonHovered, 68, 68, 74); c(ImGuiCol_ButtonActive, 82, 82, 89);
        c(ImGuiCol_Header, 62, 58, 44); c(ImGuiCol_HeaderHovered, 72, 68, 54); c(ImGuiCol_HeaderActive, 86, 80, 60);
        c(ImGuiCol_SliderGrab, 116, 99, 48); c(ImGuiCol_SliderGrabActive, 166, 138, 52); c(ImGuiCol_CheckMark, 255, 206, 61);
        c(ImGuiCol_Separator, 58, 58, 62); c(ImGuiCol_TitleBgActive, 34, 34, 37); c(ImGuiCol_NavCursor, 255, 206, 61);
        c(ImGuiCol_TextSelectedBg, 120, 98, 40); c(ImGuiCol_ModalWindowDimBg, 0, 0, 0, 130);
        y.ScaleAllSizes(ui);
        ImGuiIO& io = ImGui::GetIO();
        io.Fonts->Clear();
        io.Fonts->AddFontFromMemoryCompressedBase85TTF(Karla_compressed_data_base85, std::floor(16 * ui));
        // Karla only covers plain ASCII. Accented, Greek and Cyrillic letters come from Droid Sans.
        static const ImWchar extra[] = {0xA0, 0x17F, 0x370, 0x52F, 0x1E00, 0x1EFF, 0x2010, 0x2026, 0};
        ImFontConfig merge;
        merge.MergeMode = true;
        io.Fonts->AddFontFromMemoryCompressedBase85TTF(Droid_compressed_data_base85, std::floor(16 * ui), &merge, extra);
        ImGui_ImplSDLRenderer2_DestroyFontsTexture();
        ImGui_ImplSDLRenderer2_CreateFontsTexture();
    }

    void frame() {
        ImVec2 d = ImGui::GetIO().DisplaySize;
        keys();
        menuBar();
        float top = ImGui::GetFrameHeight(), side = std::min(340 * ui, d.x * 0.5f);
        float bar = ImGui::GetFrameHeight() + 2 * ImGui::GetStyle().WindowPadding.y, foot = ImGui::GetTextLineHeight() + 10 * ui;
        toolbar(ImVec2(0, top), ImVec2(d.x - side, bar));
        canvasSize = ImVec2(std::max(50.f, d.x - side), std::max(50.f, d.y - top - bar - foot));
        canvas(ImVec2(0, top + bar), canvasSize);
        sidePanel(ImVec2(d.x - side, top), ImVec2(side, d.y - top));

        ImGui::SetNextWindowPos(ImVec2(0, d.y - foot));
        ImGui::SetNextWindowSize(ImVec2(d.x - side, foot));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12 * ui, 5 * ui));
        ImGui::Begin("status", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs);
        if (src) {
            bool busy = engine.busy();
            ImGui::TextDisabled("%s   %d x %d   zoom %.0f%%   %s", srcPath.filename().u8string().c_str(), src->w, src->h, zoom * 100,
                                busy ? "working..." : (std::to_string((int)std::lround(shown.ms)) + " ms").c_str());
        }
        ImGui::End();
        ImGui::PopStyleVar();

        fs::path chosen;
        if (files.draw(chosen, ui)) {
            if (files.purpose == FileDialog::OpenImage) openImage(chosen);
            else if (files.purpose == FileDialog::ExportImage) exportImage(chosen);
            else if (files.purpose == FileDialog::SavePreset) {
                std::ofstream f(chosen);
                f << stackToText(st.fx, longSide());
                f.close();
                say(f ? "Saved " + chosen.filename().u8string() : "Couldn't write that file", !f);
            } else {
                std::ifstream f(chosen);
                std::string t((std::istreambuf_iterator<char>(f)), {});
                applyPreset(t, chosen.filename().u8string().c_str());
            }
        }
        if (quitAsk) { ImGui::OpenPopup("Quit?"); quitAsk = false; }
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        if (ImGui::BeginPopupModal("Quit?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted("The latest version of this image hasn't been exported.");
            ImGui::Spacing();
            if (ImGui::Button("Export...")) { ImGui::CloseCurrentPopup(); askExport(); }
            ImGui::SameLine();
            if (ImGui::Button("Quit without exporting")) quit = true;
            ImGui::SameLine();
            if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        commit();
        pump();
    }
};

// ---------------------------------------------------------------- entry points

static int batch(const char* in, const char* out, const char* presetName) {
    Image a, b;
    std::string err;
    if (!loadImage(fs::u8path(in), a, err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    std::string text;
    for (auto& p : kPresets) if (!strcmp(p.name, presetName)) text = p.text;
    if (text.empty()) {
        std::ifstream f(fs::u8path(presetName));
        if (!f) { fprintf(stderr, "No preset or preset file called '%s'\n", presetName); return 1; }
        text.assign(std::istreambuf_iterator<char>(f), {});
    }
    std::vector<Effect> stack = stackFromText(text, std::max(a.w, a.h));
    for (auto& p : kPresets) if (text == p.text) centerOnSubject(stack, a);
    if (stack.size() == 1 && fitSort(stack[0], a)) stack[0].set("length", std::round(std::max(a.w, a.h) * 0.15f));    // as in the window
    for (auto& e : stack) if (e.on) { applyEffect(e, a, b); std::swap(a, b); }
    if (!saveImage(fs::u8path(out), a, err)) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
    return 0;
}

int main(int argc, char** argv) {
    const char* file = nullptr;
    float scale = 0;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--batch" && i + 3 < argc) return batch(argv[i + 1], argv[i + 2], argv[i + 3]);
        if (a == "--presets") { for (auto& p : kPresets) printf("%s\n", p.name); return 0; }
        if (a == "--scale" && i + 1 < argc) { scale = (float)atof(argv[++i]); continue; }
        if (a[0] == '-') {
            printf("glitchbench [--scale 1.5] [image]\n"
                   "glitchbench --batch INPUT OUTPUT PRESET   apply a preset (name or .glitch file) without a window\n"
                   "glitchbench --presets                     list the built-in presets\n");
            return a == "--help" || a == "-h" ? 0 : 1;
        }
        file = argv[i];
    }

    SDL_SetHint(SDL_HINT_IME_SHOW_UI, "1");
    if (SDL_Init(SDL_INIT_VIDEO) != 0) { fprintf(stderr, "SDL couldn't start: %s\n", SDL_GetError()); return 1; }
    g_wake = SDL_RegisterEvents(1);
    int code = 0;
    {
        App app;
        app.win = SDL_CreateWindow("GlitchBench", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1280, 820, SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
        if (app.win) app.ren = SDL_CreateRenderer(app.win, -1, SDL_RENDERER_PRESENTVSYNC);
        if (!app.win || !app.ren) { fprintf(stderr, "Couldn't open a window: %s\n", SDL_GetError()); SDL_Quit(); return 1; }
        SDL_SetWindowMinimumSize(app.win, 760, 480);
        SDL_RendererInfo info;
        if (SDL_GetRendererInfo(app.ren, &info) == 0 && info.max_texture_width > 0) app.maxTex = std::min(info.max_texture_width, 16384);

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
            SDL_SetRenderDrawColor(app.ren, 13, 13, 14, 255);
            SDL_RenderClear(app.ren);
            ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), app.ren);
            SDL_RenderPresent(app.ren);
            hot = app.dragging ? 2 : hot - 1;
        }
        app.engine.wait();
        ImGui_ImplSDLRenderer2_Shutdown();
        ImGui_ImplSDL2_Shutdown();
        ImGui::DestroyContext();
        SDL_DestroyRenderer(app.ren);
        SDL_DestroyWindow(app.win);
    }
    SDL_Quit();
    return code;
}
