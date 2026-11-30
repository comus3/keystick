# keystick: analog keys of the Keychron K10 HE as a virtual Xbox controller, in C (strict rules: strict.mk).
#   make / make check / make install PREFIX=... / make install-flat DEST=dir   (BUILD=dir for the objects)
#   KEYSTICK_UINPUT=1 make check   adds the end-to-end test over real uinput devices
HERE := $(dir $(realpath $(lastword $(MAKEFILE_LIST))))
include $(HERE)strict.mk

BUILD ?= $(HERE)build
DEST ?= $(HOME)/.local/lib/keystick
PREFIX ?= /usr/local
DESTDIR ?=
LIBDIR := $(PREFIX)/lib/keystick
CFLAGS := $(STRICT_CFLAGS) -I$(HERE)src -I$(HERE)tests $(shell pkg-config --cflags jansson)
LIBS := $(shell pkg-config --libs jansson) -lm

MODULES := shape fw keymap toml preset mixer board hidlink pad source config daemon
PROGRAMS := keystick
TESTS := test_core test_toml test_board test_daemon test_parity test_uinput

.PHONY: all check install install-flat clean
all: $(PROGRAMS:%=$(BUILD)/%)

$(BUILD) $(BUILD)/san:
	mkdir -p $@

$(BUILD)/%.o: $(HERE)src/%.c $(wildcard $(HERE)src/*.h) | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(PROGRAMS:%=$(BUILD)/%): $(BUILD)/%: $(BUILD)/%.o $(MODULES:%=$(BUILD)/%.o)
	$(CC) $(STRICT_LDFLAGS) $^ $(LIBS) -o $@

$(BUILD)/san/%.o: $(HERE)src/%.c $(wildcard $(HERE)src/*.h) | $(BUILD)/san
	$(CC) $(CFLAGS) $(SAN_FLAGS) -c $< -o $@
$(BUILD)/san/test_%: $(HERE)tests/test_%.c $(wildcard $(HERE)tests/*.h) $(MODULES:%=$(BUILD)/san/%.o)
	$(CC) $(CFLAGS) $(SAN_FLAGS) $(filter %.c %.o,$^) $(LIBS) -o $@

check: $(TESTS:%=$(BUILD)/san/%)
	@for t in $(TESTS); do KEYSTICK_EXAMPLES=$(HERE)examples KEYSTICK_ROOT=$(HERE) nice $(BUILD)/san/$$t || exit 1; done

# System install (packagers): the program in $(PREFIX)/lib/keystick, a link in $(PREFIX)/bin.
#   make install PREFIX=/usr DESTDIR="$$pkgdir"
install: all
	install -D -m 755 -t $(DESTDIR)$(LIBDIR) $(BUILD)/keystick
	install -d $(DESTDIR)$(PREFIX)/bin
	ln -sf ../lib/keystick/keystick $(DESTDIR)$(PREFIX)/bin/keystick
	install -D -m 644 $(HERE)LICENSE $(DESTDIR)$(PREFIX)/share/licenses/keystick/LICENSE
	install -D -m 644 -t $(DESTDIR)$(PREFIX)/share/doc/keystick $(HERE)README.md
	cp -r $(HERE)examples $(DESTDIR)$(PREFIX)/share/doc/keystick/

# Everything in one directory of your choice (a home directory install).
#   make install-flat DEST=~/.local/lib/keystick
install-flat: all
	install -D -m 755 -t $(DEST) $(BUILD)/keystick

clean:
	rm -rf $(BUILD)
