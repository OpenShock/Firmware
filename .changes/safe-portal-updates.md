---
kind: fixed
---
Make updates and the portal migration recover from a failure at any step

## Release Note
A failed or interrupted update no longer costs the hub its setup portal

An update writes the firmware before the setup portal and switches to it last, so a download that fails leaves the hub as it was. A hub whose portal was half written, or belongs to an update that was rolled back, downloads the right one again by itself.

- The www image format is byte for byte that of firmware 2.0; its header is checked before anything is erased and the image is read back after writing
- The www migration keeps the 1.x portal until the new partition table is in place, and finishes without the network after a power cut
- A partition table write that does not take is tried at most three times per firmware version
- The first boot of an update is checked, and rolled back when it fails, on bootloaders without rollback support too, also when it cannot use the config
- A version that was rolled back is not installed again by the automatic checks
- An update check at startup that gets no answer is retried
- A 2.x release is only installed once the hub's storage migration has finished
