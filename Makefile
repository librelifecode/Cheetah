# Cheetah desktop environment
PREFIX  ?= /usr
DESTDIR ?=
VERSION := 1.5.1
CC      ?= gcc
CFLAGS  ?= -O2 -g
CFLAGS  += -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers

WM_PKGS   := x11 xext xrender xcomposite xdamage xfixes xrandr xi cairo cairo-xlib pangocairo gio-2.0
LOCK_PKGS := x11 xrandr cairo cairo-xlib pangocairo glib-2.0
TRAY_PKGS := x11 xrender

WM_SRC := $(wildcard src/wm/*.c)

# The programs, in C++.  Each is src/programs/NAME.cc for the command cheetah-NAME, linked with the
# shared pieces; NAME.mk says what else it needs: PKGS_NAME for pkg-config, LIBS_NAME for other files there.
CXX      ?= g++
CXXFLAGS ?= -O2 -g
CXXFLAGS += -std=gnu++20 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -ffunction-sections -fdata-sections -DCHEETAH_VERSION='"$(firstword $(subst +, ,$(VERSION)))"'
UI_PKGS  := gtk+-3.0 gio-unix-2.0 x11
UI_LIBS  := base x11 ui spelling
NAMES    := $(patsubst src/programs/%.mk,%,$(wildcard src/programs/*.mk))
PROGRAMS := $(NAMES:%=build/cheetah-%)
include $(NAMES:%=src/programs/%.mk)
# The ones that Cheetah runs.  The other programs still run in Python, through the links to bin/cheetah-run;
# to switch one over, add it here and remove its link.
NATIVE   := calculator calendar characters disk-usage expander finder grab help-viewer photos player preferences preview process-viewer sherlock stickies terminal textedit welcome
BINARIES := $(addprefix cheetah-,wm tray lock $(NATIVE))

.PHONY: all clean check install uninstall deb assets run programs programs-and-tests check-native

all: $(BINARIES:%=build/%)
programs: $(PROGRAMS)

build build/obj:
	mkdir -p $@

build/obj/%.o: src/programs/%.cc $(wildcard src/programs/*.h) src/programs/defaults.inc Makefile | build/obj
	$(CXX) $(CXXFLAGS) $(shell pkg-config --cflags $(UI_PKGS) $(sort $(HEADER_PKGS) $(foreach n,$(NAMES),$(PKGS_$(n))))) -c -o $@ $<

.SECONDEXPANSION:
$(PROGRAMS): build/cheetah-%: $$(foreach m,$$* $$(LIBS_$$*) $$(UI_LIBS),build/obj/$$(m).o)
	$(CXX) $(CXXFLAGS) -o $@ $^ -Wl,--gc-sections -Wl,--as-needed $(LDFLAGS) $(shell pkg-config --libs $(UI_PKGS) $(PKGS_$*)) $(SYSLIBS_$*) -ldl

build/cheetah-wm: $(WM_SRC) src/wm/wm.h src/accent.h | build
	$(CC) $(CFLAGS) $(shell pkg-config --cflags $(WM_PKGS)) -o $@ $(WM_SRC) $(LDFLAGS) $(shell pkg-config --libs $(WM_PKGS)) -ldl -lm

build/cheetah-tray: src/tray/tray.c | build
	$(CC) $(CFLAGS) $(shell pkg-config --cflags $(TRAY_PKGS)) -o $@ $< $(LDFLAGS) $(shell pkg-config --libs $(TRAY_PKGS))

build/cheetah-lock: src/lock/lock.c src/accent.h | build
	$(CC) $(CFLAGS) $(shell pkg-config --cflags $(LOCK_PKGS)) -o $@ $< $(LDFLAGS) $(shell pkg-config --libs $(LOCK_PKGS)) -ldl -lm

# ---- the tests of the programs: tests/native/NAME.cc, and NAME.mk with LIBS_test-NAME and PKGS_test-NAME ----
TEST_NAMES := $(patsubst tests/native/%.mk,%,$(wildcard tests/native/*.mk))
NATIVE_TESTS := $(TEST_NAMES:%=build/test-%)
include $(TEST_NAMES:%=tests/native/%.mk)

build/obj/test-%.o: tests/native/%.cc tests/native/check.h $(wildcard src/programs/*.h) Makefile | build/obj
	$(CXX) $(CXXFLAGS) $(shell pkg-config --cflags $(UI_PKGS) $(sort $(HEADER_PKGS) $(foreach n,$(NAMES),$(PKGS_$(n))))) -c -o $@ $<

$(NATIVE_TESTS): build/test-%: build/obj/test-%.o $$(foreach m,$$(LIBS_test-$$*) $$(UI_LIBS),build/obj/$$(m).o)
	$(CXX) $(CXXFLAGS) -o $@ $^ -Wl,--gc-sections -Wl,--as-needed $(LDFLAGS) $(shell pkg-config --libs $(UI_PKGS) $(PKGS_test-$*)) $(SYSLIBS_test-$*) -ldl

programs-and-tests: all $(NATIVE_TESTS)             # everything make check runs, for make -j

check-native: $(NATIVE_TESTS)
	python3 tools/run_native_tests.py $(NATIVE_TESTS)

clean:
	rm -rf build dist

# ---- installing ----
BIN  = $(DESTDIR)$(PREFIX)/bin
LIB  = $(DESTDIR)$(PREFIX)/lib/cheetah
DATA = $(DESTDIR)$(PREFIX)/share
ETC  = $(DESTDIR)/etc
THEMES := $(wildcard data/themes/Cheetah*)

install: all
	install -d $(BIN) $(LIB) $(DATA)/cheetah $(DATA)/applications $(DATA)/icons $(DATA)/themes $(DATA)/xsessions $(DATA)/man/man7 \
	  $(DATA)/doc/cheetah-desktop $(DATA)/xdg-desktop-portal/portals $(ETC)/xdg/cheetah $(ETC)/pam.d
	install -m755 $(BINARIES:%=build/%) $(BIN)
	cp -P --preserve=mode,links bin/* $(BIN)
	rm -rf $(LIB)/cheetah && cp -r cheetah $(LIB)/ && find $(LIB) -name __pycache__ -type d -prune -exec rm -rf {} +
	cp -r data/wallpapers data/help $(DATA)/cheetah/
	install -m644 data/updates.md $(DATA)/cheetah/
	cp -r data/icons/Cheetah $(DATA)/icons/
	cp -r $(THEMES) $(DATA)/themes/
	install -m644 data/applications/* $(DATA)/applications/
	sed 's|/usr/bin/|$(PREFIX)/bin/|' data/xsessions/cheetah.desktop > $(DATA)/xsessions/cheetah.desktop
	install -m644 data/man/cheetah.7 $(DATA)/man/man7/
	install -m644 LICENSE $(DATA)/doc/cheetah-desktop/copyright
	install -m644 README.md $(DATA)/doc/cheetah-desktop/
	install -m644 data/etc/cheetah-portals.conf $(DATA)/xdg-desktop-portal/
	install -m644 data/etc/cheetah.portal $(DATA)/xdg-desktop-portal/portals/
	install -m644 data/etc/cheetah-lock.pam $(ETC)/pam.d/cheetah-lock
	[ -e $(ETC)/xdg/cheetah/cheetah.conf ] || install -m644 data/etc/cheetah.conf $(ETC)/xdg/cheetah/cheetah.conf

uninstall:
	for f in $(BINARIES) $(notdir $(wildcard bin/*)); do rm -f "$(BIN)/$$f"; done
	rm -rf $(LIB) $(DATA)/cheetah $(DATA)/icons/Cheetah $(addprefix $(DATA)/themes/,$(notdir $(THEMES))) $(DATA)/doc/cheetah-desktop
	rm -f $(DATA)/applications/org.cheetah.*.desktop $(DATA)/applications/cheetah-mimeapps.list $(DATA)/xsessions/cheetah.desktop \
	  $(DATA)/man/man7/cheetah.7 $(DATA)/xdg-desktop-portal/cheetah-portals.conf $(DATA)/xdg-desktop-portal/portals/cheetah.portal $(ETC)/pam.d/cheetah-lock $(ETC)/xdg/cheetah/cheetah.conf

# ---- a Debian package, without debhelper ----
ARCH  := $(shell dpkg --print-architecture 2>/dev/null)
STAGE := build/deb

deb: all
	rm -rf $(STAGE) && mkdir -p $(STAGE)/DEBIAN $(STAGE)/debian dist
	$(MAKE) --no-print-directory install DESTDIR=$(CURDIR)/$(STAGE) PREFIX=/usr >/dev/null
	strip --strip-unneeded $(BINARIES:%=$(STAGE)/usr/bin/%)
	gzip -9n $(STAGE)/usr/share/man/man7/cheetah.7
	printf 'Source: cheetah-desktop\n\nPackage: cheetah-desktop\nArchitecture: any\n' > $(STAGE)/debian/control
	cd $(STAGE) && dpkg-shlibdeps -O $(BINARIES:%=usr/bin/%) | sed 's/^shlibs:Depends=//' > ../shlibs
	rm -r $(STAGE)/debian
	sed -e 's/@VERSION@/$(VERSION)/' -e 's/@ARCH@/$(ARCH)/' -e "s/@SIZE@/$$(du -sk $(STAGE)/usr $(STAGE)/etc | awk '{n+=$$1} END {print n}')/" \
	    -e "s|@SHLIBS@|$$(cat build/shlibs)|" packaging/control.in > $(STAGE)/DEBIAN/control
	printf '/etc/pam.d/cheetah-lock\n/etc/xdg/cheetah/cheetah.conf\n' > $(STAGE)/DEBIAN/conffiles
	install -m755 packaging/postinst packaging/prerm $(STAGE)/DEBIAN/
	cd $(STAGE) && find usr -type f -print0 | sort -z | xargs -0 md5sum > DEBIAN/md5sums
	chmod -R u+rwX,go+rX,go-w $(STAGE)
	dpkg-deb --root-owner-group --build $(STAGE) dist/cheetah-desktop_$(VERSION)_$(ARCH).deb

# ---- for working on it ----
check: all check-native
	python3 -m compileall -q -d . cheetah tools tests >/dev/null && find cheetah tools tests -name __pycache__ -type d -prune -exec rm -rf {} +
	desktop-file-validate --no-hints $(filter-out %Launchpad.desktop,$(wildcard data/applications/*.desktop))
	mkdir -p build && sed '/^OnlyShowIn=/d' data/applications/org.cheetah.Launchpad.desktop > build/launchpad-check.desktop && desktop-file-validate --no-hints build/launchpad-check.desktop
	sh -n bin/cheetah-run && sh -n bin/cheetah-ctl && sh -n packaging/postinst && sh -n packaging/prerm
	python3 tools/run_tests.py
	rm -rf build/installed && $(MAKE) --no-print-directory install DESTDIR=$(CURDIR)/build/installed PREFIX=/usr >/dev/null
	cd / && PATH="$(CURDIR)/build/installed/usr/bin:$$PATH" cheetah-session --check        # what Reload Desktop asks before it goes ahead

assets:
	python3 tools/gen_icons.py && python3 tools/gen_wallpapers.py && python3 tools/gen_theme.py && python3 tools/gen_desktop.py && python3 tools/gen_conf.py > data/etc/cheetah.conf

run: all
	tools/run-nested.sh
