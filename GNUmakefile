SUBDIRS = usr/ldso usr/libc usr/libplenja usr/shell usr/sbase

# Nuke built-in rules and variables.
MAKEFLAGS += -rR
.SUFFIXES:

# This is the name that our final executable will have.
# Change as needed.
override OUTPUT := myos

# User controllable toolchain and toolchain prefix.
TOOLCHAIN :=
TOOLCHAIN_PREFIX :=
ifneq ($(TOOLCHAIN),)
    ifeq ($(TOOLCHAIN_PREFIX),)
        TOOLCHAIN_PREFIX := $(TOOLCHAIN)-
    endif
endif

# User controllable C compiler command.
ifneq ($(TOOLCHAIN_PREFIX),)
    CC := $(TOOLCHAIN_PREFIX)gcc
else
    CC := cc
endif

# User controllable linker command.
LD := $(TOOLCHAIN_PREFIX)ld

# User controllable objcopy command.
OBJCOPY := $(TOOLCHAIN_PREFIX)objcopy

# User controllable strip command.
STRIP := $(TOOLCHAIN_PREFIX)strip

# Defaults overrides for variables if using "llvm" as toolchain.
ifeq ($(TOOLCHAIN),llvm)
    CC := clang
    LD := ld.lld
endif

# User controllable C flags.
CFLAGS := -g -O2 -pipe

# User controllable C preprocessor flags. We set none by default.
CPPFLAGS :=

# User controllable nasm flags.
NASMFLAGS := -F dwarf -g

# User controllable linker flags. We set none by default.
LDFLAGS :=

# Check if CC is Clang.
override CC_IS_CLANG := $(shell ! $(CC) --version 2>/dev/null | grep -q '^Target: '; echo $$?)

# If the C compiler is Clang, set the target as needed.
ifeq ($(CC_IS_CLANG),1)
    override CC += \
        -target x86_64-unknown-none-elf
endif

# Internal C flags that should not be changed by the user.
# VLAs are banned because they can cause stack overflows in kernel code.
# If LTO is enabled, we will either need memory fences or forced no-inlines on the functions in lock.c
override CFLAGS += \
    -Wall \
    -Wextra \
    -std=gnu23 \
	-Wvla \
	-pedantic \
    -ffreestanding \
    -fno-stack-protector \
	-Wframe-larger-than=1024 \
	-Wpointer-arith \
	-Wmissing-prototypes \
	-Wstrict-prototypes \
	-Werror \
	-Wno-error=unused-parameter \
	-Wno-error=comment \
	-Wno-error=unused-function \
    -fno-stack-check \
	-fno-omit-frame-pointer \
    -fno-lto \
    -fno-PIC \
    -m64 \
    -march=x86-64 \
    -mno-80387 \
    -mno-mmx \
    -mno-sse \
    -mno-sse2 \
    -mno-red-zone \
    -mcmodel=kernel

# Internal C preprocessor flags that should not be changed by the user.
override CPPFLAGS := \
    -I src \
	-I include \
    $(CPPFLAGS) \
    -DLIMINE_API_REVISION=3 \
    -MMD \
    -MP

# Internal nasm flags that should not be changed by the user.
override NASMFLAGS := \
    -f elf64 \
    $(NASMFLAGS) \
    -Wall

# Internal linker flags that should not be changed by the user.
override LDFLAGS += \
    -m elf_x86_64 \
    -nostdlib \
    -static \
    -z max-page-size=0x1000 \
    -T linker.lds

# Use "find" to glob all *.c, *.S, and *.asm files in the tree and obtain the
# object and header dependency file names.
override SRCFILES := $(shell find -L src -type f 2>/dev/null | LC_ALL=C sort)
override CFILES := $(filter %.c,$(SRCFILES))
override ASFILES := $(filter %.S,$(SRCFILES))
override NASMFILES := $(filter %.asm,$(SRCFILES))
override PSFFILES := $(filter %.psf,$(SRCFILES))
override OBJ := $(addprefix obj/,$(CFILES:.c=.c.o) $(ASFILES:.S=.S.o) $(NASMFILES:.asm=.asm.o) $(PSFFILES:.psf=.psf.o))
override HEADER_DEPS := $(addprefix obj/,$(CFILES:.c=.c.d) $(ASFILES:.S=.S.d))

override ROOT_BIN_DIR := root/bin
override ROOT_LIB_DIR := root/lib
override ROOT_BOOT_DIR := root/boot

# Default target. This must come first, before header dependencies.
.PHONY: all $(SUBDIRS) $(ROOT_BIN_DIR) $(ROOT_BOOT_DIR) $(ROOT_LIB_DIR)

all: $(ROOT_BIN_DIR) $(ROOT_BOOT_DIR) $(ROOT_LIB_DIR) bin/$(OUTPUT) $(SUBDIRS)

# Copies programs or libraries ($1) into a directory under root/ ($2), without the symbols and debug info that would
# only slow down loading them. The originals keep these for debugging.
define install_stripped
for f in $(1); do $(STRIP) -o $(2)/$$(basename $$f) $$f || exit 1; done
endef

# Subdir dependencies
usr/shell: usr/libc usr/libplenja
	$(MAKE) -C $@
	$(call install_stripped,usr/shell/bin/*,root/bin)

usr/sbase: usr/libc
	$(MAKE) -C $@
	$(call install_stripped,usr/sbase/bin/*,root/bin)

usr/libplenja: usr/libc
	$(MAKE) -C $@
	$(call install_stripped,usr/libplenja/lib/*,root/lib)

usr/libc: usr/ldso
	$(MAKE) -C $@
	$(call install_stripped,usr/libc/lib/*,root/lib)

usr/ldso:
	$(MAKE) -C $@
	$(call install_stripped,usr/ldso/lib/*,root/lib)

# Include header dependencies.
-include $(HEADER_DEPS)

# Create directories
$(ROOT_BOOT_DIR):
	mkdir -p root/boot

$(ROOT_BIN_DIR):
	mkdir -p root/bin

$(ROOT_LIB_DIR):
	mkdir -p root/lib

# Link rules for the final executable.
bin/$(OUTPUT): GNUmakefile linker.lds $(OBJ)
	mkdir -p "$$(dirname $@)"
	$(LD) $(OBJ) $(LDFLAGS) -o $@
	cp $@ root/boot/

# Compilation rules for *.c files.
obj/%.c.o: %.c GNUmakefile
	mkdir -p "$$(dirname $@)"
	$(CC) $(CFLAGS) $(CPPFLAGS) -c $< -o $@

# Compilation rules for *.S files.
obj/%.S.o: %.S GNUmakefile
	mkdir -p "$$(dirname $@)"
	$(CC) $(CFLAGS) $(CPPFLAGS) -c $< -o $@

# Compilation rules for *.asm (nasm) files.
obj/%.asm.o: %.asm GNUmakefile
	mkdir -p "$$(dirname $@)"
	nasm $(NASMFLAGS) $< -o $@

# Compilation rules for *.psf files.
obj/%.psf.o: %.psf GNUmakefile
	mkdir -p "$$(dirname $@)"
	$(OBJCOPY) -O elf64-x86-64 -B i386 -I binary $< $@

# Remove object files and the final executable.
.PHONY: clean
clean:
	rm -rf bin obj root
	$(MAKE) -C usr/ldso clean
	$(MAKE) -C usr/libc clean
	$(MAKE) -C usr/libplenja clean
	$(MAKE) -C usr/shell clean
	$(MAKE) -C usr/sbase clean