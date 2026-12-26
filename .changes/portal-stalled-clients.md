---
kind: fixed
---
Keep the setup portal working when a client stalls or disappears

## Release Note
Setup portal stays responsive when a phone drops off the network

A phone that left the setup network without disconnecting could hold up messages to everyone else, take up a connection for good, or keep the portal open.

- A WebSocket send that fails or times out (2 s) closes that client; its other queued messages are skipped, and other clients get theirs without loss or duplicates
- Close refused by a busy server is retried; clients over the limit get 503 during the handshake
- TCP keep-alive finds clients that vanished without closing
- The portal stays open while no working RF pin is set, and no longer opens and closes in a loop
- The setup network's name and password are saved together or not at all, and a failed save of the "setup finished" setting is retried
