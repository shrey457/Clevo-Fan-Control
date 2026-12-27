CC ?= gcc
PREFIX ?= /usr/local
PKG_NAME := fan-control
PKG_VER := 2.0.0
ARCH := $(shell dpkg --print-architecture 2>/dev/null || uname -m)

CLI_CFLAGS := -O2 -Wall -Wextra -std=c11 -fstack-protector-strong -D_FORTIFY_SOURCE=2
GUI_CFLAGS := -O2 -Wall -Wextra -std=c11 -fstack-protector-strong -D_FORTIFY_SOURCE=2
LDFLAGS_HARDEN := -Wl,-z,relro,-z,now

.PHONY: all cli gui clean install uninstall

all: cli gui

cli: src/main.c
	$(CC) $(CLI_CFLAGS) src/main.c -o fan-control -lm $(LDFLAGS_HARDEN)

gui: fan-gui.c
	$(CC) $(GUI_CFLAGS) fan-gui.c -o fan-gui $$(pkg-config --cflags --libs gtk4) -lm $(LDFLAGS_HARDEN)

strip: all
	strip fan-control fan-gui 2>/dev/null || true

install: all
	install -d $(DESTDIR)$(PREFIX)/bin
	install -d $(DESTDIR)$(PREFIX)/share/applications
	install -d $(DESTDIR)$(PREFIX)/share/metainfo
	install -d $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps
	install -m 755 fan-control $(DESTDIR)$(PREFIX)/bin/fan-control
	install -m 755 fan-gui $(DESTDIR)$(PREFIX)/bin/fan-gui
	install -m 644 io.github.shrey457.ClevoFanControl.desktop $(DESTDIR)$(PREFIX)/share/applications/
	install -m 644 io.github.shrey457.ClevoFanControl.metainfo.xml $(DESTDIR)$(PREFIX)/share/metainfo/
	install -m 644 assets/fan-control.svg $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/io.github.shrey457.ClevoFanControl.svg
	ln -sf io.github.shrey457.ClevoFanControl.svg $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/fan-control.svg
	install -m 644 assets/fan-control-symbolic.svg $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/fan-control-symbolic.svg

clean:
	rm -f fan-control fan-gui
	rm -rf build
