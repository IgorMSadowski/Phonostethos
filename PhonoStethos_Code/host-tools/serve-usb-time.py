#!/usr/bin/env python3
"""Serve the laptop's time to the PhonoStethos Pi over USB Ethernet."""
import socket
import struct
import time

LAPTOP = "10.42.0.10"
PI = "10.42.0.3"
PORT = 10037
RFC868_EPOCH_OFFSET = 2_208_988_800

while True:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as listener:
        listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        try:
            listener.bind((LAPTOP, PORT))
            listener.listen(4)
        except OSError:
            # The USB profile may not have its address yet.
            time.sleep(2)
            continue

        while True:
            client, peer = listener.accept()
            with client:
                if peer[0] != PI:
                    continue
                client.settimeout(1)
                stamp = (int(time.time()) + RFC868_EPOCH_OFFSET) & 0xFFFFFFFF
                try:
                    client.sendall(struct.pack("!I", stamp))
                except OSError:
                    pass
