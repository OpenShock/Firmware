---
kind: security
---
Keep the backend domain and auth token paired while requests are in flight

## Release Note
Changing the backend while the hub is talking to it can no longer mix up account links

If the backend domain or account link changed while the hub was waiting for an answer from the old backend, the old answer could be applied to the new settings, or the old token sent to the new server. Such answers are now discarded.

- Every backend request takes its domain and token from one copy of the config
- An account link, or an `authtoken` checked over serial, is only stored while the domain and token it was requested with are still configured
- A 401 or failure for replaced credentials no longer delays the check of the new ones
- Setting another domain over serial clears the auth token, so it is never sent to the new domain
- The gateway connection is dropped as soon as the domain or token it was made with is replaced

## Notices
- warning: **Changing the backend domain now unlinks the hub.** Link it to your account again after setting a new domain.
