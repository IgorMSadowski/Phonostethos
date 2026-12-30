# Error handling checks

| Test | Expected result |
|---|---|
| Start the server with an invalid capture PCM name | GUI reports microphone error (3). |
| Start with an invalid output PCM name | GUI reports output error (15). |
| Missing LED device | GUI reports LED error (19). |
| Disconnect and reconnect USB Ethernet | GUI reports disconnection and restores the current state on reconnect. |
| Invalid mode or gain over TCP | Command rejected, current state retained. |
| Malformed protocol frame | Decoder rejects it. |

Use a temporary server configuration for failure tests. Restore normal configuration and repeat the LiveAudio test afterwards.
