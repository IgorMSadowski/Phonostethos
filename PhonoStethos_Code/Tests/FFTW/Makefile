BUILDROOT_DIR ?= /home/igor/buildroot/buildroot-2026.08
CC := $(BUILDROOT_DIR)/output/host/bin/aarch64-linux-gcc

all:
	$(CC) -O2 -Wall FftwTest.c -o FftwTest -lfftw3f -lm

clean:
	rm -f FftwTest

.PHONY: all clean
