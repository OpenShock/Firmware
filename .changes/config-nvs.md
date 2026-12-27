---
kind: changed
---
Keep the configuration in NVS instead of a littlefs file

## Release Note
Settings are now stored in NVS

The hub keeps its settings in the chip's NVS key-value store instead of a single config file, and saves each setting on its own when it changes. Your WiFi networks, account link and other settings from 1.x are imported automatically on the first boot after updating.

- Each module owns its section of the config (`config/Section.h`); every section type meets the `SectionValue` concept, with its defaults defined in one place and its validation run on every value the section takes in
- On the 2.x partition table the store is the `cfg` partition (the 1.x littlefs `config` partition retyped in place); on the 1.x table it lives in the shared `nvs` partition until the layout is migrated, and then moves into `cfg`
- An empty store is filled from the 1.x config file, which is never modified, otherwise from the defaults
- A 1.x file that does not mount, read or parse is never replaced by the defaults: the hub runs on defaults in RAM, refuses saves and tries again on the next boot, or rolls back when that is the first boot of an update
- Settings changed on 1.x after a rollback are imported by the next update, and replace those in NVS
- Settings an early 2.x build already moved to NVS are kept, not replaced by the 1.x file they came from
- A WiFi network from 1.x whose name or password is not UTF-8 is dropped on its own instead of failing the import
- `Config::IsMigrationComplete` says whether the config is verified in `cfg`, for the OTA update to 2.0 to wait on
- The shared NVS partition is erased whole after the move, so no password or token stays readable in deleted entries
- `rawconfig` refuses to print a config too large to be set again, and `jsonconfig` a value of the wrong type or with a NUL in it, before anything is saved
- `factoryreset` reports a reset that failed instead of restarting
- WiFi credentials are stored one per key; the WiFi driver's own NVS store is compiled out
- A section that can't be read runs on its defaults without erasing what is stored, and the save after a failed one rewrites every key; a malformed credential is skipped, while a flash read failure blocks writes until the section loads
- The store is marked filled only once every section reads back from flash as written; a first fill cut short is redone on the next boot
- A store written by newer firmware is loaded instead of reset, and a `cfg` partition in a newer NVS format is never erased
- An NVS partition with a page that a failed write made unreadable is opened again, or not used at all, instead of reading as the defaults and being moved into `cfg` that way
- A factory reset cut short while erasing the 1.x config partition is finished on the next boot
- A power cut while a saved WiFi network is changed no longer loses the network
- An auth token whose backend domain is missing from flash is ignored, never sent to the default domain
- A section whose NVS namespace fails to open is a failed load, not a load of the defaults: the defaults are only taken when the namespace was never written. The store likewise never fills or cleans up when its own marker cannot be read
- A boolean field of the wrong type in a `jsonconfig set` document rejects the document instead of storing the default, in every section
- The config accessors return the value itself (a section always has one); the WiFi section hands a network saved without an id the lowest free one on every path, so `networks` over serial no longer allocates ids itself
- An OTA check interval of zero and a hostname esp_netif would refuse become their defaults on every path (NVS, JSON and the setters), not only through the captive portal
- `Config::MigrateToCfgPartition` retypes the `config` partition as `cfg`, only when the shared NVS is known to hold everything in it

## Notices
- warning: **An older 2.0 build without an import record keeps its non-default settings.** In that case, edits made after downgrading to 1.x are lost. With an import record, changes to the 1.x file are imported on upgrade.
- warning: **1.x firmware does not see settings changed after this update.** Downgrading to 1.x brings back the settings the hub had before updating, as long as the partition layout has not been migrated yet. Once the layout changes, 1.x cannot boot.
- warning: Until the partition layout is migrated the settings live in the chip's shared NVS partition. If that partition cannot be read, the hub starts with default settings, does not save changes and leaves the stored ones alone. Restart it to try again, or use `factoryreset` over serial to start over.
