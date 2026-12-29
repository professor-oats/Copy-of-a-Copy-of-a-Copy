# DitherBench - run `make` (or `gmake`). Needs SDL2; WebP and AVIF are picked up if installed.
CXX      ?= g++
CXXFLAGS ?= -O3
PKG      ?= pkg-config
BIN      := ditherbench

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
	rm -rf build $(BIN)

.PHONY: clean
-include $(OBJ:.o=.d)
