# System tests

`make` builds FFTW, DSP, Pthreads and Protocol tests for the Pi. `make native` builds the laptop versions. Run `sh run_checks.sh pi` or `sh run_checks.sh host` to execute all four.

The `GUI` folder contains the Flutter protocol test launcher. Follow `LiveAudio` and `ErrorHandling` for hardware acceptance checks.
