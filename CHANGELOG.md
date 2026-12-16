# Changelog

## Unreleased

- Multiplayer > Infinity: create or join an online match on the game's own pages. "LAN or Virtual LAN" stays on the LAN.
  Needs a GoldenEye 007 XBLA PC with `online_set`; on an older one the matches stay on the Online page.
- Matches work on a server with an https address without a port.
- Server: behind a proxy on the same machine, the matches' rate limit counts each player's own address
  (`CF-Connecting-IP`, as the seat API does) instead of everyone as one.
- Server: a player is named only by their seat ticket, so nobody can play as someone else (npln 56fed1e).

## 2.0.0

- SpyAgentMP is now online multiplayer for GoldenEye 007 XBLA PC. (Versions 1.x were the N64 mod, retired; it is on
  the `n64` branch.)
- System Link over the internet: host a match or join one from the Online page, then play System Link as on a LAN.
  Players connect directly, through the server's relay only when their routers allow nothing direct.
- Join with Discord: your Infinity gamertag becomes your player name while you are signed in.
- Needs InfinityMP's build of GoldenEye 007 XBLA PC (plugin support).