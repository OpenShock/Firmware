---
kind: fixed
---
Prevent GPIO conflicts between RF, E-Stop and status LEDs

## Release Note
Prevent GPIO conflicts between RF, E-Stop and status LEDs

The captive portal lists available RF pins. On the serial console, use `validgpios rf` or `validgpios estop` to list usable pins for each function. Plain `validgpios` still lists the board's GPIO capabilities.

- The hub reserves both the pins in use and those saved for the next boot. A disabled E-Stop keeps its pin.
- JSON imports check both assignments before writing settings. You can swap RF and E-Stop pins in one import. Backups that use an input-only E-Stop pin still require an external pull-up.
- A failed RF pin save restores the previous transmitter when possible. If a sender is still using the transmitter when a pin change times out, the hub keeps the old assignment.

## Notices
- warning: **An enabled E-Stop assigned to a status LED blocks RF.** Set a free E-Stop pin to restore sampling. Restart the hub after correcting the conflict to restore the LED.
