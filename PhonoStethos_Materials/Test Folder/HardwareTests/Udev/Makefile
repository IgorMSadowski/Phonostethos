# Same cross-compilation style as PhonoStethos_Materials/Archive/DeviceDrivers/DD_AlsaTest/Makefile.
TARGET := UdevTest
SRC := UdevTest.c
BUILDROOT_DIR ?= /home/igor/buildroot/buildroot-2026.08
CROSS_COMPILE ?= $(BUILDROOT_DIR)/output/host/bin/aarch64-linux-
COMPILER := $(CROSS_COMPILE)gcc
BUILD_DIR ?= build-pi
FLAGS := -std=c11 -D_GNU_SOURCE -O2 -Wall -Wextra
LDLIBS := -ludev
PKG_CONFIG ?= pkg-config
# Only laptop builds use native pkg-config; the SDK finds its own ARM libraries.
ifeq ($(strip $(CROSS_COMPILE)),)
CPPFLAGS += $(shell $(PKG_CONFIG) --cflags libudev)
LDLIBS := $(shell $(PKG_CONFIG) --libs libudev) -lm
endif

.PHONY: all native clean
all: $(BUILD_DIR)/$(TARGET)

$(BUILD_DIR)/$(TARGET): $(SRC)
	mkdir -p $(BUILD_DIR)
	$(COMPILER) $(CPPFLAGS) $(FLAGS) $(SRC) -o $@ $(LDLIBS)

native:
	$(MAKE) CROSS_COMPILE= BUILD_DIR=build-host all

clean:
	rm -f $(foreach dir,build-pi build-host,$(addprefix $(dir)/,$(TARGET)))
