# Main + worker coordination test

This folder provides a simple `run.sh` entry point for the project's existing complete-server test. Its single implementation is `PhonoStethos_Materials/Test Folder/AutomatedBackend/controller_tcp_test.py`; the launcher reuses that file so the two copies cannot drift apart.

## Run on the laptop

Install the native development packages listed in HardwareTests/README.md, then build the native server from the checkout:

```sh
cd /home/igor/Documents/Phonostethos
cmake -S "PhonoStethos_Materials/Test Folder/AutomatedBackend" -B /tmp/phonostethos-tests
cmake --build /tmp/phonostethos-tests --parallel
sh "PhonoStethos_Materials/Test Folder/SystemTests/Controller/run.sh" /tmp/phonostethos-tests/server/phonostethos-server
```

To use another native executable: `sh "PhonoStethos_Materials/Test Folder/SystemTests/Controller/run.sh" /absolute/path/to/phonostethos-server`.

Expected: PASS for gain, mode, TCP fragments and live telemetry. The test uses ALSA null and a temporary regular file for LEDs. It checks all supported commands, invalid gain/mode, split TCP commands and waveform/FFT frames. Physical audio and scheduling require the Pi.
