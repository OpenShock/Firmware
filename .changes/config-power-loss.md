---
kind: security
---
Keep settings, and tokens off the wrong backend, through power cuts and failed flash writes

## Release Note
Saved WiFi networks and other settings survive power cuts and failed saves

A saved WiFi network is no longer lost when the power goes while it is being changed. If the backend domain is missing from the hub's storage, the hub no longer sends its account link to the default server.

- An auth token without a stored domain is ignored on load and erased by the next backend save, whatever domain that stores; the domain is now always stored with a token, the default one included
- A changed WiFi credential is written under `spare` first, as the migration firmware does; a network that only the spare still has is loaded and put back by the next save, and a removed one never comes back from it
- After a failed write the store is opened again before anything else is loaded, saved or judged missing: until then NVS reports keys that are still on flash as gone
- A factory reset empties every section before it erases the partition, so one cut short leaves no old token or network to turn up under a later setting

## Notices
- warning: **Hubs linked on an earlier 2.0 development build or release candidate may have to be linked again.** Those did not store the default backend domain with the link, so it can't be told which server the link is for.
