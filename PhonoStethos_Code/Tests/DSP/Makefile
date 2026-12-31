BUILDROOT_DIR ?= /home/igor/buildroot/buildroot-2026.08
CXX := $(BUILDROOT_DIR)/output/host/bin/aarch64-linux-g++

all:
	$(CXX) -O2 -Wall -std=c++17 -I../../app/include DspTest.cpp ../../app/src/DspProcessor.cpp -o DspTest -lfftw3f -lm

clean:
	rm -f DspTest

.PHONY: all clean
