---
kind: changed
upgrade:
  no_downgrade: true
---
Run the 1.x -> 2.x storage migration on hubs still on the 1.x partition table

## Release Note
Hubs updated from 1.x move to the new storage layout on their own

On the first boot after updating, a hub still on the 1.x partition table turns its `config` partition into the NVS config store and restarts; once online it downloads this release's portal assets over `static0`, turns it into the `www` partition and restarts again. Nothing moves on flash and the settings carry over. Do not unplug the hub while it says so on the serial console.

- `components/migration` pipelines `Config::MigrateToCfgPartition` and `Www::MigrateToWwwPartition` in one task started from `app_main` after setup; on the 2.x table it starts nothing
- The OTA manager has one flash-write lock: an install holds it from its start to its restart, a migration step for its whole run, and whichever comes second backs off
- `migrate` over serial reports whether a migration is pending, `migrate now` retries at once, and `migrate www <url> <sha256>` runs the www step from an image of your own, for builds with no published release
- The migration firmware is numbered 2.x and published twice: to the 1.x CDN with a littlefs portal image, which is what 1.x firmware can install, and to the repository server with the `www` image it then migrates to
- `ci-build`'s `legacy-cdn` rollout only accepts a 2.x tag of the migration branch on prod, and advances the 1.x develop pointer only once both servers are verified to serve every board's files
- A partition table write that fails leaves the hub on the old table; each step is tried at most three times per firmware version, further and further apart, until `migrate now`

## Notices
- warning: **Downgrading to 1.x is no longer possible once the migration has run.** 1.x firmware does not start without the partitions the migration replaced, so a hub it is installed on may restart endlessly until it is flashed over USB. Stay on 2.x.
- important: Over the air, this firmware is offered to 1.x hubs on the **develop** update channel only. Switch a hub on stable or beta to develop to get it, or flash it over USB, which erases the settings.
