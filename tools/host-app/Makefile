# Navi5 host app: the app's own sources built for this Mac. Use run.py.
# SPDX-License-Identifier: GPL-3.0-or-later
ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
APP := $(ROOT)/app
HOST := $(ROOT)/tools/host-app
OUT := $(ROOT)/build/host-app
PKGS := sdl3 freetype2 harfbuzz fribidi libpng libjpeg libwebp libavformat libavcodec libswresample libavutil libcurl

# Same list as app/Makefile, minus what the host replaces: the GPU runtime, libc
# gap fillers and fonts embedded with ELF directives.
SKIP := %/libc_fill.c %/jelly5_libc_stubs.c %/ui_assets.c %/evo_agc_runtime.c %/evo_agc_writer.c \
        %/evo_agc_shader_header.c %/evo_agc_transient_ring.c
SRC := $(filter-out $(SKIP),$(wildcard $(APP)/src/*.c $(APP)/src/*.cpp $(APP)/src/gfx/*.cpp $(APP)/src/ui/*.cpp \
       $(APP)/src/app/*.cpp $(APP)/src/subsonic/*.cpp $(APP)/src/platform/*.cpp $(APP)/src/jf/jf_http_avio.cpp \
       $(APP)/engine/src/*.c $(APP)/engine/pp/src/*.c $(APP)/engine/media/src/*.c $(APP)/engine/addons/src/cJSON.c)) \
       $(HOST)/gpu_gl.cpp $(HOST)/platform.cpp
OBJ := $(patsubst $(ROOT)/%,$(OUT)/obj/%.o,$(SRC))
INC := -I$(HOST)/shim $(addprefix -I$(APP)/,src third_party engine/include engine/pp/include engine/media/include \
       engine/addons/include engine/shaders/agc) $(shell pkg-config --cflags $(PKGS))
FLAGS := -O1 -g -Wall -Wno-unused-parameter -Wno-unused-function -Wno-unused-variable -Wno-unused-but-set-variable \
         -Wno-unused-private-field -Wno-gnu-folding-constant -DNUVIO_APP=1 -DEVO_NUVIO_EDITION=1 \
         -DNAVI5_BUILD_ID='"host"' -DJELLY5_VERSION='"host"' -DNAVI5_HOST_APP_DIR='"$(APP)"' \
         -DNAVI5_CA_BUNDLE='"$(APP)/assets/ca-bundle.pem"' $(INC)

$(OUT)/navi5-host: $(OBJ) $(OUT)/libnavi5paths.dylib
	@echo "link navi5-host"
	@clang++ $(OBJ) $(OUT)/libnavi5paths.dylib -Wl,-U,___ehdr_start -framework OpenGL \
	    $(shell pkg-config --libs $(PKGS)) -o $@
$(OUT)/libnavi5paths.dylib: $(HOST)/paths.c
	@mkdir -p $(OUT)
	@clang -O1 -Wall -dynamiclib -install_name $@ $< -o $@
$(OUT)/obj/app/src/main.cpp.o: FLAGS += -Dmain=navi5_main
$(OUT)/obj/%.c.o: $(ROOT)/%.c $(HOST)/Makefile
	@mkdir -p $(@D); echo "cc $*.c"
	@clang -std=gnu11 $(FLAGS) -MMD -c $< -o $@
$(OUT)/obj/%.cpp.o: $(ROOT)/%.cpp $(HOST)/Makefile
	@mkdir -p $(@D); echo "cc $*.cpp"
	@clang++ -std=c++17 $(FLAGS) -MMD -c $< -o $@
-include $(OBJ:.o=.d)
