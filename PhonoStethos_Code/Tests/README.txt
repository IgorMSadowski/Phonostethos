PHONOSTETHOS - TESTS

LedTest: LED driver and circuit.
AlsaTest: microphone and headphones.
FftwTest: FFTW library.
DspTest: filters, gain, limiter and FFT.

1. Compile on the laptop

Connect the Raspberry Pi via USB. Build each test with the Buildroot ARM64 compiler.

cd ~/Documents/Phonostethos/PhonoStethos_Code/Tests

make -C LEDs
make -C ALSA
make -C FFTW
make -C DSP

2. Transfer the executables

From the same directory on the laptop:

scp LEDs/LedTest ALSA/AlsaTest FFTW/FftwTest DSP/DspTest root@10.42.0.3:/tmp/
ssh root@10.42.0.3
cd /tmp

3. Run the LED hardware test on the Raspberry Pi

Stop the application to give the hardware tests exclusive access. The stop
script also unloads the LED driver, so load it again before the LED test.

/etc/init.d/S90phonostethos stop
insmod /lib/modules/$(uname -r)/extra/phonostethos_leds.ko
./LedTest

Observe each LED for one second: HEART (GPIO17), LUNG (GPIO27), GENERAL
(GPIO22), all on and all off. PASS confirms that the driver accepted the
writes. Visually verify the physical LEDs.

4. Run the ALSA hardware test on the Raspberry Pi

Connect the microphone and headphones and use normal listening volume.

ALSA_CONFIG_PATH=/etc/phonostethos/asound.conf ./AlsaTest phono_capture_48k 'plughw:CARD=Headphones,DEV=0'

Expected result: five seconds of live microphone audio in the headphones
and a PASS message. Listen to confirm that the audio is audible.

5. Run the software tests on the Raspberry Pi

./FftwTest
./DspTest

These tests use generated samples and require no audio hardware or GUI.
FFTW should report bin 128 (1000 Hz), amplitude approximately 1.
DSP should pass all three filters, gain 0.5 and 2, PCM16 limits
(-32768 to 32767), and the 500 Hz FFT (bin 64, amplitude approximately 0.25).

6. Restore normal operation

/etc/init.d/S90phonostethos start

Each test returns 0 on success and a nonzero exit status on failure.

7. View PhonoStethos logs (Raspberry Pi)

Read the entire server log:
cat /run/phonostethos-server.log

Follow the log live while testing the audio and GUI:
tail -f /run/phonostethos-server.log

Press Ctrl+C to stop following the log. The server continues running.

Show ALSA XRUN messages:
grep XRUN /run/phonostethos-server.log

ALSA XRUN: microphone overrun - the capture buffer overflowed.
ALSA XRUN: headphone underrun - the output buffer ran out of samples.

The S90phonostethos script redirects server stdout and stderr to this file.
The log is temporary and is overwritten when the server starts again.

View kernel messages, including LED driver messages:
dmesg | grep -i phonostethos

Leave the SSH session:
exit
