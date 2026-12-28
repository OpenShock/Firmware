---
kind: added
---
Add a serial command that turns the WiFi radio off until the next restart

## Release Note
Control WiFi over serial

`wifi false` requests WiFi shutdown. The hub closes its setup hotspot and disconnects its WiFi station. An active firmware installation finishes before the radio stops. Use `wifi true` to turn WiFi back on. Restarting also turns WiFi back on. Saved networks and account settings stay intact.

The reply acknowledges the request. Poll `wifi` until it reports `WiFi|false|Running|false|Pending|false` to confirm shutdown. `Running` shows the last confirmed driver state. `Pending` stays true while a change is in progress or waiting for a retry.

Commands can still arrive over WiFi until shutdown completes. Turning off WiFi leaves other transports available and does not cancel queued or active commands.
