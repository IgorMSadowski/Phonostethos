BUILDROOT_DIR ?= /home/igor/buildroot/buildroot-2026.08
CC := $(BUILDROOT_DIR)/output/host/bin/aarch64-linux-gcc

all:
	$(CC) -O2 -Wall LedTest.c -o LedTest

clean:
	rm -f LedTest

.PHONY: all clean
