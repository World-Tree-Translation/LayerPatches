# SPDX-License-Identifier: MIT
#
# layerpack needs a C compiler, make and zlib; nothing else.
#
#   make            builds layerpack (layerpack.exe on Windows)
#   make SAN=1      with the address and undefined behaviour sanitizers
#   make test       runs the tests (Python 3)

# make always defines CC, as "cc", which MinGW does not have
ifeq ($(origin CC),default)
CC	:= gcc
endif
WINDRES	?= windres
CFLAGS	?= -O2 -g
OUT	?= build
CFLAGS	+= -std=gnu11 -Wall -Wextra -D_FILE_OFFSET_BITS=64

# The public copy of this tool carries the files it shares with the application.
ifneq ($(wildcard shared/core.h),)
APP	:= shared
HOST	:= shared
else
APP	:= ../../source
HOST	:= ../host
endif
CPPFLAGS += -I. -I$(HOST) -I$(APP)
LDLIBS	+= -lz

ifeq ($(SAN),1)
CFLAGS	+= -fsanitize=address,undefined -fno-sanitize-recover=undefined
LDFLAGS	+= -fsanitize=address,undefined
endif

# Same decoders and rules as the application. They are copied because
# #include "common.h" must find the one of $(HOST), without libctru.
SHARED	:= bps blz paths
OBJS	:= $(patsubst %.c,$(OUT)/%.o,$(wildcard *.c)) \
	   $(OUT)/bps_diff.o $(SHARED:%=$(OUT)/shared/%.o)
BIN	:= layerpack

# asked to the compiler: some Windows shells do not define OS
ifneq ($(findstring mingw,$(shell $(CC) -dumpmachine)),)
CFLAGS	+= -D__USE_MINGW_ANSI_STDIO=1
LDFLAGS	+= -static -s
OBJS	+= $(OUT)/layerpack.res.o
BIN	:= layerpack.exe
endif

all: $(BIN)

$(BIN): $(OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(OUT)/%.o: %.c $(wildcard *.h) $(APP)/core.h | $(OUT)/shared
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(OUT)/bps_diff.o: $(HOST)/bps_diff.c | $(OUT)/shared
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(OUT)/shared/%.o: $(APP)/%.c $(APP)/core.h | $(OUT)/shared
	cp $< $(OUT)/shared/$*.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $(OUT)/shared/$*.c

$(OUT)/layerpack.res.o: layerpack.rc utf8.manifest | $(OUT)/shared
	$(WINDRES) -o $@ $<

$(OUT)/shared:
	mkdir -p $@

test: $(BIN)
	python3 test_layerpack.py ./$(BIN)

clean:
	rm -rf $(OUT) $(BIN)

.PHONY: all test clean
