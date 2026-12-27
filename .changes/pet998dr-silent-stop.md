---
kind: safety
---
Stop PET998DR transmissions without trailing zero-level frames

## Release Note
PET998DR command termination

Some PET998DR receivers were reported to interpret a zero-level command as full output. For this model the hub now ends transmission on expiry, Stop and emergency stop, cancels zero-level shock and vibration commands locally and skips keep-alive transmissions.

Receiver behavior still requires physical verification before release.

## Notices
- warning: Before moving to the release after 2.0.0, check that the RF pin is separate from the E-stop and LED pins. Reassign ESP32-S2 GPIO19 and GPIO20 or ESP32-C3 GPIO11 if you use them. The bridge preserves existing assignments that the next release may refuse.
