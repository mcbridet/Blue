CC ?= cc
CXX ?= c++
CFLAGS ?= -O3 -g
# The libraries in third_party/ are C of their own, built without Blue's warnings (THIRD_SRC below)
THIRD_CFLAGS := $(filter-out -W%,$(CFLAGS)) -w
CFLAGS += -std=c11 -Wall -Wextra -Wpedantic -D_DEFAULT_SOURCE
# The menu (src/ui.cpp) and Dear ImGui (third_party/imgui, built without our warnings): C++, without exceptions or RTTI
CXXFLAGS ?= -O3 -g
IMGUI_FLAGS := -std=c++17 -fno-exceptions -fno-rtti -DIMGUI_DISABLE_OBSOLETE_FUNCTIONS \
	       -DIMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS -Ithird_party/imgui
LDFLAGS ?= -g
BUILD := build

LIB_SRC := src/adb.c src/audio.c src/audiodec.c src/burgundy.c src/bootinfo.c src/browser.c src/raster.c src/rave.c src/cdaudio.c src/cdformats.c src/cdimage.c src/cdrom.c src/chooser.c src/clip.c src/clock.c src/cuda.c src/dbdma.c src/density.c src/devtree.c src/display.c src/disk.c src/dmg.c src/drives.c src/env.c src/floppy.c src/font.c src/gl.c src/glarray.c src/glattrib.c src/gleval.c src/glfront.c src/gllight.c src/gllist.c src/glpixel.c src/glselect.c src/gltest.c src/gltex.c src/glu.c src/glunurbs.c src/glutess.c src/gpu.c src/hfs.c src/hfsplus.c src/hfsread.c src/hostlib.c src/icon.c src/install.c src/isp.c src/jit.c src/jit_a64.c src/jit_x86.c src/launcher.c src/lpr.c src/lzss.c src/machinecfg.c src/macio.c src/mem.c src/mic.c src/mmio.c src/modem.c src/modemnet.c src/mp.c src/ndrv.c src/net.c src/nk.c src/nvram.c src/ofnvram.c src/ohci.c src/opengl.c src/parcels.c src/pad.c src/pci.c src/perf.c src/physmap.c src/pippin.c src/png.c src/ppc.c src/ppc_fp.c src/printdialog.c src/printer.c src/priv.c src/putaway.c src/region.c src/rom.c src/rsrc.c src/rtas.c src/scc.c src/seamless.c src/seamless_linux.c src/serial.c src/settings.c src/share.c src/startup.c src/surface.c src/tools.c src/usb.c src/usbhost.c src/usbmouse.c src/usbmsd.c src/via.c src/video.c src/welcome.c src/wheel.c
IMGUI_SRC := third_party/imgui/imgui.cpp third_party/imgui/imgui_draw.cpp third_party/imgui/imgui_tables.cpp third_party/imgui/imgui_widgets.cpp
# CD and disk image formats: libchdr (MAME's CHD, with the LZMA decoder, miniz and zstd's decoder it carries),
# bzip2, lzfse's decoder, the LZMA SDK's LZMA2 decoder (for xz), dr_mp3 and stb_vorbis (dr_flac is libchdr's), and
# SGI's tessellator (libtess) for OpenGLUtility
CHDR_SRC := $(addprefix third_party/libchdr/src/libchdr_,bitstream.c cdrom.c chd.c codec_avhuff.c codec_cdfl.c \
	    codec_cdlz.c codec_cdzl.c codec_cdzs.c codec_flac.c codec_huff.c codec_lzma.c codec_zlib.c codec_zstd.c \
	    flac.c huffman.c) third_party/libchdr/deps/lzma-26.02/src/LzmaDec.c \
	    third_party/libchdr/deps/miniz-3.1.2/miniz.c third_party/libchdr/deps/zstd-1.5.7/zstddeclib.c
THIRD_SRC := $(CHDR_SRC) $(addprefix third_party/bzip2/,blocksort.c bzlib.c compress.c crctable.c decompress.c \
	     huffman.c randtable.c) $(addprefix third_party/lzfse/,lzfse_decode.c lzfse_decode_base.c lzfse_fse.c \
	     lzvn_decode_base.c) third_party/lzma/LzmaDec.c third_party/lzma/Lzma2Dec.c third_party/dr_libs/dr_mp3.c \
	     third_party/stb/stb_vorbis.c $(addprefix third_party/libtess/,dict.c geom.c memalloc.c mesh.c normal.c \
	     priorityq.c render.c sweep.c tess.c tessmono.c)
THIRD_H := $(shell find third_party -name '*.h' -not -path '*/imgui/*')
# (miniz without what Blue doesn't use, the same everywhere it's included; bzip2 without stdio; libchdr's own
# settings, but for dr_flac, which cue sheets' FLAC tracks use too: with its checks and binary-search seeking)
THIRD_DEFS := -DMINIZ_NO_ARCHIVE_APIS -DMINIZ_NO_DEFLATE_APIS -DMINIZ_NO_STDIO -DMINIZ_NO_TIME \
	      -DMINIZ_NO_ZLIB_COMPATIBLE_NAMES -DBZ_NO_STDIO
LIB_SRC += src/oldworld.c src/sound7.c src/imagewriter.c
LIB_SRC += src/vmx_int.c src/vmx_fp.c src/vmx_perm.c
LIB_OBJ := $(LIB_SRC:src/%.c=$(BUILD)/%.o) $(BUILD)/ui.o $(IMGUI_SRC:third_party/imgui/%.cpp=$(BUILD)/imgui/%.o) \
	   $(THIRD_SRC:%.c=$(BUILD)/%.o)
TEST_SRC := $(filter-out tests/libusb_mock.c,$(wildcard tests/*.c))
TEST_OBJ := $(TEST_SRC:tests/%.c=$(BUILD)/tests/%.o)

# (src/version.h's)
VERSION := $(shell sed -n 's/^\#define BLUE_VERSION "\(.*\)"/\1/p' src/version.h)

all: $(BUILD)/blue

HOST_OS := $(shell uname -s)
ifeq ($(HOST_OS),Haiku)
# dlopen is in libroot; sockets and BSD extensions have separate libraries.
HOST_LIBS := -lnetwork -lbsd -lbe
LIB_OBJ += $(BUILD)/window_haiku.o
.PHONY: hpkg
hpkg: $(BUILD)/blue $(BUILD)/haiku-icon
	sh tools/package-haiku.sh $(BUILD) $(VERSION)

$(BUILD)/haiku-icon: tools/haiku-icon.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -std=c++17 -Wall -Wextra -o $@ $< -ltranslation -lbe
else
HOST_LIBS := -ldl
endif

# On macOS, an Info.plist in the executable names the program Blue (in the menu bar and the Dock) and says why
# it asks for the microphone, the file chooser is AppKit's (src/chooser_mac.m), the menu bar Blue's own
# (src/menubar_mac.m), the microphone's permission AVFoundation's (src/mic_mac.m), a printed job's dialog PDFKit's
# (src/printdialog_mac.m), displays' physical sizes are
# CoreGraphics' (src/density.c), and Blue.app's libraries are found in its Frameworks (src/hostlib.c, and @rpath
# for theirs). The oldest macOS it runs on is MACOSX_DEPLOYMENT_TARGET's. The USB devices macOS's own drivers
# have are taken by Blue's USB helper, blue-usb-helper, beside Blue (src/usbhelper.h), started as root with
# Authorization Services (src/usbremote.c).
ifeq ($(HOST_OS),Darwin)
export MACOSX_DEPLOYMENT_TARGET ?= 11.0
INFO_PLIST := $(BUILD)/Info.plist
INFO_PLIST_FLAGS := -Wl,-sectcreate,__TEXT,__info_plist,$(INFO_PLIST) -Wl,-rpath,@executable_path/../Frameworks
OBJCFLAGS ?= -O2 -g
LIB_OBJ += $(BUILD)/chooser_mac.o $(BUILD)/menubar_mac.o $(BUILD)/mic_mac.o $(BUILD)/printdialog_mac.o $(BUILD)/seamless_mac.o $(BUILD)/usbproto.o $(BUILD)/usbremote.o
HOST_LIBS += -framework AppKit -framework AVFoundation -framework CoreGraphics -framework IOKit -framework CoreFoundation \
	     -framework PDFKit -framework QuartzCore -framework Security
USB_HELPER := $(BUILD)/blue-usb-helper
USB_HELPER_OBJ := $(BUILD)/usbhelper_main.o $(BUILD)/usbhelper.o $(BUILD)/usbproto.o $(BUILD)/usbhost.o $(BUILD)/usb.o \
		  $(BUILD)/hostlib.o
TEST_OBJ += $(BUILD)/usbhelper.o $(BUILD)/tests/test_seamless_mac.o
endif

all: $(USB_HELPER)

$(BUILD)/blue: $(BUILD)/main.o $(LIB_OBJ) $(INFO_PLIST)
	$(CXX) $(LDFLAGS) $(INFO_PLIST_FLAGS) -o $@ $(BUILD)/main.o $(LIB_OBJ) -lm -lpthread $(HOST_LIBS)

# (C only: libusb, and IOKit for the devices' names)
$(BUILD)/blue-usb-helper: $(USB_HELPER_OBJ)
	$(CC) $(LDFLAGS) -o $@ $(USB_HELPER_OBJ) -ldl -lpthread -framework IOKit -framework CoreFoundation

# art/Info.plist with the version and the oldest macOS filled in
$(BUILD)/Info.plist: art/Info.plist src/version.h | $(BUILD)
	sed -e 's/@VERSION@/$(VERSION)/g' -e 's/@MACOS@/$(MACOSX_DEPLOYMENT_TARGET)/g' art/Info.plist > $@

# Blue.app (build/Blue.app), with SDL2 and libslirp and what they need from DEPS (Homebrew's prefix, or
# tools/macos-deps.sh's), ad-hoc signed; and Blue-<arch>.dmg (arm64, x86_64), with it and a link to Applications.
# With GS (tools/build-ghostscript.sh's prefix) it carries Ghostscript too, to make PDFs of what Mac OS prints
DEPS ?= $(shell brew --prefix 2>/dev/null)
GS ?=
app: $(BUILD)/blue $(INFO_PLIST) $(USB_HELPER)
	tools/package-macos.sh app $(BUILD)/blue $(INFO_PLIST) "$(DEPS)" $(BUILD)/Blue.app $(GS)

dmg: app
	tools/package-macos.sh dmg $(BUILD)/Blue.app $(BUILD)/Blue-$$(lipo -archs $(BUILD)/blue).dmg

# Ghostscript for a Blue built from source, as build/ghostscript/gs, which build/blue finds beside itself (what Blue.app
# and the AppImages carry, from tools/build-ghostscript.sh): without one the Mac's printing is kept as PostScript only
ghostscript:
	tools/build-ghostscript.sh $(BUILD)/gs
	mkdir -p $(BUILD)/ghostscript
	cp $(BUILD)/gs/ghostscript/gs $(BUILD)/ghostscript/gs

# Blue-<arch>.AppImage (Linux): see tools/package-linux.sh
appimage:
	tools/package-linux.sh

# Bootable images that start straight into Blue (build/os/blue-x86_64.img, build/os/blue-rpi5.img), built by
# Buildroot in a podman container: see os/README.md
os-x86_64:
	os/build.sh x86_64

os-rpi5:
	os/build.sh rpi5

version:
	@echo $(VERSION)

$(BUILD)/blue-tests: $(TEST_OBJ) $(LIB_OBJ) $(BUILD)/libusb-mock.so $(USB_HELPER)
	$(CXX) $(LDFLAGS) -o $@ $(TEST_OBJ) $(LIB_OBJ) -lm -lpthread $(HOST_LIBS)

# A stand-in for libusb-1.0 (tests/libusb_mock.c) that the tests load in its place
$(BUILD)/libusb-mock.so: tests/libusb_mock.c src/usb.c src/usbmsd.c $(wildcard src/*.h) | $(BUILD)
	$(CC) $(CFLAGS) -fPIC -shared -o $@ tests/libusb_mock.c src/usb.c src/usbmsd.c -lpthread

$(BUILD)/%.o: src/%.c $(wildcard src/*.h src/*.inc) | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/%.o: src/%.m $(wildcard src/*.h) | $(BUILD)
	$(CC) $(OBJCFLAGS) -fobjc-arc -Wall -Wextra -c -o $@ $<

$(BUILD)/tests/%.o: tests/%.m $(wildcard src/*.h tests/*.h) | $(BUILD)/tests
	$(CC) $(OBJCFLAGS) -fobjc-arc -Wall -Wextra -c -o $@ $<

$(BUILD)/%.o: src/%.cpp $(wildcard src/*.h third_party/imgui/*.h) | $(BUILD)
	$(CXX) $(CXXFLAGS) $(IMGUI_FLAGS) -Wall -Wextra -c -o $@ $<

$(BUILD)/imgui/%.o: third_party/imgui/%.cpp $(wildcard third_party/imgui/*.h) | $(BUILD)/imgui
	$(CXX) $(filter-out -Werror,$(CXXFLAGS)) $(IMGUI_FLAGS) -c -o $@ $<

$(BUILD)/third_party/%.o: third_party/%.c $(THIRD_H)
	@mkdir -p $(@D)
	$(CC) $(THIRD_CFLAGS) $(THIRD_DEFS) -c -o $@ $<

$(BUILD)/third_party/libchdr/src/libchdr_flac.o: THIRD_DEFS += -DVERIFY_BLOCK_CRC=0
# (libtess is K&R-era C, whose empty parameter lists C23 reads as (void); its GL/glu.h is Blue's, before any system's)
$(BUILD)/third_party/libtess/%.o: THIRD_DEFS += -std=gnu11 -Ithird_party/libtess

$(BUILD)/audiodec.o $(BUILD)/cdformats.o $(BUILD)/dmg.o: $(THIRD_H)
$(BUILD)/audiodec.o $(BUILD)/cdformats.o $(BUILD)/dmg.o: CFLAGS += $(THIRD_DEFS)

$(BUILD)/tests/%.o: tests/%.c $(wildcard src/*.h tests/*.h) | $(BUILD)/tests
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD) $(BUILD)/tests $(BUILD)/imgui:
	mkdir -p $@

test: $(BUILD)/blue-tests
	./$(BUILD)/blue-tests

clean:
	rm -rf $(BUILD)

.PHONY: all test clean app dmg appimage os-x86_64 os-rpi5 ghostscript version

# FP emulation reads the host's IEEE flags and uses dynamic rounding modes
$(BUILD)/ppc_fp.o: CFLAGS += -frounding-math
