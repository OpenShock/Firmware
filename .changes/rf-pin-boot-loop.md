---
kind: fixed
---
Keep a hub without a usable RF pin from restarting forever

## Release Note
Keep a hub without a usable RF pin from restarting forever

A hub whose RF TX pin was invalid restarted every few seconds when it couldn't save a replacement, for example with damaged config storage. It now starts with RF off, so the pin can be set from the captive portal or the serial console.

- A replacement pin that can't be saved is not used
- A failed RF pin save restores the previous transmitter when possible. A busy transmitter keeps its pin until the sender finishes.
- The RF driver can rebuild its channel after a timeout.
