# libplenja: string + file helpers for user programs. Built against the in-tree libc and installed into root/lib by
# the top-level GNUmakefile. Consumers use -isystem usr/libplenja/include and -L usr/libplenja/lib -lplenja.

TOOLCHAIN_PREFIX ?= x86_64-elf-

CC = $(TOOLCHAIN_PREFIX)gcc
LD = $(TOOLCHAIN_PREFIX)ld
OBJCOPY = $(TOOLCHAIN_PREFIX)objcopy

CFLAGS   = -m64 -ffreestanding -fno-builtin -fno-stack-protector -g -O2 -Wall -Wextra \
           -mno-mmx -mno-sse -mno-sse2 -fPIC -MMD -MP
CPPFLAGS = -I include -isystem ../libc/include -I ../../include
# Never fall back to the host's headers; keep only the compiler's own, searched after libc's
CPPFLAGS += -nostdinc -isystem $(shell $(CC) -print-file-name=include)

SRCS    := fs/libplenja-fs.c str/libplenja-str.c gui/libplenja-gui.c
OBJS    := $(patsubst %.c,obj/%.c.o,$(SRCS)) obj/gui/font.o
DEPS    := $(OBJS:.o=.d)

.PHONY: all clean
all: lib/libplenja.so

obj/%.c.o: %.c Makefile
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(CPPFLAGS) -c $< -o $@

# The console font, embedded as _binary_ter_v16b_psf_start. objcopy names symbols after the path it's given, so it's run
# from the font's directory.
obj/gui/font.o: ../../src/fonts/ter-v16b.psf Makefile
	mkdir -p $(dir $@)
	cd $(dir $<) && $(OBJCOPY) -I binary -O elf64-x86-64 --rename-section .data=.rodata,alloc,load,readonly,data,contents $(notdir $<) $(abspath $@)

lib/libplenja.so: $(OBJS)
	mkdir -p $(dir $@)
	$(LD) -shared -o $@ $^

-include $(DEPS)

clean:
	rm -rf obj lib
