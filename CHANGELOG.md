# Changelog

## 2.3.1

- Server: on NobodyPlaysLonelyNow 13b7890. It can take identity tokens signed under the Identity Provider's other
  public URLs too (`[identity] also_issuer`), for its move from https://id.anarqz.dev to https://id.infinitymp.dev.
  The mod is unchanged: it uses the Identity Provider its server names, and keeps your account across that move.
## 2.3.0

- The official server is https://spyagentmp.infinitymp.dev. Its old addresses (216.238.102.237:7002 and
  spyagentmp.anarqz.dev), saved or still listed, are read as the new one, and the saved settings move to it once.
  Your account and gamertag stay as they are.
- SpyAgentMP is now under the GNU AGPL, version 3 or later, with NobodyPlaysLonelyNow's additional terms
  (`npln/ADDITIONAL-TERMS.md`). Versions up to 2.2.0 keep GPL-3.0-or-later.
- Online > About SpyAgentMP: "Built on NobodyPlaysLonelyNow by anarqz", the license and the source, with links.
- Server: on NobodyPlaysLonelyNow c58c153. It takes identity tokens for its other addresses too (`[identity]
  also_accept`), and says what it is built on at start and with `server --version`.
- Needs a server with `also_accept` for https://spyagentmp.infinitymp.dev (the official one has it before this
  release).

## 2.2.0

- Infinity is moving to infinitymp.dev: the server list comes from https://beholder.infinitymp.dev by default (the
  same Beholder as beholder.anarqz.dev). Servers and accounts saved on anarqz.dev keep working.

## 2.1.0

- Multiplayer > Infinity: create or join an online match on the game's own pages. "LAN or Virtual LAN" stays on the LAN.
  Needs GoldenEye 007 XBLA PC 1.1.0 (InfinityMP); on 1.0.0 the matches stay on the Online page.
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