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

TARGET = scraperui
INCDIR = -I. -I../common/ -I../scraper/ -I../../$(PLATFORM)/platform/
SOURCE = $(TARGET).c ../common/api.c ../common/cubic_resampler.c ../common/config.c ../common/neo.c ../common/feedback_audio.c ../common/utils.c ../common/scaler.c ../../$(PLATFORM)/platform/platform.c

PYTHON ?= python3

CC = $(CROSS_COMPILE)gcc
CFLAGS  += $(OPT)
CFLAGS  += $(INCDIR) -DPLATFORM=\"$(PLATFORM)\" -std=gnu99
LDFLAGS += -lmsettings

PRODUCT= build/$(PLATFORM)/$(TARGET).elf

.PHONY: all credentials clean

all: credentials $(PREFIX_LOCAL)/include/msettings.h
	mkdir -p build/$(PLATFORM)
	$(CC) $(SOURCE) -o $(PRODUCT) $(CFLAGS) $(LDFLAGS)

credentials:
	$(PYTHON) ../scraper/gen_credentials_header.py

clean:
	rm -f $(PRODUCT)

$(PREFIX_LOCAL)/include/msettings.h:
	cd ../../$(PLATFORM)/libmsettings && make
