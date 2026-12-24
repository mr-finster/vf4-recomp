# Virtua Fighter 4 Evolution (NAOMI 2) recomp: headless tools for now (build/bin/vf4run, build/bin/opcheck).
# ROM-derived data lives in build/ and outside the repo, and is never committed.
CXX ?= clang++
CXXFLAGS ?= -std=c++20 -O3 -flto -g -Wall -Wno-unused-function
CXXFLAGS += $(EXTRA_CFLAGS)
# The SH-4's floating point must round each operation on its own (no fused multiply-adds), except where the
# reference fuses on purpose (fmac uses std::fma)
SH4_FLAGS = -ffp-contract=off
LDLIBS ?= -lz

OBJ ?= build/obj
# Profile-guided optimisation: `make pgo GAME=~/Downloads/vf4evoct.zip` trains on a scripted fight (the boot
# interpreted, the game recompiled) and writes build/vf4.profdata; builds after that use it. The profile holds
# only counts per line of our code, and stays in build/.
PROFDATA ?= build/vf4.profdata
ifneq ($(wildcard $(PROFDATA)),)
CXXFLAGS += -fprofile-instr-use=$(PROFDATA) -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date
endif
SOUND_SRC ?= src/naomi2/aica_sound.cpp
BIN ?= build/bin
objs = $(patsubst %.cpp,$(OBJ)/%.o,$(1))

CORE = src/sh4/sh4.cpp src/sh4/sh4_decode.cpp src/naomi2/board.cpp src/naomi2/romset.cpp src/naomi2/sched.cpp \
	src/naomi2/onchip.cpp src/naomi2/holly.cpp src/naomi2/cart.cpp src/naomi2/sega5881.cpp \
	src/naomi2/x76f100.cpp src/naomi2/maple.cpp src/naomi2/ta.cpp \
	src/naomi2/aica.cpp src/arm7/arm7.cpp src/arm7/arm7_jit.cpp $(SOUND_SRC) src/naomi2/gdrom.cpp src/naomi2/vf4_patch.cpp src/naomi2/vf4_settings.cpp src/naomi2/naomi_eeprom.cpp

# The recompiler (step 3) and SLJIT (BSD-2-Clause, third_party/sljit): C, built by the C++ compiler's driver
REC = src/rec/sh4_rec.cpp src/rec/vf4_map.cpp src/rec/disc_maps.cpp src/rec/vf4tuned_map.cpp src/rec/vf4evo_map.cpp \
	src/rec/vf4disc_map.cpp src/rec/vf4cart_map.cpp
SLJIT_OBJ = $(OBJ)/third_party/sljit/sljitLir.o
$(SLJIT_OBJ): third_party/sljit/sljitLir.c
	@mkdir -p $(dir $@)
	$(CXX) -x c -O2 -w -DSLJIT_CONFIG_AUTO=1 -c $< -o $@
$(OBJ)/src/rec/%.o: CXXFLAGS += -DSLJIT_CONFIG_AUTO=1

# GD-ROM discs (CHD images): libchdr (BSD-3-Clause), its FLAC decoder dr_flac (public domain / MIT-0) and the LZMA SDK
# (public domain), in third_party; zstd from the system (brew install zstd)
CHDR_C = $(wildcard third_party/libchdr/src/*.c) third_party/lzma/LzmaDec.c third_party/lzma/LzmaEnc.c \
	third_party/lzma/LzFind.c third_party/lzma/Alloc.c third_party/lzma/CpuArch.c
CHDR_OBJ = $(patsubst %.c,$(OBJ)/%.o,$(CHDR_C))
ZSTD_CFLAGS ?= $(shell pkg-config --cflags libzstd 2>/dev/null || echo -I/opt/homebrew/include)
ZSTD_LIBS ?= $(shell pkg-config --libs libzstd 2>/dev/null || echo -L/opt/homebrew/lib -lzstd)
CHDR_FLAGS = -Ithird_party/libchdr/include -Ithird_party/lzma $(ZSTD_CFLAGS) -DZ7_ST
$(OBJ)/third_party/libchdr/%.o $(OBJ)/third_party/lzma/%.o: CHDR_DUMMY :=
$(OBJ)/third_party/%.o: third_party/%.c
	@mkdir -p $(dir $@)
	$(CXX) -x c -O2 -w $(CHDR_FLAGS) -c $< -o $@
$(OBJ)/src/naomi2/gdrom.o: CXXFLAGS += $(CHDR_FLAGS)

RENDER = src/naomi2/render.cpp src/naomi2/ta_lists.cpp src/naomi2/elan_geom.cpp src/naomi2/pvr_tex.cpp \
	src/naomi2/pvr_raster.cpp src/naomi2/sdlgpu_raster.cpp
# The SDL GPU rasterizer (Vulkan; its shaders in sdlgpu_shaders.inc, made by tools/shaders/build.sh): everything
# that draws links SDL 3
$(OBJ)/src/naomi2/sdlgpu_raster.o: CXXFLAGS += $(SDL_CFLAGS)
# The Metal rasterizer (macOS): Objective-C++, linked into everything that draws. METAL=0 leaves it out (a build for
# another system made on a Mac: tools/win/build.sh)
METAL ?= $(if $(filter Darwin,$(shell uname)),1,0)
ifeq ($(METAL),1)
METAL_OBJ = $(OBJ)/src/naomi2/metal_raster.o
METAL_LIBS = -framework Metal -framework Foundation
$(OBJ)/src/naomi2/render.o: CXXFLAGS += -DVF4_METAL=1
endif
$(OBJ)/%.o: %.mm
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -fobjc-arc -MMD -MP -c $< -o $@

all: $(BIN)/vf4run $(BIN)/vf4shot $(BIN)/vf4frame $(BIN)/opcheck $(BIN)/armcheck $(BIN)/sndcheck $(BIN)/gdinfo

$(OBJ)/src/sh4/%.o: CXXFLAGS += $(SH4_FLAGS)

$(OBJ)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

# Netplay (src/net: VF1-VF3 Recomp's, game-neutral) and VF4's side of it
NET = src/net/session.cpp src/net/link.cpp src/net/room_link.cpp src/net/stun.cpp src/net/http.cpp src/net/watch.cpp
NETPLAY = $(NET) src/host/vf4_netplay.cpp src/host/looks.cpp
$(BIN)/vf4net: $(call objs,$(CORE) $(REC) $(NETPLAY) tools/vf4net.cpp) $(SLJIT_OBJ) $(CHDR_OBJ)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $^ $(LDLIBS) $(ZSTD_LIBS) -lpthread -o $@

# A watcher's own wider picture tried beside the match's (tools/widewatch.cpp)
$(BIN)/widewatch: $(call objs,$(CORE) $(REC) $(NETPLAY) $(RENDER) src/host/i18n.cpp src/host/text.cpp tools/widewatch.cpp) $(SLJIT_OBJ) $(METAL_OBJ) $(CHDR_OBJ)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $^ $(LDLIBS) $(ZSTD_LIBS) $(SDL_LIBS) $(METAL_LIBS) -lpthread -o $@

# A room match's way when the relay answers first: forwarders standing in for both ways, no servers
$(BIN)/relaytest: $(call objs,$(NET) tools/relaytest.cpp)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $^ $(LDLIBS) -lpthread -o $@

# watchpace: a watcher's pace simulated (src/net/watch.h's Spectator: the players' frames at their pace, the uploads
# late, its sound queue as vf4play's): the frames held, how close together, the sound queue's least. No ROM, no network
$(BIN)/watchpace: $(call objs,$(NET) tools/watchpace.cpp)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $^ $(LDLIBS) -lpthread -o $@

$(BIN)/vf4run: $(call objs,$(CORE) $(REC) tools/vf4run.cpp) $(SLJIT_OBJ) $(CHDR_OBJ)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $^ $(LDLIBS) $(ZSTD_LIBS) -o $@

$(BIN)/vf4shot: $(call objs,$(CORE) $(REC) $(RENDER) src/host/unlocks.cpp src/host/i18n.cpp src/host/text.cpp tools/vf4shot.cpp) $(SLJIT_OBJ) $(METAL_OBJ) $(CHDR_OBJ)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $^ $(LDLIBS) $(ZSTD_LIBS) $(SDL_LIBS) $(METAL_LIBS) -lpthread -o $@

$(BIN)/vf4preview: $(call objs,$(CORE) $(REC) $(RENDER) src/host/vf4_preview.cpp src/host/swatches.cpp tools/vf4preview.cpp) $(SLJIT_OBJ) $(METAL_OBJ) $(CHDR_OBJ)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $^ $(LDLIBS) $(ZSTD_LIBS) $(SDL_LIBS) $(METAL_LIBS) -lpthread -o $@

$(BIN)/vf4frame: $(call objs,$(RENDER) tools/vf4frame.cpp) $(METAL_OBJ)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $^ $(LDLIBS) $(SDL_LIBS) $(METAL_LIBS) -lpthread -o $@

# gpucheck: a graphics driver's 3D and the Sharp upscaler against the CPU's, no ROM (Direct3D 12 on WARP: tools/win/gpucheck.sh)
$(OBJ)/tools/gpucheck.o: CXXFLAGS += $(SDL_CFLAGS)
$(BIN)/gpucheck: $(call objs,$(RENDER) tools/gpucheck.cpp) $(METAL_OBJ)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $^ $(LDLIBS) $(SDL_LIBS) $(METAL_LIBS) -lpthread -o $@

# The player (needs SDL 3 and FreeType: brew install sdl3 freetype)
SDL_CFLAGS ?= $(shell pkg-config --cflags sdl3 2>/dev/null || echo -I/opt/homebrew/include)
SDL_LIBS ?= $(shell pkg-config --libs sdl3 2>/dev/null || echo -L/opt/homebrew/lib -lSDL3)
FT_CFLAGS ?= $(shell pkg-config --cflags freetype2 2>/dev/null || echo -I/opt/homebrew/include/freetype2)
FT_LIBS ?= $(shell pkg-config --libs freetype2 2>/dev/null || echo -L/opt/homebrew/lib -lfreetype)
# RmlUi (MIT, third_party/rmlui): the menus, as VF1-VF3 Recomp have them. Its core and the SDL backend, with FreeType.
RML_SRC = $(wildcard third_party/rmlui/Source/Core/*.cpp third_party/rmlui/Source/Core/*/*.cpp) \
	third_party/rmlui/Backends/RmlUi_Platform_SDL.cpp third_party/rmlui/Backends/RmlUi_Renderer_SDL.cpp
RML_CFLAGS = -DRMLUI_STATIC_LIB -DRMLUI_FONT_ENGINE_FREETYPE -DRMLUI_SDL_VERSION_MAJOR=3 -Ithird_party/rmlui/Include -Ithird_party/rmlui/Backends
$(OBJ)/third_party/rmlui/%.o: CXXFLAGS += $(RML_CFLAGS) $(FT_CFLAGS) $(SDL_CFLAGS) -w
$(OBJ)/src/host/%.o: CXXFLAGS += $(SDL_CFLAGS) $(RML_CFLAGS)
$(OBJ)/src/host/vf4_preview.o: CXXFLAGS += $(ZSTD_CFLAGS)
# The menus (shared with VF1-VF3 Recomp: menu, i18n; this game's strings: text, lang/)
HOST = src/host/vf4play.cpp src/host/vf4_preview.cpp src/host/boot_ahead.cpp src/host/wide_view.cpp src/host/customise.cpp src/host/looks.cpp src/host/unlocks.cpp src/host/card_art.cpp src/host/swatches.cpp src/host/item_names.cpp src/host/menu.cpp src/host/i18n.cpp src/host/text.cpp src/host/games.cpp \
	src/host/online.cpp src/host/online_room.cpp src/host/lan_list.cpp src/host/links.cpp $(NETPLAY)
# The version (git describe: the online handshake's), and the lobby the room codes use (VF1-VF3 Recomp's tools/lobby):
# its https address, .lobby-url's (one line, kept out of git) if unset, "none" for none (Online then offers only the
# matches by address)
VF4_VERSION ?= $(shell git describe --tags --always --dirty 2>/dev/null || echo dev)
VF4_DATE ?= $(shell git log -1 --format=%cs 2>/dev/null)
VF4_COMMIT ?= $(shell git rev-parse --short HEAD 2>/dev/null)
ifeq ($(strip $(VF_LOBBY_URL)),)
VF_LOBBY_URL := $(strip $(shell cat .lobby-url 2>/dev/null))
endif
# (a git worktree: the main checkout's .lobby-url, there kept as a link to VF1-VF3 Recomp's, the same lobby)
ifeq ($(strip $(VF_LOBBY_URL)),)
VF_LOBBY_URL := $(strip $(shell cat "$(shell git rev-parse --git-common-dir 2>/dev/null)/../.lobby-url" 2>/dev/null))
endif
ifeq ($(VF_LOBBY_URL),none)
VF_LOBBY_URL :=
endif
$(OBJ)/version.h: FORCE
	@mkdir -p $(OBJ)
	@printf '#define VF4_VERSION "%s"\n#define VF4_DATE "%s"\n#define VF4_COMMIT "%s"\n#define VF_LOBBY_URL "%s"\n' "$(VF4_VERSION)" "$(VF4_DATE)" "$(VF4_COMMIT)" "$(VF_LOBBY_URL)" > $@.tmp
	@cmp -s $@.tmp $@ && rm -f $@.tmp || mv $@.tmp $@
FORCE:
$(OBJ)/src/host/online.o $(OBJ)/src/host/vf4play.o: $(OBJ)/version.h
$(OBJ)/src/host/online.o $(OBJ)/src/host/vf4play.o: CXXFLAGS += -I$(OBJ)
# (PLAY_LDLIBS: the player's alone: Windows' fprintf a line at a time, crash_log.cpp)
$(BIN)/vf4play: $(call objs,$(CORE) $(REC) $(RENDER) $(HOST) $(RML_SRC)) $(SLJIT_OBJ) $(METAL_OBJ) $(CHDR_OBJ)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $^ $(LDLIBS) $(PLAY_LDLIBS) $(ZSTD_LIBS) $(SDL_LIBS) $(FT_LIBS) $(METAL_LIBS) -lpthread -o $@

# langtest (as VF1-VF3's): the strings' tables (src/host/lang): every ID in every language once, the same {places} as
# the English, each language's letters in the menus' fonts (tools/fonts/subset.py makes the CJK ones), the settings'
# language codes; no ROM, no window
$(BIN)/langtest: $(call objs,src/host/i18n.cpp src/host/text.cpp tools/langtest.cpp)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(SDL_LIBS) $(FT_LIBS)
$(OBJ)/tools/langtest.o: CXXFLAGS += $(FT_CFLAGS)

# crttest: CRT colours, brightness and gamma (src/host/crt_colours.h) on SDL's GPU, OpenGL or OpenGL ES 2 renderer
# (SDL_RENDER_DRIVER), each pixel against the CPU's arithmetic; a hidden window, no ROM
$(BIN)/crttest: $(call objs,tools/crttest.cpp)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(SDL_LIBS)
$(OBJ)/tools/crttest.o: CXXFLAGS += $(SDL_CFLAGS)

# The data folder (src/host/data_folder.h, the same file in VF1-VF4): the program's (portable) or the user data folder,
# and what's brought over; datafoldertest, every case, in make test
$(BIN)/vf4play: $(OBJ)/src/host/data_folder.o
$(BIN)/vf4play: $(OBJ)/src/host/crash_log.o   # (a crash's report in the log: Windows)
$(OBJ)/tools/datafoldertest.o: CXXFLAGS += $(SDL_CFLAGS)
$(BIN)/datafoldertest: $(call objs,src/host/data_folder.cpp tools/datafoldertest.cpp)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(SDL_LIBS)

# unlocktest: Game > Items earned by playing, every rank from 10th kyu to Champion (src/host/unlocks.h); no ROM
$(BIN)/unlocktest: $(call objs,src/host/unlocks.cpp src/host/i18n.cpp src/host/text.cpp tools/unlocktest.cpp)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(SDL_LIBS) $(FT_LIBS)

# cardsheet: the card panels' graphics on one sheet, every rank on its band and every digit (a game image from
# vf4shot's VF4_ROMDUMP; not in make test: it needs the player's game)
$(BIN)/cardsheet: $(call objs,src/host/card_art.cpp tools/cardsheet.cpp)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(SDL_LIBS)
$(OBJ)/tools/cardsheet.o: CXXFLAGS += $(SDL_CFLAGS)

# updatetest: the update check's versions compared and GitHub's answers read (src/host/update_check.h, VF1-VF3
# Recomp's); no network
$(BIN)/updatetest: $(call objs,tools/updatetest.cpp)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LDLIBS) -lpthread

# linktest: the game's links from the Online page on the web (src/host/links.h, VF1-VF3 Recomp's): only exactly their
# form taken; on Linux, a link handed from a second copy to the one running. No network, no window
$(BIN)/linktest: $(call objs,src/host/links.cpp tools/linktest.cpp)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $^ -o $@

# shadertest: the shaders given to SDL's renderer, their Direct3D 12 inputs named as it names them; no ROM
$(BIN)/shadertest: tools/shadertest.cpp src/host/crt_colours.h src/naomi2/sdlgpu_shaders.inc
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(SDL_CFLAGS) -Wno-unused $< -o $@ $(LDLIBS) $(SDL_LIBS)

# The menus' tests, from this tree's sources: langtest (the strings' tables and fonts), datafoldertest, unlocktest,
# updatetest, linktest; and armcheck --smc (the ARM7's compiled code on code that rewrites itself)
# stretchtest: an online match's sound faster or slower with its pitch kept (src/host/sound_stretch.h); --rate: the old
# way, the device's rate, which must fail (its canary)
$(BIN)/stretchtest: tools/stretchtest.cpp src/host/sound_stretch.h
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $< -o $@

# padseatstest: which player holds which pad as they come and go (src/host/pad_seats.h, VF1-VF3 Recomp's)
$(BIN)/padseatstest: tools/padseatstest.cpp src/host/pad_seats.h
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $< -o $@

# texversiontest: every decoded texture's version its own, with the caches decoding at once on their own threads
$(BIN)/texversiontest: tools/texversiontest.cpp src/naomi2/pvr_tex.cpp src/naomi2/render_scene.h
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -pthread tools/texversiontest.cpp src/naomi2/pvr_tex.cpp -o $@

test: $(BIN)/texversiontest $(BIN)/langtest $(BIN)/datafoldertest $(BIN)/unlocktest $(BIN)/updatetest $(BIN)/shadertest $(BIN)/linktest $(BIN)/armcheck $(BIN)/stretchtest $(BIN)/padseatstest
	$(BIN)/langtest
	$(BIN)/datafoldertest
	$(BIN)/unlocktest $(BIN)
	$(BIN)/updatetest
	$(BIN)/shadertest
	$(BIN)/linktest $(BIN)
	$(BIN)/armcheck --smc
	$(BIN)/stretchtest > /dev/null
	$(BIN)/stretchtest --rate > /dev/null; test $$? -eq 1
	$(BIN)/padseatstest
	$(BIN)/texversiontest

$(BIN)/gdinfo: $(call objs,src/naomi2/gdrom.cpp src/naomi2/romset.cpp tools/gdinfo.cpp) $(CHDR_OBJ)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $^ $(LDLIBS) $(ZSTD_LIBS) -o $@

$(BIN)/opcheck: $(call objs,src/sh4/sh4_decode.cpp tools/opcheck.cpp)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $^ -o $@

$(BIN)/armcheck: $(call objs,src/arm7/arm7.cpp src/arm7/arm7_jit.cpp tools/armcheck.cpp) $(SLJIT_OBJ)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $^ -o $@

# tools/sndcheck.cpp includes src/naomi2/aica_sound.cpp itself (with path counters)
$(BIN)/sndcheck: $(call objs,tools/sndcheck.cpp) $(SLJIT_OBJ)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $^ -o $@

GAME ?= $(HOME)/Downloads/vf4evoct.zip
# The other versions are profiled too when their zips are here (Final Tuned, a disc, needs its .chd beside it): a
# profile from all three runs the games 3-7% faster than one from the Evolution cart alone
PGO_ROMS ?= $(HOME)/Downloads/vf4-roms
PGO_MORE = $(wildcard $(PGO_ROMS)/vf4tuned.zip $(PGO_ROMS)/vf4cart.zip)
pgo:
	rm -rf build/pgo-gen $(PROFDATA)
	$(MAKE) OBJ=build/pgo-gen/obj BIN=build/pgo-gen/bin PROFDATA=none EXTRA_CFLAGS=-fprofile-instr-generate \
		LDLIBS="-lz -fprofile-instr-generate" build/pgo-gen/bin/vf4run
	LLVM_PROFILE_FILE=build/pgo-gen/run.profraw build/pgo-gen/bin/vf4run --rec --game $(GAME) --fields 3600 \
		--script tools/scripts/coin-akira.txt > /dev/null
	for z in $(PGO_MORE); do LLVM_PROFILE_FILE=build/pgo-gen/$$(basename $$z .zip).profraw build/pgo-gen/bin/vf4run \
		--rec --net-patch --game $$z --fields 5000 --script tools/scripts/coin-akira.txt > /dev/null || exit 1; done
	xcrun llvm-profdata merge -o $(PROFDATA) build/pgo-gen/*.profraw
	rm -rf $(OBJ) $(BIN)

clean:
	rm -rf build

-include $(shell find $(OBJ) -name '*.d' 2>/dev/null)

.PHONY: all clean pgo FORCE test
