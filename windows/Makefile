# SPDX-License-Identifier: GPL-3.0-only
APP_ID := dev.lumigtk.app
PREFIX ?= /usr/local
DEBUG ?= 0

ifeq ($(OS),Windows_NT)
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
	src/win32/win_playlists.c
OBJS := $(patsubst src/win32/%.c,$(BUILD_DIR)/%.o,$(SRCS))
RES := $(BUILD_DIR)/lumigtk.res
CFLAGS += -std=c17 -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -Isrc/win32
ifeq ($(DEBUG),1)
CFLAGS += -g -O0 -Wall -Wextra -Wpedantic -Wshadow -Wformat=2 \
	-Wstrict-prototypes -Wmissing-prototypes -Wmissing-declarations \
	-Wundef
else
CFLAGS += -O2 -Wall -Wextra
LDFLAGS += -s
endif
LDFLAGS += -municode -mwindows -static-libgcc
LDLIBS += -ld2d1 -ldwrite -lwindowscodecs -ldwmapi \
	-lmfplay -lmfplat -lmfuuid -lole32 -lshell32 -luuid \
	-lwinhttp -ladvapi32 -luser32 -lgdi32 -lm
else
CC ?= cc
TARGET := lumigtk
SRCS := src/main.c src/common.c src/settings.c src/player.c src/importer.c \
	src/monet.c src/queue.c src/audio_opt.c src/covers.c src/lyrics.c \
	src/playlists.c src/widgets.c src/dialogs_gtk.c
OBJS := $(SRCS:.c=.o)
PKGS := gtk4 gstreamer-1.0 gdk-pixbuf-2.0
CFLAGS += -std=gnu17 $(shell pkg-config --cflags $(PKGS))
ifeq ($(DEBUG),1)
CFLAGS += -g -O0 -Wall -Wextra -Wpedantic -Wshadow -Wformat=2 \
	-Wstrict-prototypes -Wmissing-prototypes -Wmissing-declarations \
	-Wundef -Wno-unused-parameter
else
CFLAGS += -O2 -Wall -Wextra -Wno-unused-parameter
endif
LDLIBS += $(shell pkg-config --libs $(PKGS)) -lm
endif

all: $(TARGET)

ifeq ($(OS),Windows_NT)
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
else
$(TARGET): $(OBJS)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(OBJS): $(wildcard src/*.h)

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

install: $(TARGET)
	install -Dm755 $(TARGET) $(DESTDIR)$(PREFIX)/bin/$(TARGET)
	install -Dm644 data/$(APP_ID).desktop \
		$(DESTDIR)$(PREFIX)/share/applications/$(APP_ID).desktop
	install -Dm644 data/$(APP_ID).svg \
		$(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/$(APP_ID).svg
	-gtk-update-icon-cache -q -t $(DESTDIR)$(PREFIX)/share/icons/hicolor \
		2>/dev/null

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/$(TARGET)
	rm -f $(DESTDIR)$(PREFIX)/share/applications/$(APP_ID).desktop
	rm -f $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/$(APP_ID).svg

clean:
	rm -f $(OBJS) $(TARGET)
endif

.PHONY: all install uninstall clean
