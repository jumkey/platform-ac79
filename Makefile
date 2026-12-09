# AC79 Open-Source Bank 2 FreeRTOS Application Makefile
# Delegates to tools/build.py using board config in platform/ac79/boards/<BOARD>.json.

PYTHON     ?= python3
BOARD      ?= xiaodu_pcb
BUILD_DIR  ?= build-llvm23
EMU_BIN    ?=
PORT       ?=

BUILD_ARGS := --board $(BOARD) --build-dir $(BUILD_DIR)
ifneq ($(strip $(LLVM23_DIR)),)
BUILD_ARGS += --llvm23-dir $(LLVM23_DIR)
endif
ifneq ($(strip $(PORT)),)
FLASH_ARGS := --port $(PORT)
else
FLASH_ARGS :=
endif

.PHONY: all pack flash emu clean

all:
	$(PYTHON) tools/build.py $(BUILD_ARGS)

pack:
	$(PYTHON) tools/build.py $(BUILD_ARGS) --pack

flash:
	$(PYTHON) tools/build.py $(BUILD_ARGS) --flash $(FLASH_ARGS)

emu: pack
	@test -n "$(EMU_BIN)" || { echo "Set EMU_BIN=/path/to/xiaodu"; exit 1; }
	$(EMU_BIN) --headless --uboot $(BUILD_DIR)/emu_8m.bin

clean:
	rm -rf $(BUILD_DIR)
