PREFIX ?= /usr/local
NAME = snow-desktop

all:
	@echo "snow-desktop is a static asset (no build)"

install:
	install -d $(DESTDIR)$(PREFIX)/share/snow-desktop
	install -m 0644 src/index.html $(DESTDIR)$(PREFIX)/share/snow-desktop/index.html
	install -d $(DESTDIR)$(PREFIX)/bin
	printf '%s\n' '#!/bin/sh' \
		'FILE="$(dirname "$0")/../share/snow-desktop/index.html"' \
		'[ -f "$FILE" ] || FILE="/usr/share/snow-desktop/index.html"' \
		'[ -f "$FILE" ] || FILE="/usr/local/share/snow-desktop/index.html"' \
		'if command -v openweb >/dev/null 2>&1; then exec openweb "$FILE"; fi' \
		'if command -v xdg-open >/dev/null 2>&1; then exec xdg-open "$FILE"; fi' \
		'echo "Snow Desktop: $FILE"' > $(DESTDIR)$(PREFIX)/bin/snow-desktop
	chmod 0755 $(DESTDIR)$(PREFIX)/bin/snow-desktop

clean:
	@true
.PHONY: all install clean
