# slimium: one C11 binary, no dependencies. 'slimium-chrome' is a symlink (argv[0] dispatch).
ifeq ($(origin CC),default)
CC      := gcc
endif
PREFIX  ?= $(HOME)/.local
BUILD   := build
STD     := -std=c11 -D_DEFAULT_SOURCE -D_GNU_SOURCE
WARN    := -Wall -Wextra -Werror -Wshadow -Wformat=2 -Wno-format-nonliteral
CFLAGS  ?= -Os -pipe -ffunction-sections -fdata-sections -fno-asynchronous-unwind-tables -fno-unwind-tables
LDFLAGS ?= -Wl,--gc-sections -Wl,-O1 -Wl,--as-needed
ALLCFLAGS = $(STD) $(WARN) $(CFLAGS)

# all src/*.c; mem_stub.c only while the memory track's mem.c is absent
SRCS := $(filter-out src/mem_stub.c,$(wildcard src/*.c))
ifeq ($(wildcard src/mem.c),)
SRCS += src/mem_stub.c
endif
OBJS := $(SRCS:src/%.c=$(BUILD)/%.o)
LIBSRCS := src/qr.c src/crypto.c src/util.c src/json.c src/b64.c src/ws.c src/cookiedb.c
HDRS := $(wildcard src/*.h)

.PHONY: all test test-modules test-cu test-asan test-gov unit clean install uninstall asan asan-native bench size native test-native
MODULE_TESTS := tests/native_lazy.sh tests/native_wasm.sh tests/native_worker.sh tests/blind.sh tests/profiles.sh tests/interaction.sh tests/media.sh tests/protocol.sh tests/mcp.sh tests/emulation.sh tests/qa_unify.sh tests/otp_seo.sh tests/vault.sh tests/ask.sh tests/cu_import.sh tests/qr_unit.sh
# NATIVE=0 skips the optional no-render engine (build/slimium-native, see docs/NATIVE.md)
NATIVE ?= 1
ifeq ($(NATIVE),1)
all: slimium slimium-chrome native
else
all: slimium slimium-chrome
endif

$(BUILD)/%.o: src/%.c $(HDRS) | $(BUILD)
	$(CC) $(ALLCFLAGS) -c -o $@ $<
$(BUILD):
	mkdir -p $(BUILD)

slimium: $(OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -s -o $@ $(OBJS)
slimium-chrome: slimium
	ln -sf slimium slimium-chrome

# ---- slimium-native: C11 core + vendored QuickJS-ng (MIT, native/vendor/quickjs) + dom.js ----
NATIVE_BIN := $(BUILD)/slimium-native
NATIVE_SRCS := $(wildcard native/*.c)
NATIVE_QJS := quickjs libregexp libunicode dtoa
NATIVE_LIB := util json b64 crypto
# order = the JS_* part ids in native/ne_page.c (a page and a worker bundle are put together from them)
NATIVE_JS := native/js/dom_core.js native/js/dom_html.js native/js/dom_web.js native/js/dom_intl.js native/js/dom_idb.js native/js/dom_page.js native/js/dom_worker.js native/js/dom_tail.js
NATIVE_OBJS := $(NATIVE_SRCS:native/%.c=$(BUILD)/native/%.o) $(NATIVE_QJS:%=$(BUILD)/native/qjs/%.o) $(NATIVE_LIB:%=$(BUILD)/native/lib/%.o) $(BUILD)/native/dom_js.o $(BUILD)/native/wasm_js.o
QJS_CFLAGS := -std=gnu11 -D_GNU_SOURCE -w -Os -pipe -ffunction-sections -fdata-sections -fno-asynchronous-unwind-tables -fno-unwind-tables
native: $(NATIVE_BIN)
$(BUILD)/native $(BUILD)/native/qjs $(BUILD)/native/lib:
	mkdir -p $@
$(BUILD)/native/%.o: native/%.c native/ne.h native/wasm.h $(HDRS) | $(BUILD)/native
	$(CC) $(STD) $(WARN) $(CFLAGS) -Inative/vendor/quickjs -c -o $@ $<
$(BUILD)/native/qjs/%.o: native/vendor/quickjs/%.c | $(BUILD)/native/qjs
	$(CC) $(QJS_CFLAGS) -c -o $@ $<
$(BUILD)/native/lib/%.o: src/%.c $(HDRS) | $(BUILD)/native/lib
	$(CC) $(ALLCFLAGS) -c -o $@ $<
$(BUILD)/native/dom_js.c: $(NATIVE_JS) | $(BUILD)/native
	{ i=0; for f in $(NATIVE_JS); do echo "static const char p$$i[] = {"; od -An -v -tx1 $$f | sed 's/ *\([0-9a-f][0-9a-f]\)/0x\1,/g'; echo '0x00};'; i=$$((i+1)); done; \
	  echo 'const char *const ne_js_part[] = {'; i=0; for f in $(NATIVE_JS); do echo "p$$i,"; i=$$((i+1)); done; echo '};'; \
	  echo 'const unsigned int ne_js_part_len[] = {'; i=0; for f in $(NATIVE_JS); do echo "sizeof p$$i - 1,"; i=$$((i+1)); done; echo '};'; } > $@
$(BUILD)/native/dom_js.o: $(BUILD)/native/dom_js.c
	$(CC) $(CFLAGS) -c -o $@ $<
# the WebAssembly JS API: a separate string, compiled only when a page first touches WebAssembly
$(BUILD)/native/wasm_js.c: native/js/wasm_api.js | $(BUILD)/native
	{ echo 'const char ne_wasm_js[] = {'; od -An -v -tx1 native/js/wasm_api.js | sed 's/ *\([0-9a-f][0-9a-f]\)/0x\1,/g'; echo '0x00};'; \
	  echo 'const unsigned int ne_wasm_js_len = sizeof(ne_wasm_js) - 1;'; } > $@
$(BUILD)/native/wasm_js.o: $(BUILD)/native/wasm_js.c
	$(CC) $(CFLAGS) -c -o $@ $<
$(NATIVE_BIN): $(NATIVE_OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -s -o $@ $(NATIVE_OBJS) -lm -ldl -lpthread
test-native: all
	bash tests/native.sh
	bash tests/native_lazy.sh
	bash tests/native_wasm.sh
	bash tests/native_worker.sh

# differential runner for the QuickJS lazy-compilation patch (tests/native_lazy.sh)
LAZY_RUN := $(BUILD)/native_lazy_run
$(LAZY_RUN): tests/native_lazy_run.c $(NATIVE_QJS:%=$(BUILD)/native/qjs/%.o)
	$(CC) $(STD) $(WARN) -O1 -g -D_GNU_SOURCE -Inative/vendor/quickjs -o $@ $^ -lm -lpthread

$(BUILD)/unit: tests/unit.c $(LIBSRCS) $(HDRS) | $(BUILD)
	$(CC) $(STD) $(WARN) -O1 -g -Isrc -o $@ tests/unit.c $(LIBSRCS)

unit: $(BUILD)/unit
	$(BUILD)/unit

# AddressSanitizer + UBSan builds (CLI + unit). Needs a compiler with libasan/libubsan;
# tests/asan.sh falls back to the Flatpak SDK's gcc when the host has none.
SANFLAGS := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer
asan: $(SRCS) $(HDRS) tests/unit.c
	mkdir -p $(BUILD)/asan
	$(CC) $(STD) $(WARN) $(SANFLAGS) -o $(BUILD)/asan/slimium $(SRCS)
	ln -sf slimium $(BUILD)/asan/slimium-chrome
	$(CC) $(STD) $(WARN) $(SANFLAGS) -Isrc -o $(BUILD)/asan/unit tests/unit.c $(LIBSRCS)

# slimium-native with ASan+UBSan (our C sources and wasm.c with UBSan; QuickJS with ASan only, its
# intentional UB-style tricks are not ours to fix). `make asan-native CC=clang` when gcc has no libasan.
asan-native: $(NATIVE_SRCS) native/ne.h native/wasm.h $(BUILD)/native/dom_js.c $(BUILD)/native/wasm_js.c
	mkdir -p $(BUILD)/asan
	$(CC) $(STD) $(WARN) $(SANFLAGS) -Inative/vendor/quickjs -o $(BUILD)/asan/slimium-native \
	  $(NATIVE_SRCS) $(NATIVE_LIB:%=src/%.c) $(BUILD)/native/dom_js.c $(BUILD)/native/wasm_js.c \
	  $(foreach q,$(NATIVE_QJS),$(BUILD)/asan/qjs-$(q).o) -lm -ldl -lpthread
asan-native: $(foreach q,$(NATIVE_QJS),$(BUILD)/asan/qjs-$(q).o)
$(BUILD)/asan/qjs-%.o: native/vendor/quickjs/%.c
	mkdir -p $(BUILD)/asan
	$(CC) -std=gnu11 -D_GNU_SOURCE -w -O1 -g -fsanitize=address -fno-omit-frame-pointer -c -o $@ $<

test: all unit
	tests/run.sh
	tests/gov.sh
	@$(MAKE) -s test-modules

# Optional module suites are present after their tracks are merged.
test-modules: all
	@set -e; for t in $(MODULE_TESTS); do if [ -f "$$t" ]; then echo "== $$t"; bash "$$t"; fi; done

# End-to-end second-cu checks (isolated from the user's daemon).
test-cu: all
	bash tests/cu/run.sh
	@if [ -f tests/cu/mcp-integration.sh ]; then bash tests/cu/mcp-integration.sh; fi

# memory governor: scope, reclaim limited to the browser's own cgroups, hibernation, wrapper (CDP 9440-9442)
test-gov: all
	tests/gov.sh

# sanitizer run of unit + functional suites (see tests/asan.sh)
test-asan:
	tests/asan.sh

bench: all
	@if [ -x bench/run.sh ]; then bench/run.sh; else echo "bench/run.sh not present (memory track)"; fi

size: slimium
	@ls -l slimium | awk '{print "slimium stripped: " $$5 " bytes"}'

install: all
	mkdir -p $(PREFIX)/bin
	install -m 755 slimium $(PREFIX)/bin/slimium
	ln -sf slimium $(PREFIX)/bin/slimium-chrome
	if [ -x $(NATIVE_BIN) ]; then install -m 755 $(NATIVE_BIN) $(PREFIX)/bin/slimium-native; fi

uninstall:
	rm -f $(PREFIX)/bin/slimium $(PREFIX)/bin/slimium-chrome $(PREFIX)/bin/slimium-native

clean:
	rm -rf $(BUILD) slimium slimium-chrome
