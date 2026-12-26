# PhonoStethos

Raspberry Pi 4 embedded auscultation system and Linux Flutter GUI.

## Source layout

- `app/`: C++ server, pthread-based workers, DSP, storage and TCP protocol.
- `kernel-driver/`: custom LED character driver, udev rules and startup/mount scripts.
- `gui/phonostethos_gui/`: Flutter client for the laptop.
- `buildroot/`: project-specific Buildroot 2026.08 configuration and board overlay.
- `host-tools/`: laptop clock-server service and GUI launcher with SSH time synchronization.

## Raspberry Pi build

Use the configured Raspberry Pi 4 ARM64 Buildroot 2026.08 tree and its matching kernel. ALSA, FFTW3f, libsndfile and libudev are provided by the Buildroot configuration.

```sh
make BUILDROOT_DIR=/absolute/path/to/buildroot-2026.08
make install BUILDROOT_DIR=/absolute/path/to/buildroot-2026.08
```

The first command builds the server and kernel module. The second stages the server, module, rules and service scripts in `output/target`. Regenerate the Buildroot image before flashing it, or transfer the staged files to a Pi running the matching kernel. See `buildroot/README.md` for the board configuration.

The device uses `/dev/phonostethos_leds`, the USB mount point `/media/usb_storage`, and TCP `10.42.0.3:8080`.

## Flutter client

On the laptop, configure the USB Ethernet interface as `10.42.0.10/24`.

```sh
cd gui/phonostethos_gui
flutter pub get
flutter run -d linux
```

For the existing local time-server setup and the optional SSH-based clock synchronization launcher, see `host-tools/README.md`.
