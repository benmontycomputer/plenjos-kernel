# Builds selected sbase tools against plenjOS's libc.
#
# upstream/ is never modified: it is copied to build/src, the patches in patches/ are applied to the copy (in file name
# order), and the copy is what gets compiled.

# ====== What to build ======
# Add tools here as your libc becomes able to build them.
TOOLS := true false echo cat ls which yes

# Files from libutil/ and libutf/ that those tools need, without ".c". They go into a static library, so a tool only
# links the members it uses. For example, echo needs: libutil/eprintf libutil/fshut libutil/putword
LIB_SRCS := libutil/eprintf libutil/fshut libutil/putword libutil/concat libutil/writeall libutil/ealloc \
			libutil/eregcomp libutil/reallocarray libutil/human

# All of libutf. A tool still only links the members it uses.
LIB_SRCS += $(sort $(patsubst upstream/%.c,%,$(wildcard upstream/libutf/*.c)))

# ====== Toolchain ======
TOOLCHAIN_PREFIX ?= x86_64-elf-
CC := $(TOOLCHAIN_PREFIX)gcc
AR := $(TOOLCHAIN_PREFIX)ar

CFLAGS := -g -O2 -Wall -Wextra -std=gnu11 -m64 -march=x86-64 -fPIE -ffreestanding -fno-builtin \
          -fno-stack-protector -mno-mmx -mno-sse -mno-sse2

# The defines match upstream's Makefile
CPPFLAGS := -DPREFIX=\"/usr\" -D_DEFAULT_SOURCE -D_NETBSD_SOURCE -D_BSD_SOURCE -D_XOPEN_SOURCE=700 \
            -D_FILE_OFFSET_BITS=64 -isystem ../libc/include -I ../../include
# Never fall back to the host's headers; keep only the compiler's own, searched after libc's
CPPFLAGS += -nostdinc -isystem $(shell $(CC) -print-file-name=include)

LDFLAGS := -nostdlib -nostartfiles -pie -Wl,--dynamic-linker=/usr/lib/ld.so -Wl,-z,max-page-size=0x1000
LDLIBS  := -L ../libc/lib -lc -lgcc

CRT_OBJS := $(wildcard ../libc/crt/*.o)
LIBC     := ../libc/lib/libc.so

# ====== Directories ======
UPSTREAM  := upstream
BUILD_DIR := build
SRC_DIR   := $(BUILD_DIR)/src
OBJ_DIR   := $(BUILD_DIR)/obj
BIN_DIR   := bin

STAMP    := $(BUILD_DIR)/.patched
PATCHES  := $(sort $(wildcard patches/*.patch))
UP_FILES := $(wildcard $(UPSTREAM)/*.[ch] $(UPSTREAM)/libutil/*.[ch] $(UPSTREAM)/libutf/*.[ch])

TOOL_OBJS := $(addprefix $(OBJ_DIR)/,$(addsuffix .o,$(TOOLS)))
LIB_OBJS  := $(addprefix $(OBJ_DIR)/,$(addsuffix .o,$(LIB_SRCS)))
LIB       := $(if $(LIB_OBJS),$(BUILD_DIR)/libsbase.a)

.PHONY: all clean
# Don't leave half-written outputs behind
.DELETE_ON_ERROR:

all: $(addprefix $(BIN_DIR)/,$(TOOLS))

# ====== Patched copy of the sources ======
# patches/ itself is a prerequisite so that adding or removing a patch rebuilds the copy.
$(STAMP): $(UP_FILES) $(PATCHES) $(wildcard patches) GNUmakefile
	@test -f $(UPSTREAM)/Makefile || { echo "sbase is missing; run: git submodule update --init" >&2; exit 1; }
	rm -rf $(SRC_DIR) $(OBJ_DIR)
	mkdir -p $(SRC_DIR)
	cp -R $(UPSTREAM)/. $(SRC_DIR)/
	rm -rf $(SRC_DIR)/.git
	set -e; for p in $(PATCHES); do echo "Applying $$p"; patch -s -p1 -d $(SRC_DIR) < $$p; done
	touch $@

# ====== Compile ======
# The sources only exist once the stamp has been made, so the rule depends on that instead. The objects are listed
# explicitly because make 3.81 (macOS) misses rebuilds when they are intermediate files.
$(TOOL_OBJS) $(LIB_OBJS): $(OBJ_DIR)/%.o: $(STAMP)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(CPPFLAGS) -c $(SRC_DIR)/$*.c -o $@

$(BUILD_DIR)/libsbase.a: $(LIB_OBJS) GNUmakefile
	rm -f $@
	$(AR) rcs $@ $(LIB_OBJS)

# ====== Link ======
$(BIN_DIR)/%: $(OBJ_DIR)/%.o $(LIB) $(CRT_OBJS) $(LIBC) GNUmakefile
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(LDFLAGS) $(CRT_OBJS) $< $(LIB) $(LDLIBS) -o $@

clean:
	rm -rf $(BUILD_DIR) $(BIN_DIR)
