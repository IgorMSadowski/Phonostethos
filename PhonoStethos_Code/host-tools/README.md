# Laptop scripts

`serve-usb-time.py` provides time on the laptop's USB Ethernet address `10.42.0.10`, port `10037`. The accompanying `phonostethos-time-server.service` is the user systemd unit installed in the original setup. Install the script in `~/.local/share/phonostethos-clock/` and the unit in `~/.config/systemd/user/` to use that setup.

```sh
systemctl --user daemon-reload
systemctl --user enable --now phonostethos-time-server.service
```

The Buildroot image snapshot does not contain a separate automatic Pi-side clock client. `abrir-phonostethos.sh` is the existing alternative launcher from the restoration backup. It synchronizes the Pi clock over SSH before opening Flutter (or accepts `--sync-only`). It requires a trusted SSH connection to `root@10.42.0.3` and the Pi's own credentials.
