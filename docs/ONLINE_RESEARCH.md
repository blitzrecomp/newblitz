# Online play: research notes (parked)

**Decision (team, 2026-11-29):** couch co-op stays the multiplayer for now. True online play waits until the user base
and demand are big enough to justify it. These notes are the starting point if it comes back.

## How others do it (as of 2026-11-29)

| Project | What | How | Connections | State |
| --- | --- | --- | --- | --- |
| [CBFD-Recompiled](https://github.com/sciaschi/CBFD-Recompiled/pull/142) (Conker, **N64ModernRuntime like us**) | the 2-4 player modes online, each player's view full screen | lockstep at controller reads: each peer sends its pad 2 reads ahead and waits for all; RDRAM hashes compared every 30 reads, a mismatch ends the match; everyone boots from scratch | direct UDP (GameNetworkingSockets), host forwards a port; no relay | merged 2026-10-17 behind `CONKER_NETPLAY` (off by default); Linux-Linux and Linux-Windows live, no desyncs; Mac untested |
| [mk64-online](https://github.com/gregoryjayuk/mk64-online) (SpaghettiKart fork) | MK64, 2 players | lockstep, 4 bytes/player/frame, delay from the measured round trip, inputs sent redundantly, per-frame state hash | room codes via ntfy.sh, STUN + UDP hole punching, optional self-hosted relay; no game server | hobby fork (2 stars), Mac and Linux tested |
| [gopher64](https://www.emunations.com/updates/gopher64) (emulator) | any game | GGRS (rollback-capable), but input delay only for now, picked in the lobby | server for matchmaking + NAT traversal, inputs P2P | shipping |
| [Anchor](https://github.com/garrettjoecox/anchor) (Ship of Harkinian), sm64coopdx | adventure co-op | syncs game events / positions, not inputs | server | different model: not for a one-screen football game |
| [DaBomb](https://nfl-blitz.com/) (arcade Blitz 2000 PC port) | 2 players | lockstep relayed through their server, fixed 8-frame delay, per-frame state digest, no rollback/reconnect | TLS over TCP to one Python server (64 connections, 20 rooms) | v1.4.0, Oct 2026; graded **B-** (below) |

### DaBomb's online, graded (read-only skim of their published 1.4.2 source, 2026-11-29)

Architecture B (tiny relay, no simulation on the server, single process). Sync & lag C+ (fixed 8-frame delay, no
rollback, adaptive delay or reconnect: one laggy player stalls both, a drop ends the match). Connection B- (TCP via
their server: no NAT trouble, but head-of-line blocking and a server hop per input). Accounts & security C (scrypt
PINs, but a wrong PIN silently makes a new account, 10,000 PINs per name, per-IP rate limit only, client-reported
results). Matchmaking B (strict compatibility digest of code + content; content negotiation not built). Robustness B-
(strict input validation, hardened container, untested at scale). Overall **B-**: an honest first version. Their
live counter read 0 players on Sunday 2026-11-29 ~11:55 PT.

## If we build it: the shape

- **Lockstep on controller reads**, as Conker does, on our N64ModernRuntime. Blitz is simpler than Conker: one shared
  screen (no per-player view), and remote players are just more ports (couch co-op over the wire, up to 4).
- **Determinism is the real work** (it was Conker's): a virtual timeline instead of host-clock VIs/timers/RSP-RDP
  completions, audio paced by that timeline, identical maths across compilers (their libm `sinf` differed in the last
  bit between Linux and Windows), RT64 writing nothing back into RDRAM, and a netplay profile that fixes or turns off
  everything of ours that writes game memory: season/league paks and lineups (must match), house rules, Redo, save
  states, Instant Replay, Autopilot, phone controllers' extras, tall view / DS dials if they touch game state.
  Build the record/replay + RDRAM-hash harness first (Conker's `--record/--replay/--hash-log/--jitter`).
- **Desync**: hash every N reads; recover by sending the host's save state (ours already exist), not just ending.
- **Delay**: 2-3 reads at our 30 Hz game rate to start; adaptive from the round trip (mk64-online); redundant inputs.
  Rollback later if ever (save states are big; Conker ruled it out at ~8 MB).
- **Connections**: room codes from our Cloudflare Worker (signaling), STUN + hole punching, and a relay fallback,
  needed for phones on cellular NAT (a Durable Object over WebSocket would do at 30 Hz).
- **Licences**: read both projects' licences before reusing any code; their designs are fair game.
