# Builds one EBOOT.PBP. Normally run through build.sh, which sets these:
#   GAME   ruby or sapphire
#   ROM    path to the .gba file to embed
#   GPSP   path to the gpSP source tree
TARGET := pokeruby-psp
CORE_DIR := $(GPSP)
HAVE_DYNAREC := 1
CPU_ARCH := mips
include $(GPSP)/Makefile.common

OBJDIR := build
SRCS := $(SOURCES_C) $(SOURCES_CC) $(SOURCES_ASM)
OBJS := $(OBJDIR)/main.o $(patsubst $(GPSP)/%,$(OBJDIR)/gpsp/%.o,$(SRCS))

DEFINES := -DPSP -DMIPS_ARCH -DHAVE_DYNAREC -DMIPS_HAS_R2_INSTS -DSMALL_TRANSLATION_CACHE \
           -DUSE_XBGR1555_FORMAT -DROM_BUFFER_SIZE=16 \
           -D__LIBRETRO__ -DINLINE=inline -DNDEBUG \
           -DHAVE_STRINGS_H -DHAVE_STDINT_H -DHAVE_INTTYPES_H $(EXTRA_DEFINES)
CFLAGS := -O3 -G0 -fomit-frame-pointer -ffast-math $(DEFINES) $(INCFLAGS)
CXXFLAGS := $(CFLAGS) -fno-exceptions -fno-rtti
ASFLAGS := $(CFLAGS) -Wa,-I$(GPSP)
LIBS := -lpspgu -lpspaudio -lpsppower -lpsprtc -lm

BUILD_PRX := 1
PSP_FW_VERSION := 600
PSP_LARGE_MEMORY := 1

EXTRA_TARGETS := EBOOT.PBP
PSP_EBOOT_TITLE := $(if $(filter ruby,$(GAME)),Pokemon Ruby Version,Pokemon Sapphire Version)
PSP_EBOOT_SFO := $(OBJDIR)/$(GAME).SFO
PSP_EBOOT := EBOOT.PBP
PSP_EBOOT_ICON := assets/$(GAME)_ICON0.png
PSP_EBOOT_PIC1 := assets/$(GAME)_PIC1.png
PSP_EBOOT_PSAR := $(ROM)

PSPSDK := $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak

$(OBJDIR)/main.o: main.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -Wall -Wextra -c $< -o $@
$(OBJDIR)/gpsp/%.c.o: $(GPSP)/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@
$(OBJDIR)/gpsp/%.cc.o: $(GPSP)/%.cc
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -c $< -o $@
$(OBJDIR)/gpsp/%.S.o: $(GPSP)/%.S
	@mkdir -p $(@D)
	$(CC) $(ASFLAGS) -c $< -o $@
