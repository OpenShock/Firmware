---
kind: security
---
Skip null entries in a shocker command list instead of crashing

## Release Note
Malformed shocker commands no longer crash the hub

A command list with an empty entry, sent over the setup portal or the gateway connection, is now skipped instead of crashing the hub.

- The FlatBuffers verifier accepts a zero offset in a vector of tables, so each entry is now checked before it is read
