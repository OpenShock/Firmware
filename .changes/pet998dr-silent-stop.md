---
kind: safety
---
Stop PET998DR transmissions without trailing zero-level frames

## Release Note
PET998DR command termination

Some PET998DR receivers were reported to interpret a zero-level command as full output. For this model the hub now ends transmission on expiry, Stop and emergency stop, cancels zero-level shock and vibration commands locally and skips keep-alive transmissions.

Receiver behavior still requires physical verification before release.
