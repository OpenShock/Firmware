---
kind: fixed
---
Keep critical LED patterns running, and recover from LED driver errors

## Release Note
E-Stop and error LED patterns no longer freeze while LED settings are changed

Moving a brightness slider in the setup portal restarted the E-Stop pattern over and over, so it looked like a steady light.

- An unchanged pattern is no longer restarted by drafts and settings changes
- The LED test shows its current step again after an E-Stop interrupted it
- A color the LED hardware failed to take is sent again after 100 ms
