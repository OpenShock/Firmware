---
kind: safety
---
Keep an active E-Stop active across restarts, and keep an E-Stop saved on a pin that is no longer offered

## Release Note
The emergency stop survives restarts

An emergency stop from a push button used to be forgotten when the hub restarted, including the restarts that updates and the storage migration make on their own. The hub now stores it and stays stopped after a restart or power cut until you clear it with the button.

- The storage migration does not start a step while the E-Stop is active, and automatic restarts wait until an active E-Stop is stored or cleared
- A stored E-Stop that cannot be read counts as active
- A stop triggered over the network on a hub without an E-Stop input is still only kept until the next restart, but updates and the migration no longer restart the hub while it is active
- An E-Stop saved on ESP32 GPIO10 or GPIO12, which 1.x offered, stays enabled instead of being turned off silently

## Notices
- warning: **The hub stays stopped after a restart if the emergency stop was active.** Shockers do not respond until it is cleared. Hold the emergency stop button for 5 seconds and release it.
