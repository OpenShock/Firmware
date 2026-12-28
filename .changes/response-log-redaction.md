---
kind: security
---
Keep backend response contents out of the log

## Release Note
Unexpected backend responses no longer expose secrets in the log

When the hub could not understand a response from the backend it logged the whole response, which could include the hub token and shocker IDs. It now logs only which field was wrong, and its type and length.
