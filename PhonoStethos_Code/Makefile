# PhonoStethos main Makefile.
# Builds the ARM64 server and LED kernel module on the laptop.
# make install copies both binaries into Buildroot's target filesystem.
# Run Buildroot's make afterwards to generate the SD card image.
# GNU Make: https://www.gnu.org/software/make/manual/html_node/

# Buildroot location. ?= provides a default that can be overridden.
BUILDROOT_DIR ?= /home/igor/buildroot/buildroot-2026.08
# Directory for the generated Makefiles, object files and server executable.
BUILD_DIR ?= app/build-pi
# Absolute path to the CMake cross-compilation settings. := evaluates the value immediately.
TOOLCHAIN_FILE := $(abspath app/cmake/buildroot-aarch64.cmake)
# Configured Linux kernel tree used to build the LED module.
KERNEL_DIR ?= $(BUILDROOT_DIR)/output/build/linux-custom
# Buildroot tools that run on the laptop, including the ARM64 compiler.
HOST_DIR := $(BUILDROOT_DIR)/output/host
# Directory containing the files that Buildroot packages into the target filesystem.
TARGET_DIR ?= $(BUILDROOT_DIR)/output/target
# Read the kernel version when this variable is used. It selects the module directory.
KERNEL_RELEASE = $(shell $(MAKE) -s -C $(KERNEL_DIR) kernelrelease)

# These names represent tasks rather than files.
.PHONY: all configure build driver install clean

# Default target: build the server and LED driver.
all: build driver

# Generate the server build rules using CMakeLists.txt.
# -S selects the source directory; -B selects the build directory.
# -D passes the toolchain path, Buildroot location and Release build mode.
configure:
	cmake -S app -B $(BUILD_DIR) \
		-DCMAKE_TOOLCHAIN_FILE=$(TOOLCHAIN_FILE) \
		-DBUILDROOT_DIR=$(BUILDROOT_DIR) \
		-DCMAKE_BUILD_TYPE=Release

# Configure first, then compile and link the server. --parallel permits concurrent builds.
build: configure
	cmake --build $(BUILD_DIR) --parallel

# Run the kernel-driver Makefile with the matching kernel and ARM64 compiler prefix.
driver:
	$(MAKE) -C kernel-driver \
		KDIR=$(KERNEL_DIR) \
		CROSS_COMPILE=$(HOST_DIR)/bin/aarch64-linux- \
		ARCH=arm64

# Build both binaries before copying them into Buildroot.
# install -D creates parent directories; -m assigns file permissions.
install: build driver
# Install the executable in /usr/bin with executable permissions (0755).
	install -D -m 0755 $(BUILD_DIR)/phonostethos-server \
		$(TARGET_DIR)/usr/bin/phonostethos-server
# Install the kernel module under the matching kernel version (0644).
	install -D -m 0644 kernel-driver/phonostethos_leds.ko \
		$(TARGET_DIR)/lib/modules/$(KERNEL_RELEASE)/extra/phonostethos_leds.ko

# Delete generated application build files and ask Kbuild to clean the module.
clean:
	rm -rf app/build app/build-pi
# Run the clean target in the kernel-driver Makefile.
	$(MAKE) -C kernel-driver KDIR=$(KERNEL_DIR) clean
