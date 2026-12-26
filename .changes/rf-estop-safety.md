---
kind: safety
---
Cancel RF output on every E-Stop, however short, and keep E-Stop and RF settings consistent

## Release Note
More reliable E-Stop and RF shutdown

A command that was running or waiting when the E-Stop tripped no longer resumes if the E-Stop clears again right away, which a latching switch can do within a single radio frame. Changing an E-Stop setting now either fully applies or changes nothing.

- Commands are stamped with an E-Stop activation count; the RF task drops commands and ends sequences from before the latest activation
- Latching E-Stop: after a software trigger, only a fully debounced engage followed by a release clears it. Engaging it again right after a release takes effect at once instead of after 250 ms
- E-Stop sampling no longer waits for a full event queue or bunches up samples after a stall; unpublished state changes are retried
- E-Stop and keep-alive settings are saved before they are applied, and rolled back when applying them fails
- The E-Stop refuses the RF TX pin, LED pins and pins without an internal pull-up (ESP32 GPIO34-39, unless it is the board's own E-Stop pin); RF and E-Stop pin changes share one lock
- Choosing an E-Stop pin while the E-Stop is disabled no longer enables it on the next boot
- The RF task exits as soon as it is asked to stop, and rebuilds its RMT channel when it can't be re-enabled
- A full keep-alive queue no longer delays commands

## Notices
- warning: **RF stays off when its saved TX pin is also the E-Stop pin or an LED pin.** Before, the hub silently switched RF to the board's default pin. Set a free RF TX pin, or move the E-Stop and restart the hub.
