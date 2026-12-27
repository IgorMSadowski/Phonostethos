# Buildroot platform files

These files are the project-specific settings from the prepared Buildroot 2026.08 ARM64 tree. Use the same version of Buildroot and its Raspberry Pi 4 board support. This directory does not include Buildroot itself or its generated output.

1. Copy `board/phonostethos/` into the corresponding `board/` directory of Buildroot.
2. Copy `buildroot.config` to `.config` in that Buildroot directory and run `make olddefconfig`. Configure your own root login credentials.
3. Run `make`, then build and stage the PhonoStethos server and module using the project Makefile. Regenerate the filesystem/image with Buildroot.

The overlay configures the USB Ethernet gadget, static IP, ALSA, SSH, clock synchronization and automatic server startup. On the prepared development laptop, Buildroot applies the local board overlay first (including its SSH host keys) and the project overlay second, directly from this repository. For a fresh Buildroot installation, copying the board directory as described above is sufficient for the project configuration. SSH host private keys and the local root password are intentionally not included. Generate the target's own host keys and configure its own credentials.
