# DitherBench

Turns pictures into dithered, halftoned, line-drawn or ASCII art, with old-screen effects, vector export and 3D-printable relief. C++17, runs on the CPU, works offline.

## Build

You need a C++17 compiler and SDL2. Dear ImGui, stb and the fonts are included.

| System | Install |
|---|---|
| Debian / Ubuntu | `sudo apt install g++ make pkg-config libsdl2-dev libwebp-dev libavif-dev` |
| Fedora | `sudo dnf install gcc-c++ make pkgconf SDL2-devel libwebp-devel libavif-devel` |
| Arch | `sudo pacman -S base-devel sdl2 libwebp libavif` |
| macOS | `brew install sdl2 pkg-config webp libavif` |
| Windows (MSYS2 UCRT64) | `pacman -S mingw-w64-ucrt-x86_64-{gcc,pkgconf,SDL2,libwebp,libavif} make` |

WebP and AVIF support is optional.

    gmake -j                # or: make -j
    ./ditherbench photo.jpg

With g++ alone:

    g++ -std=c++17 -O2 -Ithird_party/imgui -Ithird_party/stb src/*.cpp third_party/imgui/*.cpp \
        -o ditherbench $(sdl2-config --cflags --libs) -pthread

With g++ and WebP + AVIF:

    g++ -std=c++17 -O2 -DHAVE_WEBP -DHAVE_AVIF -Ithird_party/imgui -Ithird_party/stb src/*.cpp third_party/imgui/*.cpp \
        -o ditherbench $(pkg-config --cflags --libs sdl2 libwebp libavif) -pthread

## Use

Drop an image on the window and pick a preset. In **Drag to tune**, dragging sideways on the image changes the pattern size and dragging up or down moves the cutoff.

- **Dither** - 21 engines: threshold, random, Bayer 2/4/8, clustered dot, blue noise, nine error-diffusion filters, halftone dots, contour lines, beam scan, ASCII, flow field. Only the sliders an engine uses are shown.
- **Colors** - custom colors, gradient, reduced RGB or a palette. Click a swatch to leave that color out; it becomes transparent in PNG and is missing from SVG and 3D files.
- **Image** - working size, contrast, gamma, blur, sharpen, background cut-out.
- **Screen effects** - scan lines, curved glass, color fringe, signal wave, glow, static.
- **3D relief** - every color becomes a height. *Fit to bed* sizes the print.
- **Export** - PNG, JPG, BMP, TGA, SVG, STL, OBJ or 3MF. SVG and 3D use the dithered picture without screen effects.

Keys: `1` tune, `2` pan, `R` 3D, `F` fit, `A` actual size, hold `O` for the original, hold `Space` or middle-drag to pan, `Ctrl+Z` / `Ctrl+Y`, `Ctrl+O`, `Ctrl+S`, `Ctrl +/-` interface size. Right-click a slider to reset it, Ctrl+click to type.

## Command line

    ./ditherbench --batch in.jpg out.png "Pocket console"
    ./ditherbench --batch in.jpg out.svg Engraving spacing=6 colors=102040,ffffff
    ./ditherbench --batch in.jpg out.3mf "Heat camera" detail=300 cellmm=0.4
    ./ditherbench --settings        # every setting and its range

Video, one frame at a time with ffmpeg (24 fps here):

    mkdir f && ffmpeg -i clip.mp4 -vf fps=24 f/%05d.png
    for i in f/*.png; do ./ditherbench --batch "$i" "$i" "Classic desktop"; done
    ffmpeg -framerate 24 -i f/%05d.png -pix_fmt yuv420p out.mp4

## Code

- `src/settings.hpp` - every control is one line in the `PARAMS` table; `settings.cpp` has palettes and presets
- `src/render.cpp` - adjustments, engines, screen effects, cached in three stages
- `src/relief.cpp` - 3D mesh, preview, SVG / STL / OBJ / 3MF
- `src/main.cpp`, `src/filedialog.hpp` - window

Dear ImGui is MIT, stb is MIT / public domain, Karla is SIL OFL 1.1, Cousine is Apache 2.0.
