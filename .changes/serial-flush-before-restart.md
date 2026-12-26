---
kind: fixed
---
Send the serial command result before restarting

## Release Note
Serial tools reliably see the result of commands that restart the hub

The `Success` line of a command that saves a setting and restarts could be lost when the console was busy.
