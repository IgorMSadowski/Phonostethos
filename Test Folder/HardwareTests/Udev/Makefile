# Same cross-compilation style as DeviceDrivers/DD_AlsaTest/Makefile.
TARGET := UdevTest
SRC := UdevTest.c
BUILDROOT_DIR ?= /home/igor/buildroot/buildroot-2026.08
CROSS_COMPILE ?= $(BUILDROOT_DIR)/output/host/bin/aarch64-linux-
COMPILER := $(CROSS_COMPILE)gcc
CXX_COMPILER := $(CROSS_COMPILE)g++
THREAD_SUPPORT := ../../../PhonoStethos_Code/app
THREAD_SUPPORT_SRC := $(THREAD_SUPPORT)/src/ThreadSupport.cpp
THREAD_SUPPORT_HEADER := $(THREAD_SUPPORT)/include/phonostethos/ThreadSupport.h
BUILD_DIR ?= build-pi
FLAGS := -std=c11 -D_GNU_SOURCE -O2 -Wall -Wextra
CPPFLAGS := -I$(THREAD_SUPPORT)/include
LDLIBS := -ludev
PKG_CONFIG ?= pkg-config
# Only laptop builds use native pkg-config; the SDK finds its own ARM libraries.
ifeq ($(strip $(CROSS_COMPILE)),)
CPPFLAGS += $(shell $(PKG_CONFIG) --cflags libudev)
LDLIBS := $(shell $(PKG_CONFIG) --libs libudev) -lm
endif

.PHONY: all native clean
all: $(BUILD_DIR)/$(TARGET)

$(BUILD_DIR)/$(TARGET): $(BUILD_DIR)/$(TARGET).o $(BUILD_DIR)/ThreadSupport.o
	$(CXX_COMPILER) $^ -o $@ $(LDLIBS) -pthread

$(BUILD_DIR)/$(TARGET).o: $(SRC) $(THREAD_SUPPORT_HEADER)
	mkdir -p $(BUILD_DIR)
	$(COMPILER) $(CPPFLAGS) $(FLAGS) -c $(SRC) -o $@

$(BUILD_DIR)/ThreadSupport.o: $(THREAD_SUPPORT_SRC) $(THREAD_SUPPORT_HEADER)
	mkdir -p $(BUILD_DIR)
	$(CXX_COMPILER) $(CPPFLAGS) -std=c++17 -O2 -Wall -Wextra -pthread -c $(THREAD_SUPPORT_SRC) -o $@

native:
	$(MAKE) CROSS_COMPILE= BUILD_DIR=build-host all

clean:
	rm -f $(foreach dir,build-pi build-host,$(addprefix $(dir)/,$(TARGET) $(TARGET).o ThreadSupport.o))
