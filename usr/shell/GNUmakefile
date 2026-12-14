
FILE_NAME = user_shell

override OUTPUT = init

# ====== Compiler & Linker ======
# GCC = /usr/local/x86_64-elf/bin/x86_64-elf-gcc
CC = $(TOOLCHAIN_PREFIX)gcc
CFLAGS := -g -Wall -Wextra -pedantic -std=gnu11 -Wno-vla -m64 -march=x86-64 \
           -fPIE -nostdlib -nostartfiles -fno-builtin \
		   -mno-mmx -mno-sse -mno-sse2 \
           -ffreestanding -fno-stack-protector -O2 -L ../libc/lib -lc

CPPFLAGS := -I ../../include -I src -isystem ../libc/include -isystem ../libplenja/include
# Never fall back to the host's headers; keep only the compiler's own, searched after libc's
CPPFLAGS += -nostdinc -isystem $(shell $(CC) -print-file-name=include)

# LD = /usr/local/x86_64-elf/bin/x86_64-elf-ld
LD = $(TOOLCHAIN_PREFIX)ld
# LINKER_FILE = linker.lds
LDFLAGS := -nostdlib -fPIE -pie -L ../libc/lib -Wl,--dynamic-linker=/usr/lib/ld.so -lc -z max-page-size=0x1000 ../libc/crt/crt*.o

OBJCOPY := $(TOOLCHAIN_PREFIX)objcopy

# ====== Directories ======
BUILD_DIR = build

# ====== Source and Object Files ======
SRC_FILES := $(shell find . -name '*.c')
PSF_FILES := $(shell find . -name '*.psf')
# OBJ_FILES := $(patsubst %.c, $(BUILD_DIR)/%.o, $(SRC_FILES))
OBJ_FILES := $(addprefix obj/,$(SRC_FILES:.c=.c.o) $(PSF_FILES:.psf=.psf.o))

# Use "find" to glob all *.c, *.S, and *.asm files in the tree and obtain the
# object and header dependency file names.
override SRCFILES := $(shell find -L src/ -type f 2>/dev/null | LC_ALL=C sort)
override CFILES := $(filter %.c,$(SRCFILES))
override ASFILES := $(filter %.S,$(SRCFILES))
override NASMFILES := $(filter %.asm,$(SRCFILES))
override PSFFILES := $(filter %.psf,$(SRCFILES))
override TETRIS_CFILES := apps/tetris/tetris.c apps/tetris/main.c
override TETRIS_OBJ := $(addprefix obj/,$(TETRIS_CFILES:.c=.c.o))
override PINT_CFILES := apps/pint/pint.c
override PINT_OBJ := $(addprefix obj/,$(PINT_CFILES:.c=.c.o))
override LIBPLENJA_LIBS := -L ../libplenja/lib -lplenja
override GUI_CFILES := apps/gui/main.c apps/gui/gfx.c
override SHMGFX_CFILES := apps/shmgfx/main.c
override SHMGFX_OBJ := $(addprefix obj/,$(SHMGFX_CFILES:.c=.c.o))
override TERM_CFILES := apps/term/main.c
override TERM_OBJ := $(addprefix obj/,$(TERM_CFILES:.c=.c.o))
override GUI_OBJ := $(addprefix obj/,$(GUI_CFILES:.c=.c.o)) obj/apps/gui/font.o
override OBJ := $(addprefix obj/,$(CFILES:.c=.c.o) $(ASFILES:.S=.S.o) $(NASMFILES:.asm=.asm.o) $(PSFFILES:.psf=.psf.o))
override HEADER_DEPS := $(addprefix obj/,$(CFILES:.c=.c.d) $(ASFILES:.S=.S.d))

# Default target. This must come first, before header dependencies.
.PHONY: all
all: bin/$(OUTPUT) bin/tetris bin/pint bin/gui bin/shmgfx bin/term

# Include header dependencies.
-include $(HEADER_DEPS)

# Link rules for the final executable.
bin/$(OUTPUT): GNUmakefile linker.lds $(OBJ)
	mkdir -p "$$(dirname $@)"
	$(CC) $(OBJ) $(CFLAGS) $(LDFLAGS) -o $@

bin/tetris: GNUmakefile linker.lds $(TETRIS_OBJ)
	mkdir -p "$$(dirname $@)"
	$(CC) $(TETRIS_OBJ) $(CFLAGS) $(LDFLAGS) -o $@

bin/pint: GNUmakefile linker.lds $(PINT_OBJ)
	mkdir -p "$$(dirname $@)"
	$(CC) $(PINT_OBJ) $(CFLAGS) $(LDFLAGS) $(LIBPLENJA_LIBS) -o $@

bin/gui: GNUmakefile linker.lds $(GUI_OBJ)
	mkdir -p "$$(dirname $@)"
	$(CC) $(GUI_OBJ) $(CFLAGS) $(LDFLAGS) -o $@

bin/shmgfx: GNUmakefile linker.lds $(SHMGFX_OBJ)
	mkdir -p "$$(dirname $@)"
	$(CC) $(SHMGFX_OBJ) $(CFLAGS) $(LDFLAGS) $(LIBPLENJA_LIBS) -o $@

bin/term: GNUmakefile linker.lds $(TERM_OBJ)
	mkdir -p "$$(dirname $@)"
	$(CC) $(TERM_OBJ) $(CFLAGS) $(LDFLAGS) $(LIBPLENJA_LIBS) -o $@

# The console font, embedded as _binary_ter_v16b_psf_start. objcopy names symbols after the path it's given, so it's run
# from the font's directory.
obj/apps/gui/font.o: ../../src/fonts/ter-v16b.psf GNUmakefile
	mkdir -p "$$(dirname $@)"
	cd $(dir $<) && $(OBJCOPY) -O elf64-x86-64 -B i386 -I binary $(notdir $<) $(CURDIR)/$@

# Compilation rules for *.c files.
obj/%.c.o: %.c GNUmakefile
	mkdir -p "$$(dirname $@)"
	$(CC) $(CFLAGS) $(CPPFLAGS) -c $< -o $@

obj/%.S.o: %.S GNUmakefile
	mkdir -p "$$(dirname $@)"
	$(CC) $(CFLAGS) $(CPPFLAGS) -c $< -o $@

# Compilation rules for *.psf files.
obj/%.psf.o: %.psf GNUmakefile
	mkdir -p "$$(dirname $@)"
	$(OBJCOPY) -O elf64-x86-64 -B i386 -I binary $< $@

# Remove object files and the final executable.
.PHONY: clean
clean:
	rm -rf bin obj