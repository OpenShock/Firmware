---
kind: security
---
Reject OTA update requests with an invalid version

## Release Note
Firmware updates reject malformed version numbers

An update request whose version is not a valid version number is now refused, so it can no longer change which file the hub downloads.

- The gateway OTA handler and OtaUpdateManager::TryStartFirmwareUpdate both call SemVer::isValid() before the version reaches the firmware repository URL
