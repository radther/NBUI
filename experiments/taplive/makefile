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

TARGET = taplive
CC = $(CROSS_COMPILE)gcc
CFLAGS += $(OPT)
CFLAGS += -I. -DPLATFORM=\"$(PLATFORM)\" -std=gnu99 -O3 -ffp-contract=off
LDFLAGS += -lpthread -lm

PRODUCT = build/$(PLATFORM)/$(TARGET).elf

all:
	mkdir -p build/$(PLATFORM)
	$(CC) main.c tap.c -o $(PRODUCT) $(CFLAGS) $(LDFLAGS)

check:
	$(CC) $(CFLAGS) check.c tap.c -lm -o build/check

clean:
	rm -f $(PRODUCT) build/check
