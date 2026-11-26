MINGW_PREFIX ?= x86_64-w64-mingw32-
WIN_CC ?= $(MINGW_PREFIX)gcc
WIN_RC ?= $(MINGW_PREFIX)windres
MAKENSIS ?= makensis
CFLAGS ?= -O2 -Wall -Wextra
LDLIBS = -lcomctl32 -lcomdlg32 -lgdi32 -lshell32 -lole32 -ladvapi32 -lsetupapi -lwinhttp -lbcrypt
ASSETS = assets/app.ico assets/blue.cur assets/dark.cur assets/mint.cur
ASSETS += $(wildcard assets/frutiger-aero/*.cur assets/frutiger-aero/*.ani)
SOURCES = cursor.c library.c pack.c settings.c update.c

.PHONY: all setup clean

all: build/CursorChanger.exe

setup: build/CursorChangerSetup.exe

build/CursorChangerSetup.exe: installer.nsi build/CursorChanger.exe assets/app.ico
	$(MAKENSIS) -V2 installer.nsi

build/CursorChanger.exe: $(SOURCES) cursor.h library.h update.h resources.h build/resources.o
	$(WIN_CC) $(CFLAGS) $(LDFLAGS) -std=c11 -finput-charset=UTF-8 -mwindows -municode -static -s -o $@ $(SOURCES) build/resources.o $(LDLIBS)

build/resources.o: cursor.rc resources.h cursor.manifest $(ASSETS) | build
	$(WIN_RC) --preprocessor="$(WIN_CC)" --preprocessor-arg=-E --preprocessor-arg=-xc-header --preprocessor-arg=-DRC_INVOKED -c 65001 cursor.rc $@

build:
	mkdir -p $@

clean:
	rm -rf build
