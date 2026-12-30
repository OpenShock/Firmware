---
kind: security
---
Never keep an auth token for a different backend domain, and refuse config imports with invalid values

## Release Note
Changing the backend domain unlinks the hub

A hub no longer keeps its old account link when it is pointed at another backend, so the old link is never sent to the new server. Importing a config with an invalid network or account setting now fails instead of dropping it silently.

- `domain` over serial clears the auth token when the domain changes; setting the current domain again keeps it
- A domain and token change that is cut short leaves no token on flash, never one stored with the wrong domain
- A `jsonconfig` import with a `domain` or `authToken` that is not a string, a nonempty token without an explicit nonempty domain, or any invalid WiFi credential, is refused whole
- `jsonconfig` over serial reports an error when the config cannot be exported, instead of an empty response

## Notices
- warning: **Changing the backend domain now unlinks the hub.** Link it to your account again after setting a new domain.
