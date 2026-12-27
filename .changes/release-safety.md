---
kind: chore
---
Check releases against the exact commit and what hubs can fetch before publishing

## Release Note
Release and build tooling refuses more of what could go wrong before it reaches a hub.

- A publish waits for the host, script and frontend checks of the commit it publishes
- The repository server gets the release notes of the version being published, and a version below 2.0.0 is refused
- A gateway error or a cancelled run while publishing no longer discards a release that may be live
- A rollout to 1.x hubs refuses a final version, which would use it up on the develop channel
- Each board's partition table is checked and attached to the GitHub release, to repair a hub that lost its table without erasing its settings
- A release run that failed after pushing its tag can be resumed with `resume-run`
- The 1.x CDN upload pins the SFTP host key and no longer advances the pointer when the current one cannot be read
- The trust store drops curl roots that have expired, and the certificate audit covers the repository server, reports those roots apart from the pins, and retires no pin until the gateways and artifact hosts are listed
- CI recompiles the Python locks and installs them on Windows and Python 3.10
- `idfenv.sh` works in zsh, and both `idfenv` helpers report a failed activation
