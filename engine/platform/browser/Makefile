# Engine360 browser build (Emscripten, WebGL2 + Web Audio, inside WSL with emsdk active). Normally run through
# tools/build.sh browser <game>.   make -f engine/platform/browser/Makefile GAME=/abs/game OUT=/abs/out
# Output: $(OUT)/game.js, game.wasm, index.html (+ data/ copied by build.sh). Serve with COOP/COEP headers
# (threads need SharedArrayBuffer); see docs/PLATFORMS.md.
CXX := em++
OPT ?= -O2
PYTHON ?= python3
ENGINE := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
PLATFORM := $(ENGINE)/platform/browser
GAME ?= $(error set GAME=<absolute game folder>)
OUT ?= $(error set OUT=<absolute output folder>)
OBJ := $(OUT)/obj
$(shell mkdir -p "$(OBJ)")

COMPILE := $(OPT) -std=c++17 -pthread -MMD -MP -DFN_BROWSER -Wno-unused-function -Wno-unused-variable \
	-I$(PLATFORM)/include -I$(ENGINE)/platform/xbox360/include -I$(ENGINE)/include -I$(OUT) $(GAME_CXXFLAGS)
LINK := -sMIN_WEBGL_VERSION=2 -sMAX_WEBGL_VERSION=2 -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=134217728 \
	-sMAXIMUM_MEMORY=2147483648 -sSTACK_SIZE=4194304 -sASYNCIFY=1 -sASYNCIFY_STACK_SIZE=1048576 -sPROXY_TO_PTHREAD=1 \
	-sPTHREAD_POOL_SIZE=4 -sOFFSCREENCANVAS_SUPPORT=1 -sEXIT_RUNTIME=0 -sENVIRONMENT=web,worker -sFORCE_FILESYSTEM=1

GAME_SOURCES := $(wildcard $(GAME)/*.cpp $(GAME)/src/*.cpp)
OBJS := $(OBJ)/e360_app.o $(OBJ)/e360_audio.o $(OBJ)/e360_draw2d.o $(OBJ)/e360_assets.o $(OBJ)/platform.o $(OBJ)/webgl.o $(OBJ)/audio.o \
	$(patsubst %.cpp,$(OBJ)/game_%.o,$(notdir $(GAME_SOURCES)))

all: $(OUT)/game.js $(OUT)/index.html

$(OUT)/game.js: $(OBJS)
	$(CXX) $(OPT) -pthread $(OBJS) $(LINK) $(if $(wildcard $(OUT)/data/*),--preload-file $(OUT)/data@/game/data) -o $@

$(OUT)/index.html: $(PLATFORM)/shell.html
	cp $< $@

$(OUT)/shader_bundle.inc $(OUT)/e360_shaders.gen.h &: $(wildcard $(GAME)/shaders/*) $(wildcard $(ENGINE)/shaders/*) $(ENGINE)/../tools/build_shaders.py
	$(PYTHON) $(ENGINE)/../tools/build_shaders.py --platform browser --game $(GAME) --out $(OUT)

$(OBJ)/e360_app.o: $(ENGINE)/src/app.cpp $(OUT)/e360_shaders.gen.h
	$(CXX) $(COMPILE) -c $< -o $@
$(OBJ)/e360_audio.o: $(ENGINE)/src/audio.cpp
	$(CXX) $(COMPILE) -c $< -o $@
$(OBJ)/e360_draw2d.o: $(ENGINE)/src/draw2d.cpp $(ENGINE)/src/internal.h
	$(CXX) $(COMPILE) -c $< -o $@
$(OBJ)/e360_assets.o: $(ENGINE)/src/assets.cpp $(ENGINE)/src/internal.h
	$(CXX) $(COMPILE) -c $< -o $@
$(OBJ)/webgl.o: $(PLATFORM)/webgl.cpp $(OUT)/shader_bundle.inc
	$(CXX) $(COMPILE) -c $< -o $@
$(OBJ)/%.o: $(PLATFORM)/%.cpp
	$(CXX) $(COMPILE) -c $< -o $@

define GAME_RULE
$(OBJ)/game_$(notdir $(1:.cpp=.o)): $(1) $(OUT)/e360_shaders.gen.h
	$$(CXX) $$(COMPILE) -c $$< -o $$@
endef
$(foreach s,$(GAME_SOURCES),$(eval $(call GAME_RULE,$(s))))

-include $(OBJS:.o=.d)
.PHONY: all
