# SPDX-License-Identifier: GPL-2.0-or-later
# fxsd. API = a copy of the Silicon Labs ProSLIC API (src/, inc/, patch_files/), which is NOT
# part of this tree (proprietary); our config_inc/ replaces its kernel-only config headers.
CC ?= cc
API ?= api

API_SRC := $(API)/src/proslic.c $(API)/src/si_voice.c $(API)/src/si_voice_version.c \
	$(API)/src/si3228x_intf.c $(API)/src/si3228x_LCCB_constants.c \
	$(API)/patch_files/si3228x_patch_A_2017MAY26.c
OUR_SRC := fxsd.c spidev_ctrl.c pcmclock.c

CFLAGS ?= -O2 -g
CFLAGS += -DSI3228X -I$(API)/inc -Iconfig_inc -I.
API_CFLAGS := -w
OUR_CFLAGS := -Wall -Wextra -Wno-unused-parameter
LDLIBS += -lasound -lpthread

OBJ := $(patsubst %.c,build/%.o,$(notdir $(API_SRC) $(OUR_SRC)))

fxsd: $(OBJ)
	$(CC) $(LDFLAGS) -o $@ $(OBJ) $(LDLIBS)

build/%.o: $(API)/src/%.c | build
	$(CC) $(CFLAGS) $(API_CFLAGS) -c -o $@ $<
build/%.o: $(API)/patch_files/%.c | build
	$(CC) $(CFLAGS) $(API_CFLAGS) -c -o $@ $<
build/%.o: %.c | build
	$(CC) $(CFLAGS) $(OUR_CFLAGS) -c -o $@ $<

build:
	mkdir -p build

clean:
	rm -rf build fxsd

.PHONY: clean
