---
kind: security
---
Reject portal WebSocket connections from other websites

## Release Note
Other websites can no longer control the hub through the setup portal

A web page open on a phone or computer joined to the hub's setup network could connect to the portal and send shocker commands. The portal now only accepts connections from its own page.

- The /ws handshake checks the Origin header: allowed are no Origin (non-browser clients), the portal's own origin and a loopback origin (the frontend dev server)
- Other origins get 403 Forbidden
