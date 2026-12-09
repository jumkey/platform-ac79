CC      ?= cc
CFLAGS  ?= -O2 -Wall -Wextra -Werror -std=c11

UNAME_S := $(shell uname -s 2>/dev/null || echo Windows)

ifeq ($(UNAME_S),Darwin)
TARGET  := ac79-rom-flash
SRCS    := main.c scsi_macos.c
LDFLAGS := -framework IOKit -framework CoreFoundation
else ifeq ($(UNAME_S),Linux)
TARGET  := ac79-rom-flash
SRCS    := main.c scsi_linux.c
LDFLAGS :=
else
TARGET  := ac79-rom-flash.exe
SRCS    := main.c scsi_win.c
LDFLAGS :=
endif

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(SRCS) scsi_transport.h
	$(CC) $(CFLAGS) $(SRCS) -o $@ $(LDFLAGS)

clean:
	rm -f ac79-rom-flash ac79-rom-flash.exe
