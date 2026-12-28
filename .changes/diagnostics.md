---
kind: added
---
Add optional crash dump and log storage

## Release Note
Opt-in diagnostics

Supported builds can store diagnostic data on a dedicated SD card. Crash dump and log uploads are independently configurable and off by default.

- Lowering the log upload level or resetting to factory defaults discards what was captured before
- A crash dump is a copy of working memory and can contain WiFi passwords and the hub token
