---
kind: fixed
---
Fix hidden WiFi networks, manual disconnects and importing saved networks

## Release Note
Hidden WiFi networks reconnect, and disconnecting stays disconnected

The hub now rejoins a saved hidden network by itself after a restart or a dropped connection. Disconnecting from the portal keeps the hub offline until you connect to a network, save one, or restart the hub. Before, it rejoined a second later.

- Try saved networks by name, spaced out, while an access point that hides its name is in range
- Back off a network rejected for weaker security than when it was saved, so that other saved networks get a turn
- Have the WiFi driver enforce the saved security level as well
- Setting the saved networks over serial (`networks`) ends a manual disconnect too
- Forget networks only after completed scans missed them
- Refuse importing a config with invalid WiFi credentials instead of silently dropping them; invalid entries of a 1.x config are skipped during migration
- Keep stored WiFi credentials when reading them failed
