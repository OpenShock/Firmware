# LAN API v1

Run `python scripts/lan_setup.py` with pyserial installed in a private terminal. USB mode reads the current state and can replace the key or disable access without exporting other secrets. Opening the port may reset the board. Save the new key in a password manager before confirming the restart. Use status mode after reboot with Python 3.13+ and TLS PSK support to verify connectivity without transmitting RF.

This experimental service is off by default. A trusted serial owner can provision a unique 32-byte random key offline (for example with Python secrets.token_hex(32)). Read the complete configuration over USB with jsonconfig, change only the lan object to {"apiKeyEnabled":true,"apiKey":"<64 hex digits>"} and submit the complete document with jsonconfig. Never put the key in screenshots, shared logs or shell history. Disable with apiKeyEnabled false and an empty key. A settings import restarts the hub. Replacing the key revokes previous clients.

Connect to TCP port 8843 on the station IPv4 address or preferred Ethernet address. The server binds the selected interface and accepts one TLS 1.2 PSK client with identity openshock and the decoded binary key. There is no plaintext fallback. Support requires a client with TLS PSK, so a browser cannot connect directly. Keep the device on an isolated network. Do not forward this port.

Send UTF-8 JSON objects separated by LF, at most 512 bytes per line. A malformed, empty or overlong frame may close the connection. The session expires after 60 seconds without a complete request. A client has 4 seconds from connecting to finish the TLS handshake, however it paces its data. One client is served at a time; another one waits until the current session ends. The hub closes sessions and unfinished handshakes within about half a second of a route change or a changed key, and listens again within about a second of the address coming back. Reconnect on a route change. Never automatically replay a command after losing a response.

| Request | Behavior |
| --- | --- |
| {"op":"status"} | Reports estop, rfReady and gateway booleans and ends any subscription. |
| {"op":"watch"} | Reports the current status and streams changed state snapshots. Send watch again within 60 seconds to keep the connection alive. Changes faster than the sampling interval can coalesce. |
| {"op":"estop"} | Triggers the software emergency stop. Remote clearing is unavailable. |
| {"op":"control"} | Include the same top-level model, id, type, intensity and durationMs fields as serial rftransmit. Stop ignores duration. The LAN limit is 100 intensity and 10000 ms. PET998DR is unavailable pending receiver verification. |

Commands return an accepted boolean or an error string. Acceptance means the hub queued the command. It does not confirm delivery. Serial and gateway commands remain active. There is no cross-transport deduplication.

Before enabling outside a lab, check wrong keys, key replacement, oversized frames, AP isolation, live link changes, memory pressure during OTA, and E-stop behavior on a disconnected RF fixture. Test with status and watch first.
