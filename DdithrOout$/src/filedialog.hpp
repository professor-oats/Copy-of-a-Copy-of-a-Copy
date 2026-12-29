// A small file browser, so no desktop dialog library is needed.
#pragma once
#include "imgui.h"
#include <SDL.h>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;
static const ImU32 ACCENT = IM_COL32(255, 122, 84, 255);
static const ImVec4 ACCENT4(1.0f, 0.48f, 0.33f, 1.0f);

inline bool canExport(const fs::path& p) {
    std::string e = p.extension().u8string();
    for (char& c : e) c = (char)tolower((unsigned char)c);
    for (const char* k : {".png", ".jpg", ".jpeg", ".bmp", ".tga", ".svg", ".stl", ".obj", ".3mf"}) if (e == k) return true;
    return false;
}

struct FileDialog {
    enum Purpose { OpenImage, Export, OpenPreset, SavePreset } purpose = OpenImage;
    bool wantOpen = false, confirm = false;
    fs::path dir;
    char name[512] = "";
    std::string error;
    struct Entry { std::string name; bool isDir; };
    std::vector<Entry> list;

    bool saving() const { return purpose == Export || purpose == SavePreset; }
    const char* title() const {
        return purpose == OpenImage ? "Open image###files" : purpose == Export ? "Export###files"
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
            static const char* const mesh[] = {".svg", ".stl", ".obj", ".3mf"};
            bool ok = preset ? x == ".dither" : std::any_of(std::begin(img), std::end(img), [&](const char* i) { return x == i; })
                || (purpose == Export && std::any_of(std::begin(mesh), std::end(mesh), [&](const char* i) { return x == i; }));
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
        else ImGui::TextDisabled("%s", purpose == Export ? "The ending picks the format: png, jpg, bmp, tga, svg, stl, obj or 3mf." : purpose == SavePreset ? "Saves every setting. Presets kept in this folder show up under Presets." : "Double-click to open.");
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
                if (purpose == Export && !p.has_extension()) p += ".png";
                if (purpose == SavePreset && p.extension() != ".dither") p += ".dither";
                if (purpose == Export && !canExport(p)) error = "Use a .png, .jpg, .bmp, .tga, .svg, .stl, .obj or .3mf file name.";
                else if (!saving() && !fs::exists(p, ec)) error = "No such file.";
                else if (saving() && !confirm && fs::exists(p, ec)) confirm = true;
                else { chosen = p; result = true; ImGui::CloseCurrentPopup(); }
            }
        }
        ImGui::EndPopup();
        return result;
    }
};
