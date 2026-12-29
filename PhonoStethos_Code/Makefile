BUILDROOT_DIR ?= /home/igor/buildroot/buildroot-2026.08
BUILD_DIR ?= app/build-pi
KERNEL_DIR := $(BUILDROOT_DIR)/output/build/linux-custom
HOST_DIR := $(BUILDROOT_DIR)/output/host
TARGET_DIR ?= $(BUILDROOT_DIR)/output/target

# ARM64 compiler and compilation options.
CXX := $(HOST_DIR)/bin/aarch64-linux-g++
CXXFLAGS := -std=c++17 -O3 -Wall -Iapp/include -pthread

# Libraries supplied by Buildroot.
LDLIBS := -lasound -lfftw3f -lsndfile -ludev

# All application source files.
SRC := $(wildcard app/src/*.cpp)

# Kernel version used to install the matching LED module.
KERNEL_RELEASE = $(shell $(MAKE) -s -C $(KERNEL_DIR) kernelrelease)

.PHONY: all build driver install clean

# Build the application and kernel module.
all: build driver

# Compile and link the application directly with the ARM64 compiler.
build:
	mkdir -p $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(SRC) -o $(BUILD_DIR)/phonostethos-server $(LDLIBS)

# Build the external LED module using Kbuild.
driver:
	$(MAKE) -C kernel-driver KDIR=$(KERNEL_DIR) CROSS_COMPILE=$(HOST_DIR)/bin/aarch64-linux- ARCH=arm64

# Copy the binaries into the target filesystem after compiling them.
install: build driver
	install -D -m 0755 $(BUILD_DIR)/phonostethos-server $(TARGET_DIR)/usr/bin/phonostethos-server
	install -D -m 0644 kernel-driver/phonostethos_leds.ko $(TARGET_DIR)/lib/modules/$(KERNEL_RELEASE)/extra/phonostethos_leds.ko

# Remove the compiled server and kernel module build files.
clean:
	rm -f $(BUILD_DIR)/phonostethos-server
	$(MAKE) -C kernel-driver KDIR=$(KERNEL_DIR) clean
