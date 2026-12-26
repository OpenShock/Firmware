---
kind: fixed
---
Report settings as saved only when they are, and keep what could not be read

## Release Note
Settings that could not be saved are no longer reported as saved

If the hub's settings storage is damaged or unreadable, saving a setting, linking an account or adding a network now fails with an error instead of seeming to work until the next restart. A factory reset now wipes the settings storage completely.

- A section that failed to load is read again before an update and refuses the update while it stays unreadable, instead of writing the defaults over it (which deleted every stored WiFi network)
- Factory reset erases the whole `cfg` partition, a newer NVS format included, and purges a config left in the shared `nvs`; it reports a failure instead of restarting as if it had worked
- `Config::HasUsableStore()` tells whether the hub runs on its stored config, including a config the migration never moved into `cfg`
- A `jsonconfig` document with a NUL character in a string is refused before anything is saved
