# GlitchBench - run `make` (or `gmake`). Needs SDL2; WebP and AVIF are picked up if installed.
CXX      ?= g++
CXXFLAGS ?= -O3
PKG      ?= pkg-config
BIN      := glitchbench

INC   := -Ithird_party/imgui -Ithird_party/stb
FLAGS := -std=c++17 -Wall -Wextra $(INC) $(shell $(PKG) --cflags sdl2 2>/dev/null || sdl2-config --cflags)
LIBS  := $(shell $(PKG) --libs sdl2 2>/dev/null || sdl2-config --libs) -pthread

ifeq ($(shell $(PKG) --exists libwebp 2>/dev/null && echo y),y)
  FLAGS += -DHAVE_WEBP $(shell $(PKG) --cflags libwebp)
  LIBS  += $(shell $(PKG) --libs libwebp)
  FORMATS += WebP
endif
ifeq ($(shell $(PKG) --exists libavif 2>/dev/null && echo y),y)
  FLAGS += -DHAVE_AVIF $(shell $(PKG) --cflags libavif)
  LIBS  += $(shell $(PKG) --libs libavif)
  FORMATS += AVIF
endif

SRC := $(wildcard src/*.cpp) $(wildcard third_party/imgui/*.cpp)
OBJ := $(SRC:%.cpp=build/%.o)

$(BIN): $(OBJ)
	$(CXX) $(LDFLAGS) -o $@ $^ $(LIBS)
	@echo "Built ./$(BIN) (extra formats:$(if $(FORMATS), $(FORMATS), none - install libwebp / libavif for WebP and AVIF))"

build/third_party/%.o: third_party/%.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(FLAGS) -w -MMD -MP -c $< -o $@

build/src/%.o: src/%.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $(FLAGS) -pthread -MMD -MP -c $< -o $@

clean:
	rm -rf build $(BIN) $(BIN).exe

# Windows .exe from Linux. Needs g++-mingw-w64-x86-64 and SDL2-devel-*-mingw.tar.gz unpacked from
# https://github.com/libsdl-org/SDL/releases :
#   make windows WIN_SDL=/path/to/SDL2-2.x.y/x86_64-w64-mingw32
# If libwebp for MinGW is installed into that same folder it is used as well.
WIN_CXX ?= x86_64-w64-mingw32-g++-posix
windows:
	@test -f "$(WIN_SDL)/lib/libSDL2.a" || { echo "Set WIN_SDL to the x86_64-w64-mingw32 folder of the SDL2 MinGW package"; exit 1; }
	$(WIN_CXX) -std=c++17 -O2 $(INC) -I$(WIN_SDL)/include -I$(WIN_SDL)/include/SDL2 \
	  $(if $(wildcard $(WIN_SDL)/lib/libwebp.a),-DHAVE_WEBP) $(SRC) -o $(BIN).exe -static -s -L$(WIN_SDL)/lib \
	  $(if $(wildcard $(WIN_SDL)/lib/libwebp.a),-lwebp -lsharpyuv) -lmingw32 -lSDL2main -lSDL2 -mwindows \
	  -lole32 -loleaut32 -limm32 -lversion -lwinmm -lsetupapi -lcfgmgr32 -luser32 -lgdi32 -luuid

.PHONY: clean windows
-include $(OBJ:.o=.d)
