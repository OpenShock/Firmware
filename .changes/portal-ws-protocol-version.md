---
kind: changed
---
Require the portal's current WebSocket protocol version

## Release Note
The setup portal refuses pages from another firmware version

A setup page left open during an update could keep talking to the updated hub in the old message format. The hub now turns such a page away.

- The portal's WebSocket subprotocol is now `flatbuffers.v2`; a `/ws` handshake that does not offer it gets 400

## Notices
- note: **Setup pages opened before the update stop working.** Reload the page after updating.
