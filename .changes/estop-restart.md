---
kind: safety
---
Keep an active E-Stop active across restarts, and keep an E-Stop saved on a pin that is no longer offered

## Release Note
The hub restores a saved emergency stop after restart

The hub stores an active button stop in flash and restores it at startup. The first restart from 1.x can still clear a stop because 1.x never saved it. A power cut before a write completes can also lose a new stop.

- The storage migration does not start a step while the E-Stop is active, and automatic restarts wait until an active E-Stop is stored or cleared
- A stored E-Stop that cannot be read counts as active
- A stop triggered over the network on a hub without an E-Stop input is still only kept until the next restart, but updates and the migration no longer restart the hub while it is active
- An E-Stop saved on ESP32 GPIO10 or GPIO12, which 1.x offered, stays enabled instead of being turned off silently

## Notices
- warning: **The hub stays stopped after a restart if the emergency stop was saved.** Shockers do not respond until it is cleared. Hold the emergency stop button for 5 seconds and release it.
