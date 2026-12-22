###########################################################

ifeq (,$(PLATFORM))
PLATFORM=$(UNION_PLATFORM)
endif

ifeq (,$(PLATFORM))
	$(error please specify PLATFORM, eg. PLATFORM=tg5040 make)
endif

ifeq (,$(CROSS_COMPILE))
	$(error missing CROSS_COMPILE for this toolchain)
endif

###########################################################

ROOT = ../..
include $(ROOT)/workspace/$(PLATFORM)/platform/makefile.env
SDL?=SDL

###########################################################

TARGET = sequencerlab
INCDIR = -I. -I$(ROOT)/workspace/all/common/ -I$(ROOT)/workspace/$(PLATFORM)/platform/
SOURCE = main.c tap.c \
	$(ROOT)/workspace/all/common/utils.c \
	$(ROOT)/workspace/all/common/api.c \
	$(ROOT)/workspace/all/common/config.c \
	$(ROOT)/workspace/all/common/scaler.c \
	$(ROOT)/workspace/all/common/neo.c \
	$(ROOT)/workspace/all/common/feedback_audio.c \
	$(ROOT)/workspace/$(PLATFORM)/platform/platform.c

CC = $(CROSS_COMPILE)gcc
CFLAGS += $(OPT)
CFLAGS += $(INCDIR) -DPLATFORM=\"$(PLATFORM)\" -std=gnu99
LDFLAGS += -lmsettings -lpthread -lm

PRODUCT = build/$(PLATFORM)/$(TARGET).elf

all: $(PREFIX_LOCAL)/include/msettings.h
	mkdir -p build/$(PLATFORM)
	$(CC) $(SOURCE) -o $(PRODUCT) $(CFLAGS) $(LDFLAGS)

clean:
	rm -f $(PRODUCT)

$(PREFIX_LOCAL)/include/msettings.h:
	cd $(ROOT)/workspace/$(PLATFORM)/libmsettings && make
