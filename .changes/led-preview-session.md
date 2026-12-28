---
kind: added
---
Tie LED previews to the portal connection that started them

## Release Note
LED previews end when the portal disconnects

When the hub detects that the client running a preview has disconnected, it clears that preview so the LEDs can resume showing hub status.
