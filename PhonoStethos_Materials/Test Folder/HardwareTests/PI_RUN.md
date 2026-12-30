# Raspberry Pi test order

1. Stop the application with `/etc/init.d/S90phonostethos stop`.
2. Run `sh SystemTests/run_checks.sh` for the four automatic checks.
3. Run the ALSA live diagnostic using the configured capture and output PCM names.
4. Load the LED module if needed and run the LEDs diagnostic.
5. Run the TCP and Scheduling diagnostics using their READMEs.
6. Restart `/etc/init.d/S90phonostethos start` and follow `SystemTests/LiveAudio/README.md` and `SystemTests/ErrorHandling/README.md`.
