---
kind: security
---
Serve the setup portal only on the hub's own access point and refuse requests from other websites

## Release Note
The setup portal can no longer be reached from your home network or by other websites

The portal's web server and DNS responder now listen only on the hub's own access point. Before, while the portal was open, any device on the WiFi network the hub had joined could reach it and change its settings, and a web page open in a browser connected to the hub could do the same in the background.

- Bind the HTTP server and the DNS responder to the access point's network interface, and don't open the portal if that interface can't be determined
- Answer requests with a foreign `Host` with a redirect to the portal, and refuse state-changing requests and WebSocket handshakes with a foreign `Origin` with 403

## Notices
- warning: **The setup portal no longer answers on the hub's address in your home network.** Connect to the hub's own `OpenShock-` WiFi network to use it.
