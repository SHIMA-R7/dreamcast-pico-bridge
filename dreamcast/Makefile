CROSS ?= sh-elf-
CC = $(CROSS)gcc
OBJCOPY = $(CROSS)objcopy
CFLAGS = -m4-single-only -ml -O3 -ffreestanding -fno-builtin -fomit-frame-pointer
LDFLAGS = -nostdlib -Wl,-T,dc_spi.ld

all: dc_gd_integrated_v2.srec

dc_gd_integrated_v2.elf: dc_gd_integrated_v2.c start.s bios.s dc_spi.ld
	$(CC) $(CFLAGS) $(LDFLAGS) start.s bios.s dc_gd_integrated_v2.c -lgcc -o $@

dc_gd_integrated_v2.srec: dc_gd_integrated_v2.elf
	$(OBJCOPY) -O srec $< $@

.PHONY: all
