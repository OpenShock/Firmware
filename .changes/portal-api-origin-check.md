---
kind: security
---
Reject setup portal changes requested by other websites

## Release Note
Other websites can no longer change settings through the setup portal

A web page open on a phone or computer joined to the hub's setup network could send requests that change the hub's settings, even though it could not read the answers. The portal now only accepts changes from its own page.

- Every POST, PUT and DELETE route checks the Origin header like the `/ws` handshake does; another origin gets 403 `ForbiddenOrigin`. No Origin (non-browser clients) and a loopback origin (the frontend dev server) are still allowed
- `/api/ap` refuses a `password` that comes without `protection=custom`, instead of ignoring it
