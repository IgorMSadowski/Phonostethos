# PhonoStethos LED kernel module build.
# Kbuild compiles phonostethos_leds.c into phonostethos_leds.ko.
# The main Makefile passes the configured kernel path, architecture and compiler.
# Kbuild documentation: https://docs.kernel.org/kbuild/modules.html

# Tell Kbuild to compile this object as a loadable kernel module (.ko).
obj-m += phonostethos_leds.o

# Configured kernel source/build directory. The kernel module must match this kernel.
KDIR ?= /home/igor/buildroot/buildroot-2026.08/output/build/linux-custom
# Kernel target architecture.
ARCH ?= arm64
# Prefix used by Kbuild to locate the ARM64 compiler and related tools.
CROSS_COMPILE ?= /home/igor/buildroot/buildroot-2026.08/output/host/bin/aarch64-linux-

# Declare the available build tasks.
.PHONY: all clean install

# Build the external module. -C selects the kernel tree; M selects this module directory.
# The modules target is provided by the kernel Makefile.
all:
	$(MAKE) -C $(KDIR) M=$(CURDIR) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) modules

# Ask Kbuild to remove the generated module build files.
clean:
	$(MAKE) -C $(KDIR) M=$(CURDIR) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) clean

# Optional standalone installation rule. Compile first, then copy the module.
# DESTDIR is the destination filesystem prefix. The main Makefile installs directly.
install: all
	install -D -m 0644 phonostethos_leds.ko \
		$(DESTDIR)/lib/modules/$(shell $(MAKE) -s -C $(KDIR) kernelrelease)/extra/phonostethos_leds.ko
