# SPDX-License-Identifier: GPL-3.0-only
DEBUG ?= 0

ifeq ($(origin CC),default)
CC := gcc
endif
WINDRES ?= windres
TARGET := lumigtk.exe
BUILD_DIR := build/win
SRCS := src/win32/win_main.c src/win32/win_common.c \
	src/win32/win_settings.c src/win32/win_player.c \
	src/win32/win_importer.c src/win32/win_monet.c \
	src/win32/win_draw.c src/win32/win_dialogs.c \
	src/win32/win_queue.c src/win32/win_colorpicker.c \
	src/win32/win_audio_opt.c src/win32/win_covers.c \
	src/win32/win_lyrics.c src/win32/win_smtc.c \
	src/win32/win_playlists.c src/win32/win_audio_fx.c \
	src/win32/win_meta.c src/win32/win_backup.c \
	src/win32/win_sync.c src/win32/win_desktop.c \
	src/win32/win_poster.c
OBJS := $(patsubst src/win32/%.c,$(BUILD_DIR)/%.o,$(SRCS))
RES := $(BUILD_DIR)/lumigtk.res

CFLAGS += -std=c17 -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -Isrc/win32
ifeq ($(DEBUG),1)
CFLAGS += -g -O0 -Wall -Wextra -Wpedantic -Wshadow -Wformat=2 \
	-Wstrict-prototypes -Wmissing-prototypes -Wmissing-declarations \
	-Wundef -Wframe-larger-than=16384
else
CFLAGS += -O2 -Wall -Wextra -D_FORTIFY_SOURCE=2 -fstack-protector-strong
LDFLAGS += -s -Wl,--nxcompat -Wl,--dynamicbase -Wl,--high-entropy-va
endif
LDFLAGS += -municode -mwindows -static-libgcc
LDLIBS += -ld2d1 -ldwrite -lwindowscodecs -ldwmapi \
	-lmfplay -lmfplat -lmfuuid -lole32 -lshell32 -luuid \
	-ladvapi32 -luser32 -lgdi32 -lws2_32 -lbcrypt -lm

all: $(TARGET)

$(TARGET): $(OBJS) $(RES)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(OBJS): $(wildcard src/win32/*.h) | $(BUILD_DIR)

$(BUILD_DIR)/%.o: src/win32/%.c
	$(CC) $(CFLAGS) -c -o $@ $<

$(RES): data/lumigtk.rc data/lumigtk.ico | $(BUILD_DIR)
	$(WINDRES) -I data -O coff -o $@ $<

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

clean:
	rm -rf $(BUILD_DIR) $(TARGET)

.PHONY: all clean
