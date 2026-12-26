---
kind: fixed
---
Show the hub as unlinked when its token is revoked, and tolerate newer shocker models

## Release Note
A hub removed from your account now shows as unlinked

When the server rejects the hub's token, the hub ends its session and the setup portal shows it as unlinked instead of connecting. The token is kept and tried again later, in case the rejection was temporary.

- Skip shockers of a model this firmware doesn't know instead of rejecting the whole list
- Accept only letters and digits in link codes
- Reject command lists of more entries than the RF queue can hold (64 by default) as a whole
