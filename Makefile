# Makefile for ext4fuse
#
#   make              debug build (sanitizers)   -> build/debug/
#   make release      optimised build            -> build/release/
#   make test         build and run unit tests   (tests/unit/test_*.c)
#   make check        run integration tests      (tests/integration/t_*.sh)
#   make crash        run crash tests            (tests/crash/t_*.sh)
#   make images       create test images         (tests/images/*.img)
#   make clean        remove build/
#   make help         this list
#
# Source discovery is automatic (empty files are ignored):
#   src/**/*.c except src/fuse and src/tools  -> libext4core.a
#   src/fuse/*.c                              -> ext4fuse (the FUSE daemon)
#   src/tools/<name>.c                        -> one program <name> per file
#   tests/unit/test_<name>.c                  -> one test program per file

MODE ?= debug

ifeq ($(origin CC),default)
  CC := gcc
endif
BUILD   := build/$(MODE)
OBJDIR  := $(BUILD)/obj

CPPFLAGS := -Iinclude -D_FILE_OFFSET_BITS=64 -D_GNU_SOURCE -MMD -MP
CFLAGS   := -std=c11 -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wstrict-prototypes \
            -Wmissing-prototypes -Werror
LDFLAGS  :=
LDLIBS   :=

ifeq ($(MODE),debug)
  CFLAGS  += -O0 -g3 -fno-omit-frame-pointer -fsanitize=address,undefined
  LDFLAGS += -fsanitize=address,undefined
  CPPFLAGS += -DEXT4_DEBUG
else ifeq ($(MODE),release)
  CFLAGS  += -O2 -g
  CPPFLAGS += -DNDEBUG
else
  $(error MODE must be debug or release)
endif

# libfuse3 is needed only for the daemon. Evaluated lazily, so the rest builds without it.
FUSE_CFLAGS = $(shell pkg-config --cflags fuse3 2>/dev/null)
FUSE_LIBS   = $(shell pkg-config --libs fuse3 2>/dev/null)

# ---------------------------------------------------------------- sources
# Empty files (-size +0) are skipped, so placeholder files do not break the build.
CORE_SRC  := $(shell find src -name '*.c' -size +0 -not -path 'src/fuse/*' -not -path 'src/tools/*' 2>/dev/null | sort)
FUSE_SRC  := $(shell find src/fuse -maxdepth 1 -name '*.c' -size +0 2>/dev/null | sort)
TOOL_SRC  := $(shell find src/tools -maxdepth 1 -name '*.c' -size +0 2>/dev/null | sort)
TEST_SRC  := $(shell find tests/unit -maxdepth 1 -name 'test_*.c' -size +0 2>/dev/null | sort)

obj = $(patsubst %.c,$(OBJDIR)/%.o,$(1))

CORE_OBJ  := $(call obj,$(CORE_SRC))
FUSE_OBJ  := $(call obj,$(FUSE_SRC))
TOOL_OBJ  := $(call obj,$(TOOL_SRC))
TEST_OBJ  := $(call obj,$(TEST_SRC))

LIBCORE   := $(BUILD)/libext4core.a
DAEMON    := $(BUILD)/ext4fuse
TOOLS     := $(patsubst src/tools/%.c,$(BUILD)/%,$(TOOL_SRC))
TESTS     := $(patsubst tests/unit/%.c,$(BUILD)/tests/%,$(TEST_SRC))

PROGRAMS  := $(if $(FUSE_SRC),$(DAEMON)) $(TOOLS)

# ---------------------------------------------------------------- targets
.PHONY: all release test check crash images clean help

# Keep object files that are only intermediate steps (tests, tools).
.SECONDARY:

all: $(LIBCORE) $(PROGRAMS)
	@echo "built ($(MODE)): $(notdir $(LIBCORE) $(PROGRAMS))"

release:
	@$(MAKE) --no-print-directory MODE=release all

# The core library. An empty archive is valid, so this works before any source exists.
$(LIBCORE): $(CORE_OBJ)
	@mkdir -p $(@D)
	@rm -f $@
	$(AR) rcs $@ $^

$(DAEMON): $(FUSE_OBJ) $(LIBCORE)
	@pkg-config --exists fuse3 || { echo "error: libfuse3 not found (sudo apt install libfuse3-dev)"; exit 1; }
	$(CC) $(LDFLAGS) -o $@ $(FUSE_OBJ) $(LIBCORE) $(FUSE_LIBS) $(LDLIBS)

$(BUILD)/%: $(OBJDIR)/src/tools/%.o $(LIBCORE)
	$(CC) $(LDFLAGS) -o $@ $< $(LIBCORE) $(LDLIBS)

$(BUILD)/tests/%: $(OBJDIR)/tests/unit/%.o $(LIBCORE)
	@mkdir -p $(@D)
	$(CC) $(LDFLAGS) -o $@ $< $(LIBCORE) $(LDLIBS)

# Only src/fuse/ sees the libfuse headers (AGENTS.md, section 3).
$(OBJDIR)/src/fuse/%.o: src/fuse/%.c
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(FUSE_CFLAGS) $(CFLAGS) -c $< -o $@

$(OBJDIR)/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

# ---------------------------------------------------------------- tests
test: images $(TESTS)
	@if [ -z "$(TESTS)" ]; then echo "no unit tests yet"; exit 0; fi; \
	fail=0; for t in $(TESTS); do \
	    if $$t; then echo "PASS $$t"; else echo "FAIL $$t"; fail=1; fi; \
	done; exit $$fail

# Integration and crash scripts get the build directory and the base image in the environment.
SCRIPT_ENV = BUILD=$(abspath $(BUILD)) BASE_IMG=$(abspath tests/images/base.img)

check: all images
	@scripts=$$(ls tests/integration/t_*.sh 2>/dev/null); \
	if [ -z "$$scripts" ]; then echo "no integration tests yet"; exit 0; fi; \
	fail=0; for s in $$scripts; do \
	    if $(SCRIPT_ENV) bash $$s; then echo "PASS $$s"; else echo "FAIL $$s"; fail=1; fi; \
	done; exit $$fail

crash: all images
	@scripts=$$(ls tests/crash/t_*.sh 2>/dev/null); \
	if [ -z "$$scripts" ]; then echo "no crash tests yet"; exit 0; fi; \
	fail=0; for s in $$scripts; do \
	    if $(SCRIPT_ENV) bash $$s; then echo "PASS $$s"; else echo "FAIL $$s"; fail=1; fi; \
	done; exit $$fail

# ---------------------------------------------------------------- images
IMAGES := tests/images/base.img tests/images/small.img

images: $(IMAGES)

# 128 MiB, 4 groups of 8192 blocks: has backup groups 1 and 3.
tests/images/base.img: scripts/mkimg.sh
	bash scripts/mkimg.sh $@ 128M 8192

# 32 MiB, 1 group: simplest layout for first tests.
tests/images/small.img: scripts/mkimg.sh
	bash scripts/mkimg.sh $@ 32M 32768

# ---------------------------------------------------------------- misc
clean:
	rm -rf build

help:
	@sed -n '3,10p' Makefile | sed 's/^# //'

-include $(CORE_OBJ:.o=.d) $(FUSE_OBJ:.o=.d) $(TOOL_OBJ:.o=.d) $(TEST_OBJ:.o=.d)
