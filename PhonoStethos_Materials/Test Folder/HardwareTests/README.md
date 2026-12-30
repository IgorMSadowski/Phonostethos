# Hardware diagnostics

Build using `make` for Raspberry Pi or `make native` for supported laptop tests. Stop the application before standalone hardware checks to release the audio devices and LED driver.

- ALSA: live microphone-to-headphones transfer.
- LEDs: three filter-mode indicators.
- TCP: USB Ethernet communication.
- Scheduling: three thread affinity and priority checks.

Run `./package_pi.sh` to produce the Pi test package. See `PI_RUN.md` for the order of operation.
