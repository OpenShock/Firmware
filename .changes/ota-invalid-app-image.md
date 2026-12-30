---
kind: fixed
---
Refuse an app image that can't boot before replacing the portal assets

## Release Note
Refuse broken firmware before touching the setup portal

A release whose firmware image can't start is now refused before the setup portal is replaced, and is not downloaded again and again.

- The downloaded app is verified the way the bootloader does it, right after the download instead of when its slot is selected
