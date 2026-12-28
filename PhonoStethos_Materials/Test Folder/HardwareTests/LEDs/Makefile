# LedTest Makefile.
# Compiles the standalone C program that sends LED mask bytes through the driver.

# Test executable name.
TARGET := LedTest
# Source file for the hardware test.
SRC := LedTest.c
# Default Buildroot location.
BUILDROOT_DIR ?= /home/igor/buildroot/buildroot-2026.08
# ARM64 cross-compiler prefix.
CROSS_COMPILE ?= $(BUILDROOT_DIR)/output/host/bin/aarch64-linux-
# Select the C compiler.
COMPILER := $(CROSS_COMPILE)gcc
# Directory for the compiled test.
BUILD_DIR ?= build-pi
# Use C11, optimization level 2 and compiler warnings.
FLAGS := -std=c11 -O2 -Wall -Wextra

# Declare the available tasks.
.PHONY: all clean
# Build the test executable by default.
all: $(BUILD_DIR)/$(TARGET)

# Recompile the executable when its source file changes.
$(BUILD_DIR)/$(TARGET): $(SRC)
# Create the output directory if needed.
	mkdir -p $(BUILD_DIR)
# Compile the C file; $@ is the output target path.
	$(COMPILER) $(CPPFLAGS) $(FLAGS) $(SRC) -o $@

# Remove the compiled test executable.
clean:
	rm -f $(BUILD_DIR)/$(TARGET)
