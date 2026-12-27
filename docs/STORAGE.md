# Storage and partition layouts

How the firmware lays out flash, where it keeps its config and the captive portal's assets, and how a 1.x hub's
littlefs `config` and `static0` partitions become the NVS config store and the `www` image partition in place. The
reasoning behind each choice is in the design document (OpenShock Firmware 2.0: Storage and Partition Migration
Design); this page describes what the code does.

## Partition tables

One table, `partitions/ota_4mb.csv`, for every board whatever its flash size. Board files never name it.

| Partition | Offset | Size | 1.x (`partitions/legacy/ota_4mb_v1.csv`) |
| --- | --- | --- | --- |
| `nvs` | 0x9000 | 20 KiB | the same |
| `otadata` | 0xE000 | 8 KiB | the same |
| `app0`, `app1` | 0x10000, 0x1B0000 | 1,664 KiB each | the same |
| `cfg` (data/nvs) | 0x350000 | 12 KiB | littlefs `config` (data/spiffs) |
| `www` (type 0x40) | 0x353000 | 628 KiB | littlefs `static0` (data/spiffs) |
| `coredump` | 0x3F0000 | 64 KiB | the same |

It is the 1.x geometry entry for entry: a fielded hub rewrites its table in place and nothing moves. Only `config` and
`static0` change, in type and label, each by its own migration; either can run first. The flash past 4 MB on bigger
boards stays unused.

## Config

The config lives in the `cfg` NVS partition as typed keys, one namespace per section. At 12 KiB (three NVS pages, one
always kept free for compaction) it holds the whole config with some 32 long WiFi credentials, more than the 4 KiB
1.x config file did; it fills up at about 36. The config component
(`components/config`) is only the framework; each module owns its section, its keys and its accessors:

| Section | Owner | NVS namespaces |
| --- | --- | --- |
| `rf` | device_control (`radio/RFConfig.h`) | `rf` |
| `wifi` | core (`wifi/WiFiConfig.h`) | `wifi.cfg`, `wifi` (one blob per credential, key = its id) |
| `captivePortal` | captive_portal (`captiveportal/CaptivePortalConfig.h`) | `portal` |
| `backend` | core (`BackendConfig.h`) | `backend` |
| `serialInput` | serial_console (`serial_console/SerialInputConfig.h`) | `serial` |
| `otaUpdate` | core (`OtaUpdateConfig.h`) | `ota` |
| `estop` | device_control (`estop/EStopConfig.h`) | `estop` |

The store's own namespace is `root`, with `schema` (u8, 1) marking a filled store and `legacy` (blob) recording what it
was filled from: nothing, the 1.x file with a given size and hash, or a factory reset that gave that file up. Namespace and key names are at
most 15 characters and are permanent once hubs hold them: renaming one is a migration, not an edit. A missing key
reads as its default and an unknown key is ignored, so adding or removing a field never changes the schema.

The `estop` namespace also holds the E-Stop latch, `latched` (u8, 1 while the E-Stop is active). It is state, not a
setting: `jsonconfig` and `rawconfig` do not show it and importing settings leaves it alone; only clearing the E-Stop or
a factory reset removes it. `EStopManager::Init` restores it before anything can transmit, and a latch that cannot be
read counts as active. 2.0 reads the same key.

To add a section, define a value type whose default constructor is the defaults, with `Normalize` (its validation,
run on every value the section takes in), `LoadNvs`, `SaveNvs`, `FromJSON` (opened with `Parse::ObjectOrDefault`,
booleans through `Parse::JsonBool`), `ToJSON` and `ToFlatbuffers`, and one
`Config::Section<T>` for it in the module (the `SectionValue` concept in `config/Section.h` is the contract). It
joins `jsonconfig`, `rawconfig`, the local protocol's Ready message and factory reset through the section registry.
A load opens its namespace with `Nvs::Handle::OpenForLoad`: a namespace never written reads every key as its
default, an open that failed fails the load, and a failed load runs the section on its defaults without trusting
flash. A save goes through `Nvs::Saver`, which writes only the members that differ from the previous value.

Where the store is:

- `cfg` once the table has it. On the first boot after the table rewrite `cfg` still holds the 1.x littlefs; it is
  erased before NVS opens it, but only once the shared `nvs` is known to hold the config. When it does not, the file is
  imported from `cfg` first.
- On the 1.x table, which has no `cfg`, the same namespaces in the shared `nvs` partition. The first boot that finds
  `cfg` copies them over key by key, compares the copy, and deletes the shared one.
- An empty store is filled once: from the 1.x littlefs config file (`/config` on the 1.x `config` partition, read
  only, so a rollback to 1.x still finds it until the config partition migration below has run) when there is one,
  else from every section's defaults. A WiFi network in that file which cannot be stored (its SSID or password is not
  UTF-8, or too long) is dropped with a log line and the rest imported. The store is marked filled only once every
  section reads back from flash as written; a fill that failed part-way is redone on the next boot.
- While the 1.x `config` partition is there, every boot compares its file with the one in the `legacy` record. A
  different one means the hub was rolled back to 1.x and its settings changed there: it is imported again, over the
  store. A filled store with no record (from an early 2.x build) wins over the file, which is then recorded as seen:
  it is what the hub has been running on. Only when it holds nothing but the defaults is the file imported. Settings
  changed on 1.x between such a build and this one are therefore not picked up.
- Nothing is erased, reformatted or marked on a guess. When a partition does not read, the 1.x file does not mount,
  read or parse, or an import fails, the hub runs on defaults in RAM, refuses every save, and tries again on the next
  boot. If that is the first boot of an update, it rolls back to the previous firmware. A factory reset gives up what
  could not be read and starts over. On the 1.x table it also erases the 1.x partition, and until the `legacy` record
  says that is done, every boot starts the erase again.
- NVS gives up on a page when a write to it fails (opening a partition can write too) and reports every key on it as
  missing until the partition is opened again. `Nvs::InitPartition` therefore only accepts a partition that is readable
  whole, and the config partition migration checks that once more right before the table write.
- ESP-IDF 6.1's NVS can lose both values of a blob when the power goes while it is replaced. A WiFi network being
  changed is therefore written under `spare` in its namespace first, which a load falls back on and the next save
  settles. Losing the `legacy` record that way only means the 1.x file is compared as for a store without one.
- The auth token is only used with the domain stored beside it. When that key is lost, the token is ignored and the hub
  has to be linked again.

The shared `nvs` belongs to ESP-IDF (PHY calibration cache). It is only reformatted once `cfg` has loaded; until then
it may hold the only copy of the config, and one that does not open is left alone. After the copy into `cfg` has been
made and verified the whole partition is erased (a deleted NVS entry keeps its value on flash), and a wipe cut short is
redone on the next boot (`purge` in `cfg`'s `migration` namespace). A copy that fails to write or to read back is undone
and the config stays in the shared `nvs`, to be copied again on the next boot.

`Config::IsMigrationComplete()` says whether the config is where firmware 2.0 looks for it: `cfg` is the store, its
marker reads back, and every section is known to be on flash as the hub runs it. An update to 2.0 must wait for it.

The WiFi driver's own NVS store is compiled out (`CONFIG_ESP_WIFI_NVS_ENABLED=n`).
`sysinfo` on the serial console prints where the config is.

## The config partition migration

`Config::MigrateToCfgPartition()` (`config/Migration.h`) moves a 1.x hub onto `cfg`. The storage migration task (below)
runs it first, right after setup.

1. It refuses unless the live table has the 1.x littlefs `config` partition and no `cfg`, and the shared `nvs` is known
   to hold everything in that partition: its marker and `legacy` record read back, this boot found the 1.x file to be
   the recorded one (or none), and every section loaded and saved.
2. It retypes `config` as `cfg` (data/nvs) in a copy of the live table and re-seals the MD5
   (`components/partition_layout`). Every offset and size stays, so the bootloader that boots the 1.x table boots it.
3. Config writes are held, the WiFi driver's stale `nvs.net80211` store is dropped, NVS is closed, and the table sector
   is erased and written through the OTA path and read back. A write that will not stick puts the old table back; the
   hub never restarts without a table that parses. It then opens NVS again and keeps running. How often this is tried
   is the storage migration task's to decide (below).
4. The hub restarts; `Store` erases the littlefs left in `cfg` (the 1.x config file with it) and moves the config in.

From here 1.x firmware must not be installed again: it panics at boot when the `config` partition is missing. It does
not start from defaults. A hub whose bootloader supports rollback returns to this firmware; any other one restarts
until it is flashed over USB (see Recovery).

## Portal assets

The captive portal's assets are one flat read-only image in the `www` partition (type 0x40, so no ESP-IDF component
tries to mount it), mapped once and served by pointer. `scripts/utils/wwwimage.py` writes it and
`components/www/include/www/WwwImage.h` documents the format: a directory tree with sorted children, 4-byte aligned
gzipped bodies and a SHA-256 over the whole image (header included, its own field zeroed), checked before anything is
served.
The same image serves every board. The OTA update skips flashing it when the hash on flash already matches the
release's.

This firmware is the bridge between the two layouts, and is itself 2.x-numbered. A 1.x hub installs it from the legacy
CDN with its own OTA code, which writes `staticfs` over its littlefs `static0` and aborts unless that then mounts, so
the legacy CDN always carries the littlefs `staticfs.bin`, packed from the same assets by `gen_staticfs.py
--legacy-output`. The repository server publishes `www.bin` as the `staticfs` artifact of every 2.x-numbered release
(`scripts/repo_server_publish.py` picks the file by the major version); that is where the bridge finds the image for
its own www migration. The image format is byte for byte that of firmware 2.0.

While the table has no `www`, this firmware serves the portal from the littlefs `static0`, before and after the config
migration above, which leaves `static0` as it is. An OTA update writes `static0` only on the untouched 1.x table, where
just a 1.x release can be installed: it is verified by mounting, as the 1.x firmware does. Once `config` is retyped
nothing is installed until `www` is there too (Updates and the layout, below).

## The www partition migration

`Www::MigrateToWwwPartition()` (`www/Migration.h`) moves a 1.x hub onto `www`. The storage migration task (below)
runs it once `cfg` exists and no OTA install is running.

1. It refuses unless the live table has the 1.x littlefs `static0` partition and no `www`.
2. It retypes `static0` as `www` (type 0x40) in a copy of the live table and re-seals the MD5
   (`components/partition_layout`). Every offset and size stays, so the bootloader that boots the 1.x table boots it.
3. Online and with the portal closed, it downloads the release's www image into the inactive OTA app slot and checks
   its header before the first erase, then its SHA-256 as downloaded and as read back from flash, and that it parses.
   `static0` keeps the 1.x assets.
4. Config writes are held, NVS is closed, and the table sector is erased and written through the OTA path and read
   back. A write that will not stick puts the old table back and restarts on it; the hub never restarts without a
   table that parses.
5. The hub restarts, copies the staged image over the littlefs left in `www`, verifies the copy, and the portal serves
   from it.

From step 3 on nothing needs the network: a restart or power cut resumes with the staged image, whether it hit before
the table write or halfway through the copy. The one exception is the table sector itself (Recovery, below).

## From 1.x to 2.0

There is one route, and the migration firmware (the bridge) on it is numbered 2.x:

| Hub runs | Reads updates from | Installs | Portal image |
| --- | --- | --- | --- |
| 1.x | the 1.x CDN, `firmware.openshock.org` | the bridge, 2.x | littlefs `staticfs.bin`, into `static0` |
| the bridge, on the 1.x table | the repository server | nothing: it migrates `config`, then `static0` | its own release's `www.bin`, into `www` |
| the bridge, migrated | the repository server | 2.0 and later | `www.bin`, into `www` |

- The bridge cannot be numbered 1.9.x. Such a build looks up no www image for itself, so it would stay on littlefs and
  refuse every 2.x `www.bin`. `scripts/repo_server_publish.py` refuses to publish a version below 2.0.0.
- The bridge has to be on both servers. The CDN gets it to the hub, and the hub then asks `repo.openshock.dev`, the
  domain compiled into it, for the www image of the version it runs.
- 2.0 itself must never be offered to a 1.x hub. Its portal image does not mount as littlefs, so the 1.x update aborts
  after erasing `static0`. Only the bridge goes on the 1.x CDN.
- Only the CDN's develop pointer is advanced. A 1.x hub on the stable or beta channel is not offered the bridge: switch
  its update channel to develop, or flash it over USB. After the migration it can go back to its own channel.

### Rolling the bridge out

This starts updates on hubs in the field. Hold it while a release blocker is open.

1. Tag a commit of `migration/firmware-2.0` as `2.x.y-dev.N`, above the version `version-develop.txt` names. The build
   that the tag push starts stops at the policy step, since the commit is not in `develop`. That is expected.
2. Dispatch `ci-build` on that tag with `server=prod` and `legacy-cdn=true`. The gate refuses `legacy-cdn` on a branch
   or for the dev server, and the policy step checks the version, the channel and the branch before anything is built.
3. The `legacy-cdn` job (`scripts/legacy_cdn.py`) moves the pointer only after all of these hold:
   - the build has every board, a littlefs image that mounts and a valid www image;
   - for every board, `repo.openshock.dev` lists this version and serves the same app and `www.bin`, checked against
     the trust store compiled into the firmware;
   - for every board, `firmware.openshock.org` serves the files a 1.x hub downloads;
   - the pointer reads back as an older version. An unreadable, empty, equal-precedence or newer one stops the job.

   A failed job leaves the pointer as it was, unless it says to check it. Re-run the failed job to try again; a new
   dispatch needs a new version, since the repository server accepts each only once.

### Publishing the final bridge

There is no way to do this yet. Releases after the bridge refuse beta and stable until 2.0.0 is a final GitHub release
and the repository server has it on beta or stable, and this branch's workflows cannot produce that:

- a final version on beta or stable has to be contained in `beta` or `master`, and the bridge is merged into neither;
- `release.yml` stages a draft from `beta` and `master` only, and the job that publishes the GitHub release runs on a tag
  push only, which stops at the policy step;
- the rollout publishes to develop only. It refuses a final version, because the server takes each version once: 2.0.0
  published on develop could never be moved to a channel that later releases accept.

`scripts/tests/test_bridge_sequence.py` holds this in place. The maintainers have to decide:

1. **Which channel the final bridge goes to, and on whose approval.** Publishing it from `migration/firmware-2.0` needs an
   exception to the branch rule, limited to one version and one branch, with a staged draft still required. The server
   would also offer it to every hub on that channel, not only to hubs coming from 1.x.
2. **Whether the final bridge is offered on the 1.x CDN**, or hubs migrate on a `2.0.0-dev.N`. That is older than the
   `min_version` 2.0.0 in the `release.json` of later releases, which the firmware itself does not check.
3. **How 1.x hubs on stable and beta get it.** Their pointers are never moved. Either those are moved too, or their owners
   have to switch to develop.
4. **Where the rehearsal happens.** One run publishes to the repository server and then moves the CDN pointer, and a second
   dispatch cannot publish the same version. Testing the served files before the pointer moves needs a hold between the
   two: a required reviewer on the `cdn` environment, or a separate workflow. The build artifacts the CDN job needs
   expire after 7 days.

The `cdn` environment needs the variable `BUNNY_STOR_KNOWN_HOSTS`: the SFTP endpoint's host key as `known_hosts` lines,
checked against a source other than the endpoint itself. Without it, or with another key, the upload is refused.

## The storage migration task

`Migration::Start()` (`migration/StorageMigration.h`, called from `app_main` after setup) reads the live table and,
on a hub that still has a 1.x `config` or `static0`, starts one task that runs the two migrations above in order:
the config partition first (no network needed), then, on the next boot and once WiFi is connected, the www
partition. Each step takes the OTA manager's flash-write lock for its whole run, so an install never writes `static0`
or runs while the table changes, and backs off while an install is running. A step that returns without restarting
is retried after ten minutes; `migrate now` over serial retries at once.

Both partition steps end in a restart, which must not release an E-Stop. Neither starts while the E-Stop is active, and
one pressed after the last check is stored before the restart: NVS is opened again once the table is written, and the
hub waits, stopped, for as long as the latch can be neither stored nor cleared. An update waits the same way before it
restarts into the new firmware.

Every table write risks the window under Recovery, so they are bounded, for both steps by the same count
(`components/migration/src/TableAttempts.h`): three tries per step and firmware version, kept in the shared `nvs`, the
second only after ten minutes of uptime and the third after an hour. After that the hub stays on the table it has until
`migrate now`, which makes one more try whatever the count, another firmware version, or a factory reset. A try is
counted right before the write, so a step refused earlier (a config not known to be safe, a download that failed) costs
none, and one that was counted stands even when the old table was put back, or when the shared `nvs` stopped reading
right before the write.

Only a 2.x-numbered firmware migrates by itself. A 1.x-numbered or dev build waits for `migrate now`.

The www image is the running release's `staticfs` artifact, which from 2.0.0 is `www.bin`. A build with no such
release (a dev build, a 1.x-numbered one) logs that and waits for `migrate www <url> <sha256>` over the serial
console, which downloads that image instead (plain `http://` works, for a server on the LAN). `migrate` alone says
whether anything is still pending. On the 2.x table nothing starts.

## Updates and the layout

What the bridge installs over the air depends on how far the hub is (`components/ota/src/UpdatePolicy.h`):

- A 2.x release needs both partitions migrated and `Config::IsMigrationComplete()`. The repository server's 2.x releases
  carry the www image, and firmware 2.0 reads its config from `cfg` alone.
- A 1.x release is only possible before the first step: 1.x does not start without its `config` partition. It runs with
  the settings of its own file, not with those changed on 2.x, and what it changes there is imported by the next update.

An update writes the app first, then the portal, and selects the new app last. The version the portal belongs to is
recorded in the shared `nvs` before it is written; a firmware that finds another version there (an update that failed
half way, or was rolled back), or a `www` that does not parse, downloads its own portal again. A version that was
rolled back is not installed again by the automatic checks, only when the backend or the user asks for it.

The first boot of an update runs its checks whatever the bootloader does. A 1.x hub keeps the bootloader it was flashed
with, and one without rollback support cannot undo a crash; there the firmware itself marks its image invalid when a
check fails, and an image whose checks were cut short is checked again on the next boot. Should there be no other
firmware to go back to, the hub keeps running this one, on defaults in RAM when its config store is unusable.

## Recovery

The table sector's erase-to-write window (one sector, well under a second, once per hub) is the one step a power cut
cannot recover from: the bootloader then finds no partition table. The app, config and assets are still on flash, so
writing the board's table restores the hub with its config:

```sh
esptool write_flash 0x8000 partition-table_<board>_<version>.bin
```

CI checks every board's table against its partition CSV (`scripts/recovery_tables.py`) and attaches it to the GitHub
release. A rollout from a dispatch publishes no GitHub release: take the table from the run's `recovery_tables`
artifact, which is kept for 7 days, before the rollout starts.

Flashing the merged image for the board at 0x0 also works but erases the config: WiFi networks, the account link and
every setting have to be entered again.
