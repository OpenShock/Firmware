---
kind: fixed
---
Refuse to close the setup portal while the RF transmitter is unavailable

## Release Note
The setup portal no longer claims to close when it can't

Without a working RF transmitter the portal stays open, but finishing setup still said it would close shortly. It now says what is wrong and leads to the hardware settings.

- `POST /api/portal/close` answers 503 `RfUnavailable` instead of 200, and the request is not remembered
