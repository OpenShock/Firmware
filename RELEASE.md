## Updating a hub

A hub running 1.x needs the 2.0.0 migration release before any later firmware. This release moves
the settings and setup portal to the new storage layout. Wait for migration to finish before updating again.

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

## Repairing a hub that lost its partition table

Only for a hub that does not start and whose serial log says that no partition table was found, for example after losing
power while it was converting its storage. Do not use it on a hub that still starts or that runs 1.x.

Download `partition-table_[board]_[version].bin`, for your board and the version on the hub, and write only that. The
settings stay:

```bash
esptool write_flash 0x8000 partition-table_[board]_[version].bin
```
