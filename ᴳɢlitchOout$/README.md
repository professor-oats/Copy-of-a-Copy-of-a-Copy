# GlitchBench

A glitch-art image editor in C++17. Everything runs on the CPU at full resolution; only the changed part of the effect stack is recomputed.

## Build

You need a C++17 compiler and SDL2. Dear ImGui, stb and the font are included.

| System | Install |
|---|---|
| Debian / Ubuntu | `sudo apt install g++ make pkg-config libsdl2-dev libwebp-dev libavif-dev` |
| Fedora | `sudo dnf install gcc-c++ make pkgconf SDL2-devel libwebp-devel libavif-devel` |
| Arch | `sudo pacman -S base-devel sdl2 libwebp libavif` |
| macOS | `brew install sdl2 pkg-config webp libavif` |

WebP and AVIF are optional, but many images saved from the web as `.jpg` really are one of the two.

With make:

    gmake -j        # or: make -j
    ./glitchbench photo.jpg

With g++ alone (PNG, JPEG, BMP, TGA, GIF, PSD):

    g++ -std=c++17 -O2 -Ithird_party/imgui -Ithird_party/stb src/*.cpp third_party/imgui/*.cpp \
        -o glitchbench $(sdl2-config --cflags --libs) -pthread

With g++ and WebP + AVIF:

    g++ -std=c++17 -O2 -DHAVE_WEBP -DHAVE_AVIF -Ithird_party/imgui -Ithird_party/stb src/*.cpp third_party/imgui/*.cpp \
        -o glitchbench $(pkg-config --cflags --libs sdl2 libwebp libavif) -pthread

### Windows

The simplest way is a ready-made `glitchbench.exe`: build it once on Linux with `make windows` (see the end of the Makefile). It is one file with no DLLs.

To compile on Windows, install [MSYS2](https://www.msys2.org), open its **UCRT64** terminal and run:

    pacman -S make mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-pkgconf mingw-w64-ucrt-x86_64-SDL2 \
              mingw-w64-ucrt-x86_64-libwebp mingw-w64-ucrt-x86_64-libavif
    make -j
    ./glitchbench.exe

That build needs the MSYS2 DLLs, so start it from the UCRT64 terminal. With WSL on Windows 11, follow the Debian / Ubuntu line.

## Use

Drop an image on the window, pick a preset or **Add effect**, then drag on the image. Effects run from top to bottom; drag their names to reorder.

| Tool | Key | On the image |
|---|---|---|
| Drag effect | 1 | Shapes the selected effect: streak direction and length, how far color bands separate, swirl center... With **Hand warp** it is a push / tear / twirl / bloat / pinch brush |
| Threshold | 2 | Right raises the low brightness limit, down lowers the high one. Selected pixels light up yellow |
| Area brush | 3 | Paint where the effect applies; right-drag (or Alt) erases |
| Area box | 4 | Box where it applies; Shift adds, right-drag removes |
| Brush | B | Paints in color: pencil, round brush, marker, spray can, pixel blocks, glitch bars, dither, eraser. Right-drag erases, Alt+click picks a color from the picture, Shift+click draws a straight line from the last stroke |
| Pan | 5 | Or middle-drag, or hold Space. The wheel zooms |

Other keys: `X` swap RGB and CMY everywhere, `V` show the selection, hold `O` for the original, `[` `]` brush size, `F` fit, `A` actual size, `Delete` remove effect, `Ctrl+Z` / `Ctrl+Y`, `Ctrl+O`, `Ctrl+S` export, `Ctrl +/-` interface size. Right-click a slider to reset it, Ctrl+click to type a value.

Built-in presets first even out the light on the subject (**Even out light** in Tone and color), so dim photos and darker skin keep their detail.

If an effect changes nothing in the current picture, its panel says why and offers a fix. Pure black-and-white pictures need the full threshold range (0 to 1) for pixel sort; it is set for you when you add the effect.

Presets save every effect and setting as a small text file. Brush strokes, painted areas and hand warps are not stored in them.

Paint is an effect in the stack like any other: effects below it glitch the paint, effects above it don't. Add several Brush effects to paint on separate layers.

Without a window:

    ./glitchbench --presets
    ./glitchbench --batch in.jpg out.png "Neon macroblocks"
    ./glitchbench --batch in.jpg out.png my_look.glitch

To see every preset on your own pictures: `./try-presets.sh photo1.jpg photo2.jpg` (results in `preset-tests/`).

## Code

- `src/effects.cpp` - parameter tables for all 26 effects, the original effects, presets. A new effect is one table entry, one function, one `case`; its sliders, undo and preset support follow from the table.
- `src/shapes.cpp` - mirror, kaleidoscope, planet, tiles, echo, glass, melt, brightness push, stretch, smear
- `src/paint.cpp` - brushes and the painted layer
- `src/engine.cpp` - background worker with per-effect caching
- `src/image.cpp` - loading and saving
- `src/main.cpp` - window, tools, panels

Dear ImGui is MIT, stb is MIT / public domain, the Karla font is SIL OFL 1.1, Droid Sans is Apache 2.0.
