---
kind: added
---
Adjust pulse timing for all RF protocols in the captive portal or over serial

## Release Note
Open **Advanced → Hardware** in the captive portal to view and save RF timing skew. Over serial, use `rfskew` to read the hub-wide offset or `rfskew 50` to add 50 microseconds to both halves of each data bit. The offset applies to all five RF protocols. Sync and idle gaps stay fixed except for the CaiXianlin sync low, which follows its long data pulse.

The command accepts whole microseconds from -100 to 100. For CaiXianlin, 50 reproduces the 800/300 timing used in 1.4.0. The hub saves the offset across restarts and includes it in configuration backups as `rf.skewUs`. Use `rfskew 0` to restore all protocol defaults.

Let the previous transmission finish before testing a change. Active sequences keep their original timing through the stop frame. Test reception with sound commands.
