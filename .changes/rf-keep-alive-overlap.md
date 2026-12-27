---
kind: fixed
---
Don't let a keep-alive interrupt a running command

## Release Note
Keep-alives no longer interrupt running commands

- A keep-alive that falls due while its shocker is being sent a command is dropped. Before, its zero-level frames alternated with the command's
