---
kind: fixed
---
Fix hidden networks, manual disconnects, DNS on failover and revoked account links

## Release Note
More dependable connections

The hub connects to hidden WiFi networks and finds them again after a restart. When you disconnect from WiFi in the setup page, the hub stays disconnected until you connect again. Name lookups keep working when a cable is plugged in or pulled out next to WiFi, and the setup page shows the hub as unlinked when its account link was revoked.

- While a scan shows an unnamed network, saved networks that no scan has listed are tried in turn, with a backoff
- The preferred interface's DNS servers are restored when another interface starts DHCP or a renewed lease brings new ones (`CONFIG_ESP_NETIF_SET_DNS_PER_DEFAULT_NETIF`)
- A failed or stopped WiFi scan no longer counts towards dropping networks from the list
- A wired hub no longer opens its setup access point while Ethernet is still getting its address after boot
- A shocker model this firmware doesn't know is skipped instead of keeping the hub offline
- A gateway message with more commands than `CONFIG_OPENSHOCK_MAX_COMMANDS_PER_MESSAGE` (default 64) is rejected before any of them runs
- Long WiFi scan results are sent to the setup page in messages of 16 networks
- An unreadable access point name or hostname no longer drops the saved networks, and `jsonconfig set` refuses a network it can't store instead of leaving it out
- Unlinking the account reports an error and keeps the link if the hub can't save it, instead of reporting success and linking itself again
