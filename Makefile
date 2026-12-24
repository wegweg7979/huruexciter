CC     ?= cc
CFLAGS ?= -O2 -g -Wall -Wextra -std=c11 -D_POSIX_C_SOURCE=200809L -fno-math-errno
LDLIBS ?= -lm
GLUE   ?= ../huruverb/glue

PREFIX    ?= $(HOME)/.local
BINDIR    ?= $(PREFIX)/bin
LADSPADIR ?= $(PREFIX)/lib/ladspa
CONFDIR   ?= $(HOME)/.config/huruexciter/presets

DSP  = src/huruexciter_dsp.c src/huruexciter_presets.c
SHAREDSRC = $(DSP) src/huruexciter_shared.c \
            $(GLUE)/glue_shared.c $(GLUE)/glue_spectrum.c
HDRS = src/huruexciter_dsp.h
GLUEHDRS = $(GLUE)/glue_shared.h $(GLUE)/glue_spectrum.h

all: huruexciter huruexciter.so tools/exc_harness tools/shared_lifecycle_check tools/hx_smooth_check

huruexciter: src/huruexciter_cli.c $(DSP) $(HDRS)
	$(CC) $(CFLAGS) -Isrc -o $@ src/huruexciter_cli.c $(DSP) $(LDLIBS)

huruexciter.so: src/huruexciter_ladspa.c $(SHAREDSRC) src/huruexciter_shared.h \
                src/ladspa_min.h $(HDRS) $(GLUEHDRS)
	$(CC) $(CFLAGS) -Isrc -I$(GLUE) -fPIC -shared -o $@ src/huruexciter_ladspa.c \
	    $(SHAREDSRC) $(LDLIBS)

tools/exc_harness: tools/exc_harness.c $(DSP) $(HDRS)
	$(CC) $(CFLAGS) -Isrc -o $@ tools/exc_harness.c $(DSP) $(LDLIBS)

tools/hx_smooth_check: tools/hx_smooth_check.c $(DSP) $(HDRS)
	$(CC) $(CFLAGS) -Isrc -o $@ tools/hx_smooth_check.c $(DSP) $(LDLIBS)

tools/hx_host_check: tools/hx_host_check.c $(SHAREDSRC) src/huruexciter_shared.h \
                     src/ladspa_min.h $(HDRS) $(GLUEHDRS)
	$(CC) $(CFLAGS) -Isrc -I$(GLUE) -o $@ tools/hx_host_check.c $(SHAREDSRC) \
	    -ldl $(LDLIBS)

tools/shared_lifecycle_check: tools/shared_lifecycle_check.c $(SHAREDSRC) \
                              src/huruexciter_shared.h $(HDRS) $(GLUEHDRS)
	$(CC) $(CFLAGS) -Isrc -I$(GLUE) -o $@ tools/shared_lifecycle_check.c \
	    $(SHAREDSRC) $(LDLIBS)

install: all
	install -Dm755 huruexciter $(BINDIR)/huruexciter
	install -Dm755 huruexciter.so $(LADSPADIR)/huruexciter.so
	install -d $(BINDIR)
	sed -e 's|^PLUGIN=.*|PLUGIN="$${HURUEXCITER_PLUGIN:-$(LADSPADIR)/huruexciter.so}"|' \
	    -e 's|^BIN=.*|BIN="$${HURUEXCITER_BIN:-$(BINDIR)/huruexciter}"|' \
	    bin/huruexciter-ctl > $(BINDIR)/.huruexciter-ctl.tmp
	chmod 755 $(BINDIR)/.huruexciter-ctl.tmp
	mv $(BINDIR)/.huruexciter-ctl.tmp $(BINDIR)/huruexciter-ctl
	mkdir -p $(CONFDIR)
	install -m 644 presets/*.exc $(CONFDIR)/

install-gui:
	bin/gui-build
	install -d $(BINDIR) $(DATADIR)/applications $(ICONDIR)
	install -m 755 build/huruexciter-gui $(BINDIR)/huruexciter-gui
	install -m 644 pkgbuild/huruexciter-gui.desktop $(DATADIR)/applications/huruexciter-gui.desktop
	install -m 644 pkgbuild/huruexciter-gui.svg $(ICONDIR)/huruexciter-gui.svg

check: all tools/hx_host_check
	./tools/exc_harness
	./tools/hx_smooth_check
	./tools/shared_lifecycle_check
	./tools/hx_host_check ./huruexciter.so

clean:
	rm -f huruexciter huruexciter.so tools/exc_harness tools/hx_host_check \
	      tools/shared_lifecycle_check tools/hx_smooth_check
	rm -rf build

DATADIR   ?= $(PREFIX)/share
ICONDIR   ?= $(DATADIR)/icons/hicolor/scalable/apps

.PHONY: all install install-gui clean
