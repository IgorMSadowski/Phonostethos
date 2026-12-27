TARGET := LedTest
SRC := LedTest.c
BUILDROOT_DIR ?= /home/igor/buildroot/buildroot-2026.08
CROSS_COMPILE ?= $(BUILDROOT_DIR)/output/host/bin/aarch64-linux-
COMPILER := $(CROSS_COMPILE)gcc
BUILD_DIR ?= build-pi
FLAGS := -std=c11 -O2 -Wall -Wextra

.PHONY: all clean
all: $(BUILD_DIR)/$(TARGET)

$(BUILD_DIR)/$(TARGET): $(SRC)
	mkdir -p $(BUILD_DIR)
	$(COMPILER) $(CPPFLAGS) $(FLAGS) $(SRC) -o $@

clean:
	rm -f $(BUILD_DIR)/$(TARGET)
