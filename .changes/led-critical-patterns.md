---
kind: added
---
Control status LED mode and brightness from the serial console

## Release Note
Status LED controls and diagnostic tests

Use `led mode` to show all states, critical states only, or none. Use `led brightness` to set separate levels for normal and critical patterns on each available LED.

- E-Stop and error patterns take priority over previews and diagnostic tests, subject to the saved LED mode.
- The LED test resumes its current step when an E-Stop clears. Boards without status LEDs report that immediately.
