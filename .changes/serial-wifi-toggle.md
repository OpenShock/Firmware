---
kind: added
---
Add a serial command that turns the WiFi radio off until the next restart

## Release Note
Serial-only operation

The new `wifi` serial command turns the hub's WiFi radio off or on. `wifi false` disconnects from the network and the server, closes the setup hotspot and keeps all of it off until the hub restarts, so the hub only acts on commands sent over serial. This is for hubs driven over USB by a program on the PC: commands no longer run twice because the hub is also online, and a hub without a saved network no longer broadcasts its hotspot.

- `wifi` prints both the requested state and whether the driver is running, `wifi true` turns the radio back on
- The setting is not saved: WiFi is on again after a restart
- Saved networks, the auth token and the account link are left alone
- While WiFi is off there are no over-the-air updates and no captive portal
