---
kind: safety
---
Limit how many shocker commands one message can run

## Release Note
Limit how many shocker commands one message can run

A message from the gateway or the local WebSocket with more than 64 shocker commands is now refused as a whole. Before, a small message could repeat one command about a thousand times, holding up other messages while some of the commands ran and the rest were dropped.

- The limit is the length of the RF command queue (`CONFIG_OPENSHOCK_RF_QUEUE_SIZE`). Repeated references to one command each count
