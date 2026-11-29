# Engine360 Xbox 360 build (xsdk + patched GCC, inside WSL Debian). Normally run through tools/build.sh xbox360 <game>.
#   make -f engine/platform/xbox360/Makefile GAME=/abs/game OUT=/abs/out
# Output: $(OUT)/default.xex (+ default.elf/.map). tools/build.sh copies the game's data/ beside it.
XSDK ?= /root/xenon/xsdk
TOOLCHAIN ?= /root/xsdk-gcc/bin/powerpc-xsdk-elf-
CXX := $(TOOLCHAIN)g++
PYTHON ?= python3
ENGINE := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
PLATFORM := $(ENGINE)/platform/xbox360
GAME ?= $(error set GAME=<absolute game folder>)
OUT ?= $(error set OUT=<absolute output folder>)
OBJ := $(OUT)/obj
export TMPDIR := $(OUT)/tmp
$(shell mkdir -p "$(OBJ)" "$(TMPDIR)")

# FN_XBOX360 selects the backend's code paths (kept from the Fortnite360 origin); games test E360_XBOX360.
FLAGS := -mcpu=cell -fno-pic -O2 -g -MMD -MP -DFN_XBOX360 -I$(PLATFORM)/include -I$(PLATFORM) -I$(ENGINE)/include \
	-I$(OUT) -I$(XSDK)/include
CXXFLAGS := $(FLAGS) -std=c++23 -Wno-unused-function -Wno-unused-variable -Wno-unused-but-set-variable \
	-Wno-missing-field-initializers -Wno-deprecated-declarations -Wno-volatile $(GAME_CXXFLAGS)
LDFLAGS := -Wl,--wrap=xsdk_log_write,--wrap=xsdk_log_write_bytes -static -nostdlib -T $(XSDK)/src/xsdk.ld
LIBS := -Wl,--start-group $(XSDK)/build/libxsdk.a -lstdc++ -lc -lm -lgcc -Wl,--end-group

GAME_SOURCES := $(wildcard $(GAME)/*.cpp $(GAME)/src/*.cpp)
ENGINE_OBJS := $(OBJ)/e360_app.o $(OBJ)/e360_audio.o $(OBJ)/e360_draw2d.o $(OBJ)/e360_assets.o
PLATFORM_OBJS := $(OBJ)/xbox_main.o $(OBJ)/platform.o $(OBJ)/d3d9.o $(OBJ)/audio.o $(OBJ)/shaders.o $(OBJ)/async_log.o
GAME_OBJS := $(patsubst %.cpp,$(OBJ)/game_%.o,$(notdir $(GAME_SOURCES)))
OBJS := $(ENGINE_OBJS) $(PLATFORM_OBJS) $(GAME_OBJS)

all: $(OUT)/default.xex

$(OUT)/default.xex: $(OUT)/default.elf
	$(PYTHON) $(XSDK)/tools/elf2xex.py $< $@

$(OUT)/default.elf: $(OBJS)
	$(CXX) $(LDFLAGS) -Wl,-Map,$(OUT)/default.map -o $@ $(OBJS) $(LIBS)

$(OUT)/shader_bundle.inc $(OUT)/e360_shaders.gen.h &: $(wildcard $(GAME)/shaders/*) $(wildcard $(PLATFORM)/shaders/*) $(wildcard $(ENGINE)/shaders/*) $(ENGINE)/../tools/build_shaders.py
	$(PYTHON) $(ENGINE)/../tools/build_shaders.py --platform xbox360 --game $(GAME) --out $(OUT) --xost $(XSDK)/xenos-toolchain

$(OBJ)/e360_app.o: $(ENGINE)/src/app.cpp $(OUT)/e360_shaders.gen.h
	$(CXX) $(CXXFLAGS) -c $< -o $@
$(OBJ)/e360_audio.o: $(ENGINE)/src/audio.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@
$(OBJ)/e360_draw2d.o: $(ENGINE)/src/draw2d.cpp $(ENGINE)/src/internal.h
	$(CXX) $(CXXFLAGS) -c $< -o $@
$(OBJ)/e360_assets.o: $(ENGINE)/src/assets.cpp $(ENGINE)/src/internal.h
	$(CXX) $(CXXFLAGS) -c $< -o $@
$(OBJ)/shaders.o: $(PLATFORM)/shaders.cpp $(OUT)/shader_bundle.inc
	$(CXX) $(CXXFLAGS) -c $< -o $@
$(OBJ)/%.o: $(PLATFORM)/%.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

define GAME_RULE
$(OBJ)/game_$(notdir $(1:.cpp=.o)): $(1) $(OUT)/e360_shaders.gen.h
	$$(CXX) $$(CXXFLAGS) -c $$< -o $$@
endef
$(foreach s,$(GAME_SOURCES),$(eval $(call GAME_RULE,$(s))))

clean:
	rm -rf $(OBJ) $(OUT)/default.elf $(OUT)/default.xex $(OUT)/default.map $(OUT)/shader_bundle.inc $(OUT)/e360_shaders.gen.h

-include $(OBJS:.o=.d)
.PHONY: all clean
