---
kind: fixed
---
Recover from failed updates: retry checks, skip versions that rolled back, restore the portal

## Release Note
Firmware updates recover from more failures
A check that fails, for example right after startup, is tried again instead of being skipped until the next restart. A version that failed to start is no longer installed over and over; checking for updates in the portal still installs it. If an update stops halfway, the hub downloads the setup portal of its current version again.

- An update no longer needs a gateway connection; the gateway is told about progress when it is reachable
- New firmware rolls back when the hub has no usable `cfg` store or no `www` partition
- Under a bootloader without rollback support, new firmware that fails its setup now rolls back too
- A restart before the update was reported no longer turns it into a normal boot or a rollback
- The whole `www` header is checked before the portal is erased
- Slow downloads continue for as long as data arrives, instead of ending after 3 minutes
- A dead kept-alive connection no longer uses up the time of the request that finds it
- The portal confirms that an update check was started
