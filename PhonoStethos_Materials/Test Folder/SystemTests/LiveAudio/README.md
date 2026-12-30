# Live auscultation acceptance test

Start the server on the Pi and connect the Flutter GUI via USB Ethernet. Set gain to 1x and use normal listening volume.

| Action | Expected result |
|---|---|
| Speak or tap near the microphone | Sound is heard in the headphones, waveform and FFT update. |
| Select GENERAL, HEART and LUNG | Filter changes and the corresponding mode LED illuminates. |
| Change gain to 0.5x, 1x and 2x | Audible level changes smoothly. |
| Disconnect and reconnect the laptop USB Ethernet link | Live sound continues, GUI reconnects and reads current mode/gain. |
| Stop the server | Threads terminate and LEDs turn off. |
