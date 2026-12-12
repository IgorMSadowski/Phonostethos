# Same cross-compilation style as DeviceDrivers/DD_AlsaTest/Makefile.
TARGET := FileIOTest
SRC := FileIOTest.cpp ../../../PhonoStethos_Code/app/src/FileIoManager.cpp ../../../PhonoStethos_Code/app/src/ThreadSupport.cpp
BUILDROOT_DIR ?= /home/igor/buildroot/buildroot-2026.08
CROSS_COMPILE ?= $(BUILDROOT_DIR)/output/host/bin/aarch64-linux-
COMPILER := $(CROSS_COMPILE)g++
BUILD_DIR ?= build-pi
FLAGS := -std=c++17 -O2 -Wall -Wextra
CPPFLAGS := -I../../../PhonoStethos_Code/app/include
LDLIBS := -lsndfile -pthread
PKG_CONFIG ?= pkg-config
# Only laptop builds use native pkg-config; the SDK finds its own ARM libraries.
ifeq ($(strip $(CROSS_COMPILE)),)
CPPFLAGS += $(shell $(PKG_CONFIG) --cflags sndfile)
LDLIBS := $(shell $(PKG_CONFIG) --libs sndfile) -lm -pthread
endif

.PHONY: all native clean
all: $(BUILD_DIR)/$(TARGET)

$(BUILD_DIR)/$(TARGET): $(SRC) $(wildcard ../../../PhonoStethos_Code/app/include/phonostethos/*.h)
	mkdir -p $(BUILD_DIR)
	$(COMPILER) $(CPPFLAGS) $(FLAGS) $(SRC) -o $@ $(LDLIBS)

native:
	$(MAKE) CROSS_COMPILE= BUILD_DIR=build-host all

clean:
	rm -f build-pi/$(TARGET) build-host/$(TARGET)
