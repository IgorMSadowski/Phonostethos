# Laptop scripts

`serve-usb-time.py` provides time on the laptop's USB Ethernet address `10.42.0.10`, port `10037`. The accompanying `phonostethos-time-server.service` is the user systemd unit installed in the original setup. Install the script in `~/.local/share/phonostethos-clock/` and the unit in `~/.config/systemd/user/` to use that setup.

```sh
systemctl --user daemon-reload
systemctl --user enable --now phonostethos-time-server.service
```

The Pi starts S60clock during boot. It retries rdate over TCP port 10037 until the laptop responds, while the rest of the system starts normally.  `abrir-phonostethos.sh` opens the Flutter GUI. Clock synchronization runs automatically on the Pi.
