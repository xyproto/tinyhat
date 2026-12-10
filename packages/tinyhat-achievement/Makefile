PKG_CONFIG ?= pkg-config
WAYLAND_PROTOCOLS = $(shell $(PKG_CONFIG) --variable=pkgdatadir wayland-protocols)
LIBS = wayland-client pixman-1 fcft libpng
PROTO = wlr-layer-shell-unstable-v1-protocol.c xdg-shell-protocol.c

tinyhat-achievement: tinyhat-achievement.c wlr-layer-shell-unstable-v1-protocol.h $(PROTO)
	$(CC) $(CFLAGS) $(CPPFLAGS) `$(PKG_CONFIG) --cflags $(LIBS)` -I. -o $@ tinyhat-achievement.c $(PROTO) $(LDFLAGS) `$(PKG_CONFIG) --libs $(LIBS)`

wlr-layer-shell-unstable-v1-protocol.h: wlr-layer-shell-unstable-v1.xml
	wayland-scanner client-header $< $@

wlr-layer-shell-unstable-v1-protocol.c: wlr-layer-shell-unstable-v1.xml
	wayland-scanner private-code $< $@

xdg-shell-protocol.c:
	wayland-scanner private-code $(WAYLAND_PROTOCOLS)/stable/xdg-shell/xdg-shell.xml $@

install: tinyhat-achievement
	install -Dm755 tinyhat-achievement $(DESTDIR)/usr/bin/tinyhat-achievement

clean:
	rm -f tinyhat-achievement wlr-layer-shell-unstable-v1-protocol.h $(PROTO)

.PHONY: install clean
