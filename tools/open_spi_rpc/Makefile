LLVM23_DIR ?= $(shell python3 ../toolchain.py --no-download 2>/dev/null | sed -n 's/^root=//p')
CC         := $(LLVM23_DIR)/bin/clang
LD         := $(LLVM23_DIR)/bin/ld.lld
OBJCOPY    := $(LLVM23_DIR)/bin/llvm-objcopy
OBJDUMP    := $(LLVM23_DIR)/bin/llvm-objdump

CFLAGS := -target pi32v2 -mcpu=r3 -Oz -fno-common -integrated-as \
          -ffreestanding -fno-builtin -Wall -Wextra -Werror

.PHONY: all clean disasm

all: ../../bootloader/pc0_spi_stub.bin

stub.o: stub.c
	$(CC) $(CFLAGS) -c $< -o $@

stub.elf: stub.o stub.ld
	$(LD) -T stub.ld --gc-sections -o $@ stub.o

../../bootloader/pc0_spi_stub.bin: stub.elf
	$(OBJCOPY) -O binary $< $@
	@ls -lh $< $@

disasm: stub.elf
	$(OBJDUMP) -d $<

clean:
	rm -f stub.o stub.elf
