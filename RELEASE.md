## Updating a hub

A hub running 1.x cannot install 2.0 directly. It first has to install the 2.x migration firmware, which moves its
settings and setup portal to the new storage layout and then updates as usual.

- Over the air, the migration firmware is offered on the develop update channel only. A hub on the stable or beta
  channel has to be switched to develop for it, or flashed over USB.
- Do not install 1.x again on a hub that has migrated. It will not start, and may need to be flashed over USB.

## Flashing the firmware

> [!WARNING]
> Flashing this image erases the hub's configuration. You have to set up WiFi, the account link and every other
> setting again. To keep them, update over the air instead.

Download `OpenShock_[board]_[version].bin` and flash it to your microcontroller:

```bash
esptool write_flash 0x0 OpenShock_[board]_[version].bin
```
