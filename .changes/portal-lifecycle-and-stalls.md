---
kind: fixed
---
Fix the setup portal's lifecycle, stalled clients and handling of malformed requests

## Release Note
The setup portal is more reliable with sleeping phones, failed saves and malformed requests

A phone that went to sleep or left could hold up everyone else using the portal, and a full or broken connection could leave the page waiting forever. Such clients are now dropped, and the page can reconnect.

- Limit the sends done per turn of the HTTP server, end the turn at the first stalled client, and drop a client whose frame was only partly sent
- Refuse a WebSocket while the client table is full, and close it when the greeting could not be sent
- Reject malformed or out-of-range request parameters with 400 instead of using a default
- Answer a manual update check with 409 when updates are disabled or need approval that can't be given
- Retry saving the "always enabled" setting when the write fails
- Tie each forced close before an update to its own acknowledgement, so one that timed out can't confirm a later one
- Compute the web UI's ETag from the mounted image, so browsers don't keep the previous version after an update
- Send long network lists in several messages, and include whether the board has standardized pins
