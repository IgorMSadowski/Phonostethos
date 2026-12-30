# Live ALSA test

Stop the PhonoStethos server before running this test. Use normal listening volume.

```sh
make
./build-pi/AlsaTest phono_capture_48k 'plughw:CARD=Headphones,DEV=0'
```

Set `ALSA_CONFIG_PATH=/etc/phonostethos/asound.conf` if the capture PCM name is supplied by the project configuration. Expected result is five seconds of microphone audio in the headphones and a PASS message. On a PC with ALSA, `AlsaTest null null` tests sample transfer without audio hardware.
