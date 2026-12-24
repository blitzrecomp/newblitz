# The companion log

BLITZ DS's companion panels (Game Flow, Scoreboard, the drive board, play by play) used to keep the game in memory only, so a
save state load, a Save & Quit pick-up, Redo Play or an app restart lost it, or kept plays the load had undone. The companion
log keeps each game's plays in a file of its own and links save states to it. Branch `companion-log`, 2026-12-24.

Code: `src/game/companion_events.h` (the classifier, pure), `src/game/companion_store.h` (the file format, pure),
`src/game/companion_log.cpp` (reads the game, writes the file, the save state link), `src/game/companion_log.h` (the API the
panels read). Hooks: `checkpoint.cpp` (play top, game init, game over), `play_log.cpp` (play end), `savestate.cpp` (after a
restore), `ds_view.cpp` (one marked block: rebuild the panels from the log). Test: `make test-companion`
(`tests/companion_log_test.cpp`).

## The file

`<app folder>/companion/<game id>.jsonl`, one JSON object a line, append-only. The id is
`YYYYMMDD-HHMMSS-<team0>-<team1>-<4 hex>` (local time the game started, e.g. `20261224-002524-SF-LAR-3b0b`).

```
{"t":"game","v":1,"id":"...","teams":["SF","LAR"],"since":"kickoff","created":<unix ms>,"q":0,"clock":120,"score":[0,0]}
{"t":"play","seg":0,"n":0,"ev":"kickoff","how":"returned","q":0,"clk0":120,"clk1":114,"side":1,"team":"LAR","down":0,"togo":0,
 "spot":0,"kind":1,"res":4,"flags":263688,"conf":2,"score":[0,0],"scored":[0,0],"next":{"side":0,"down":1,"togo":30,"spot":17,"kind":0},
 "snap":<unix ms at the top>,"wall":<unix ms at the end>}
{"t":"seg","seg":1,"parent":0,"from":8}
```

- `game`: the header. `since` is `kickoff`, or `pick-up` when the history starts at a loaded point (a save state from before
  this feature): then `q`/`clock`/`score` say where.
- `play`: one per play, plus markers (`quarter_end`, `half_end`, `game_end`, with `res` -1). `n` counts from 0 along its line.
  Optional fields: `gain` (yards, plays from scrimmage), `first` (first down), `turnover`, `td` + `td_side` (touchdown, scoring side),
  `snap` (0: the top wasn't seen). `spot` is yards from the offense's own goal; `q` is 0-3 (4+ overtime); clocks are seconds
  left in the quarter.
- `seg`: a new line. Seg 1 is seg 0's first 8 plays, then its own. Loading an earlier save state and playing on starts a new seg
  instead of rewriting the file, so a later save state from the old line still finds its plays. Redo Play makes one too.

Writes go through a writer thread: `fopen("ab")`, `fwrite`, `fflush`, `fsync` per line; the file closes after 5 s idle. A kill
loses at most the line being written; reading skips a torn or junk line and a seg whose parent is unknown. Pruning, once per
session on the first write: keep the 50 newest files and at most 4 MB (the current game's file is never pruned).

## How save states link to it

The log registers a save state module, `companion_log` (`savestate_register`), so every snapshot carries it: the slots,
`quit.state` (Save & Quit), the Redo ring, marks and the rescue state. The blob (`Track`, POD, magic `CLOG`, version 1) holds
the game id, the seg, how many plays that line had, the last play top's state (so a load mid-play still classifies the play
that finishes), the last quarter and score.

On a restore (`blitz_companion_after_restore`, after the modules load):

- same game id as in memory: the history is cut back to that seg and count, from memory;
- another id: the file is read and cut back to that seg and count (an app restart, a pick-up);
- the file is gone (pruned, or another device's save): a new game starts here, `since: pick-up`;
- no `companion_log` blob (a save state from before this feature): a new game starts at the loaded point, `since: pick-up`.

The next play after a restore appends: if the line already has more plays than the save state had seen, a new seg starts there.
A new game (the game's init hook at quarter 0, 0-0) gets a new id; a soft reset clears.

The panels: `blitz::companion::current()` returns the game (plays, markers, header); `reloads()` changes when the history was
replaced (a load, a pick-up, a new game) and `generation()` on every change. `ds_view.cpp`'s `companion_reload()` rebuilds
the Game Flow chart, the play by play and the current drive from it when `reloads()` changes, and logs
`[drive] from the companion log <id>: N plays in the game, M in this drive`. Plays as they happen still reach the panels
through `blitz_ds_play` (play_log.cpp), as before.

## Event detection

At the play's top (`0x802FF8E8`) the log keeps the state: phase, quarter, clock, sides, line of scrimmage, down, first-down
marker, play type, flags, score and both teams' stat blocks (`0x802CA7D0`, 0x90 bytes a side, the arcade `tdata_t` layout,
checked on the Mac). At the play's end (the join, `0x80301E0C`) `classify()` compares. Inputs: `last_play_type` (0x802EA50C:
the play just run), `game_flags` (0x802EA510), `play_result` (0x802EA514), `off_init` (0x802EA480: offense at the snap),
`off_side` (0x802EA47C: who has it next), `off_turnover` (0x802EA488), the score and the stat deltas.

Confidence: 2 = the game's own result code or stat counter says so; 1 = inferred from flags or the score; 0 = a guess.

| Event | How it's detected | Conf | Seen on the Mac |
|---|---|---|---|
| kickoff | `last_play_type` 1. Kicker: `off_init`, except a quick kick (flag 0x1000, every kickoff but the half's opening kick and onside) where `off_init` is already the receiver. Never a turnover. How: touchdown/touchback/out of bounds/returned by `play_result`; kicking team holding it after = recovered | 2 | yes (opening, after TD/FG/safety, 2nd half) |
| onside | as kickoff, flag 0x10000 (GF_ONSIDE). Recovered by kickers when `off_side` = kicker | 2 | yes (a free kick after a safety, receivers recovered) |
| punt | flag 0x100 (GF_PUNTED). How: out of bounds (res 12), downed (13), touchback, returned, muffed, return TD. Never a turnover | 2 | yes (returned, out of bounds, touchback) |
| field goal | `play_result` 7 | 2 | yes (fga and fg counters both +1) |
| field goal missed | `play_result` 9; also kicked (0x200) + new possession, no result: blocked or returned (conf 1) | 2 / 1 | yes (res 9, fga +1) |
| extra point / missed | try (`last_play_type` 4) with a snap of its own, `play_result` 8 or 1 point scored / result 9 | 2 | unit test only |
| extra point (free kick) | the free extra point has no play of its own: the try's top (play_type 4) is followed by the kickoff's end with the point already scored. Logged as its own record before the kickoff | 1 | yes (twice: 6-2 → 7-2, 0-11 → 0-12) |
| two-point good / failed | try, `play_result` 11 / 10 (or 2 points scored); a safety on the try (3) = failed | 2 | unit test only (autopilot always took the free point) |
| touchdown (run / pass / return) | `play_result` 1. Scoring side from the score change. Offense: pass if the forward-pass flag, else run. Defense: turnover; interception return / fumble return by the stat counters (conf 2), else by flags (conf 1). On a kick: return TD | 2 / 1 | rush TD yes |
| safety | `play_result` 2 (the safeties counter is credited in the stats to the team giving it up). How: sack/pass/run | 2 | yes (sack in the end zone, 0-2) |
| interception | ball changed hands on a scrimmage play and the defense's interceptions counter rose (conf 2); else pass flags and no fumble flag (conf 1) | 2 / 1 | **not seen** (none in ~110 autopilot plays) |
| fumble lost | ball changed hands and the offense's lost-fumbles counter rose (conf 2); else fumble flag 0x800, no pass thrown (conf 1) | 2 / 1 | yes (3 times, lost +1 each) |
| turnover on downs | ball changed hands and `off_turnover` set (conf 2), or a plain down/incomplete result with no possession-change flag (conf 1) | 2 / 1 | yes |
| incomplete | `play_result` 5, same side keeps it | 2 | yes |
| sack | the defense's sacks counter rose | 2 | yes (many) |
| pass / run | completions counter rose = pass; else attempts without a rush = pass; rushes counter = run (a ball caught behind the line counts as a run, as the game's stats screen does); without stats, by flags (conf 1) | 2 / 1 | yes |
| first down | after a kept play: next down is 1, result down/fumbled out of bounds, next play a normal snap | 2 | yes |
| quarter end / half end / game end | markers: the quarter number changes between plays (half end after Q2), game over hook | n/a | quarter and half yes |

Score changes the log didn't see a play for (between two tops) get a record of their own, so the score in the file always
adds up.

What wasn't reliable and isn't used: the punts counter (stat word 12) and the extra points counter (word 8) never changed on N64;
`game_flags` aren't cleared at the play's top, so flags are only trusted where the result code agrees.

## Timing

Each play logs one line when it ends (a free extra point logs `LAR try: extra point (free kick) | Q2 1:31 @... (no play end of
its own: read from the score at the kickoff's end)`; the first play after a load says `its top was before a load`):

```
[companion] play 35: SF 1st & 30 at own 16: fumble lost, TURNOVER | Q2 0:59 -> Q2 0:53 @00:35:04.312 (5.3 s after its top) score 7-5 [res 4 flags 0x24ca8 conf 2; stats fum[0]+1 lost[0]+1]
```

game clock at the snap and at the whistle, the wall time it was logged, how long after the play's top (the snap's play select
included, so it's play select + the play), the score and the evidence. Restores log
`[companion] restored <id> seg S at play N (M in its file's line, mid-play)`; a new line logs `a new line (seg S) from play N`.
`BLITZ_COMPANION_RAW=1` adds `[companion raw] top/end ...` with every state field and stat word, for checking a new case.

The play's record (and the panels' update through play_log.cpp) comes at the join, when the whistle's play-end sequence is done
and the game is back to the huddle: about 2-7 s after the top on the Mac, so the second screen shows a play once the next play
select is up, not at the whistle.
