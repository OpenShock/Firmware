---
kind: fixed
---
Keep ambiguous legacy settings off during migration

## Release Note
Review keep-alive and updates after migration

When both RF and OTA settings exist but omit all three flags, 1.5.x with all of them off and 1.6.0-rc.1 with all of them on have identical encodings. Migration leaves keep-alive, automatic updates and backend management off in this case. Check these settings after upgrading and re-enable the ones you want.
