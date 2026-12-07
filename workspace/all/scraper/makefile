###########################################################

ifeq (,$(PLATFORM))
PLATFORM=$(UNION_PLATFORM)
endif

ifeq (,$(PLATFORM))
	$(error please specify PLATFORM, eg. PLATFORM=trimui make)
endif

ifeq (,$(CROSS_COMPILE))
	$(error missing CROSS_COMPILE for this toolchain)
endif

###########################################################

include ../../$(PLATFORM)/platform/makefile.env
SDL?=SDL

###########################################################

TARGET = scraper
INCDIR = -I. -I../common/ -I../../$(PLATFORM)/platform/
SOURCE = $(TARGET).c screenscraper.c ../common/utils.c ../common/http.c

CC = $(CROSS_COMPILE)gcc
CFLAGS  += $(OPT)
CFLAGS  += $(INCDIR) -DPLATFORM=\"$(PLATFORM)\" -std=gnu99
ifeq ($(UNAME_S),Linux)
# The shared toolchain flags pull in SDL_image/SDL_ttf/GLES for the UI apps;
# a CLI only needs the libraries it actually references.
LDFLAGS := -Wl,--as-needed $(LDFLAGS)
endif
ifneq ($(PLATFORM), desktop)
LDFLAGS += -Wl,-rpath,/mnt/SDCARD/.system/$(PLATFORM)/lib
endif
LDFLAGS += -lz -lcrypto

PRODUCT= build/$(PLATFORM)/$(TARGET).elf

all:
	mkdir -p build/$(PLATFORM)
	$(CC) $(SOURCE) -o $(PRODUCT) $(CFLAGS) $(LDFLAGS)
clean:
	rm -f $(PRODUCT)
