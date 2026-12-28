# AlsaTest Makefile.
# Compiles the standalone C program used to capture and play WAV audio.

# Test executable name.
TARGET := AlsaTest
# Source file for the audio hardware test.
SRC := AlsaTest.c
# Default Buildroot location.
BUILDROOT_DIR ?= /home/igor/buildroot/buildroot-2026.08
# ARM64 cross-compiler prefix.
CROSS_COMPILE ?= $(BUILDROOT_DIR)/output/host/bin/aarch64-linux-
# Select the C compiler.
COMPILER := $(CROSS_COMPILE)gcc
# Directory for the compiled test.
BUILD_DIR ?= build-pi
# Use C11, GNU/Linux API declarations, optimization and warnings.
FLAGS := -std=c11 -D_GNU_SOURCE -O2 -Wall -Wextra
# Extra preprocessor and include options.
CPPFLAGS :=
# Link ALSA, libsndfile and the math library.
LDLIBS := -lasound -lsndfile -lm
# Tool used to locate native library dependencies.
PKG_CONFIG ?= pkg-config
# With an empty compiler prefix, build for the laptop using its libraries.
ifeq ($(strip $(CROSS_COMPILE)),)
# Get ALSA and libsndfile include flags.
CPPFLAGS += $(shell $(PKG_CONFIG) --cflags alsa sndfile)
# Get native linker flags and add the math library.
LDLIBS := $(shell $(PKG_CONFIG) --libs alsa sndfile) -lm
endif

# Declare the available tasks.
.PHONY: all native clean
# Build the target executable by default.
all: $(BUILD_DIR)/$(TARGET)

# Recompile the executable when its source file changes.
$(BUILD_DIR)/$(TARGET): $(SRC)
# Create the build directory if needed.
	mkdir -p $(BUILD_DIR)
# Compile and link the test; $@ is the output target path.
	$(COMPILER) $(CPPFLAGS) $(FLAGS) $(SRC) -o $@ $(LDLIBS)

# Build a laptop version using the native C compiler.
native:
	$(MAKE) CROSS_COMPILE= BUILD_DIR=build-host all

# Remove the ARM64 and laptop test executables.
clean:
	rm -f build-pi/$(TARGET) build-host/$(TARGET)
