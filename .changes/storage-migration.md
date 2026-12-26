---
kind: changed
upgrade:
  no_downgrade: true
---
Run the 1.x -> 2.x storage migration on hubs still on the 1.x partition table

## Release Note
Hubs updated from 1.x move to the new storage layout on their own

After updating from 1.x, the hub verifies a copy of its settings before converting the config partition and restarting. Once online, it downloads the portal image into the inactive app slot and verifies it before changing the partition table. After restarting, it copies the staged image to the new `www` partition. Keep the hub powered throughout the migration. A power failure while writing the partition table can require USB recovery.

- `components/migration` pipelines `Config::MigrateToCfgPartition` and `Www::MigrateToWwwPartition` in one task started from `app_main` after setup; on the 2.x table it starts nothing
- The OTA manager has one flash-write lock: an install holds it from its start to its restart, a migration step for its whole run, and whichever comes second backs off
- `migrate` over serial reports whether a migration is pending, `migrate now` retries at once, and `migrate www <url> <sha256>` runs the www step from an image of your own, for builds with no published release
- The migration firmware is numbered 2.x and published twice: to the 1.x CDN with a littlefs portal image, which is what 1.x firmware can install, and to the repository server with the `www` image it then migrates to
- `ci-build`'s `legacy-cdn` rollout only accepts a 2.x tag of the migration branch on prod, and advances the 1.x develop pointer only once both servers are verified to serve every board's files
- Each partition migration step allows up to three automatic write attempts per firmware version. Check status with `migrate` over serial and use `migrate now` to retry manually.

## Notices
- warning: **Downgrading to 1.x is no longer possible once the migration has run.** 1.x firmware does not start without the partitions the migration replaced, so a hub it is installed on may restart endlessly until it is flashed over USB. Stay on 2.x.
- important: Over the air, this firmware is offered to 1.x hubs on the **develop** update channel only. Switch a hub on stable or beta to develop to get it, or flash it over USB, which erases the settings.
