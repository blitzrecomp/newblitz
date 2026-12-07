# Autopilot: the CPU plays both sides

A whole normal Arcade game with nobody at the controls: kickoff, play select, every play with the normal game camera,
halftime, the final whistle and the final stats. For watching, and for footage (branch `autopilot`, 2026-11-27). The
attract demo can't do this: its clock never runs and it cuts away after a minute.

## Using it

- **Settings → Rules → Autopilot** (its own AUTOPILOT section, after CPU):
  - **Off** (the default; it's not remembered, so every start is Off).
  - **On**: every Arcade game you start is played by the CPU, from its VS screen. Turned on mid-game, it takes over at
    the next play.
  - **Back to Back**: it also sets the games up: from the title, the attract loop or the main menu it goes into Arcade
    with random teams (and Choose CPU Opponent's list, if that's on), a random stadium (Day, Night, Snow, Old day, Old
    night, Old snow) unless Rules → Stadium names one, and no Pick Your Crew panel (the remembered crews play). After the
    final stats the game goes back to its title, and the next game starts from there.
- **Settings → Rules → Autopilot Skill** (right below it): how well each side plays while Autopilot plays.
  - **Even** (the default): both sides at the same CPU level, the average of the two teams' (half up).
  - **Even + Catch-Up**: the same, plus the game's own catch-up for whichever team is behind (below).
  - **Teams'**: each team at its own CPU skill, as the game does with nobody at the controls (the 45-0 Oregon State v
    Fresno State game: 3 v 6).
  - Only while Autopilot plays; hidden in Original 1999, where Autopilot plays at the teams' own. Remembered, like the
    other Rules. Live: `AUTOPILOT skill even|catchup|teams` (`tools/live.sh autopilot skill even`), or
    `BLITZ_AUTOPILOT_SKILL=even|catchup|teams` at launch.
- **Stopping it:** **Start** on any controller (or phone, or touch) asks "Stop Autopilot?". *Stop Autopilot* turns it off:
  in a game the players take over at the next play (they get their controllers back then), and later games are yours.
  *Keep Watching* carries on. Settings → Rules → Autopilot → Off does the same.
- **Nothing interrupts it:** while it plays (and while Back to Back sets up a game) no controller, phone or touch press
  reaches the game: a stray press can't join a player in, pause the game or change a play. The app's own controls still
  work: the Settings menu (Select, Esc), Instant Replay (F9), screenshots and clips (F12, Shift+F12), save states.
- **The live command** (tools/live.sh, the dev input file): `AUTOPILOT on|loop|off|status|trace`, or `tools/live.sh
  autopilot loop`. `BLITZ_AUTOPILOT=on|loop` turns it on at launch (tests).
- **Recording:** `tools/capture/autopilot.sh` (below).

## What it changes, and what it leaves alone

- **Arcade only.** In a Season or Tournament game (Blitz Party is a Tournament) it never plays: the VS screen says
  "Autopilot plays Arcade games only: this one is yours", and Back to Back doesn't press anything in their menus.
- **No saves:** the game credits no player's record (no human in the game), and as a backstop the Controller Pak refuses
  any write that would change it while Autopilot plays (`[pak] refused a write during Autopilot`). Resume Interrupted
  Games keeps no checkpoint of an Autopilot game.
- **The look:** the first-play tips are off (the game's own attract-demo setting), and the empty ports' bars along the
  bottom ("PRESS START" / "TO JOIN IN") aren't drawn. Nothing of the app's own pops up: no first-time hints, no Receiver
  Buttons icons or Play Art (there's no human quarterback). One toast when the first game starts ("Autopilot: the CPU
  plays both sides. Start to stop it.").
- **Smarter Play Calling** (Rules → CPU) applies to both sides when it's on: neither side has a human.
- BLITZ DS's drive board and the two-screen view run as in any game (the plays log as usual).

## How it works (src/game/autopilot.cpp)

The game keeps a bit per controller port with a human in it (`0x802EA418`: bits 0-1 the left team, 2-3 the right). With
none it plays both sides itself, as in the attract demo, but as a real game (phase `0x802EA420` = 2). Its own init then
turns the first-play tips off (ovl_a `0x802FF1B4`: `0x80283C24` = 0, `0x803344DC` = 2, as for the demo), play select
doesn't wait for a pick, and the end-of-quarter records loop (`0x80301FA4`) credits no port.

| Where | What |
|---|---|
| VS screen (house_rules.cpp's hook, main `0x8024B880`) | keeps the bits and clears them, before game init reads them; Back to Back's random stadium |
| Top of each play (checkpoint.cpp's hook, ovl_a `0x802FF8E8`) | on mid-game: clears them; turned off: puts them back (the players take over) |
| Game over (checkpoint.cpp's hook, ovl_a `0x80302138`) | `[autopilot] final whistle: 30 - 15 (game 1)` |
| `get_input` (dev_input.cpp) | first the controller's own buttons (Start asks to stop), last the game's: nothing but Autopilot's own presses |
| UI tick (main.cpp) | the prompt, the setting shown, the waiting screens, Back to Back's steps |
| gfx_ext.cpp's sprite hooks | the join bars (`TB_EMPTY`, `TB_JOIN`, `TB_PRESS`): their rectangles (G_TEXRECT + the two RDPHALF words) become G_NOOPs, every other command (texture loads, tiles) stays; the title, main menu and Controller Pak menu recognised by their art |
| controller_pak.cpp | refuses a changing write while it plays |
| crew.cpp, hints.cpp, receiver_targets.cpp, play_art.cpp | no crew panel in Back to Back; no hints, icons or Play Art |

### Autopilot Skill (the CPU levels)

Every team has a hidden CPU skill, drone_base (team +0x0C, 3..11; a league team gets its NFL `base` team's unless its pak
sets `cpu_skill`). The skill function, ovl_a `0x80324660`, runs every play (from the game loop at `0x802FFFF0`) and sets
each side's **level** (`0x802EA548[2]`, 0..11). The level picks the row in the catch / interception tables
(`0x80335960` and the four after it) and the field goal bonus (`0x80335AE0`: -10 ... +20, and +200 at 11, so every kick
is good). What the function does (build/research/AUTOPILOT_LOPSIDED.md, build/analysis/cpu_logic.md §2):

- **Its inputs:** the two scores (`func_8024D508`), their gap scaled by the quarter (`gap += gap * min(quarter, 3) / 2`:
  x2.5 in Q4), the power-up codes (`0x80282ED4/ED8/EDC`, +2 each, at most 3), the human bits (`0x802EA418`, with
  `0x80283BE8` for four players).
- **Both sides human** (`0x80324960`): with a gap of 2 or more, the leader gets 5 - gap/4 and the trailer 5 + (gap+2)/4
  (0..10), plus power-ups; No CPU Assistance (`0x80282EA8`) turns that off (both 5).
- **One human** (`0x80324A8C`): the CPU's base is its drone_base + the mode's Difficulty option ({-3, 0, +3}[options & 3], `func_8025A26C`'s options
  word; docs/CPU_SKILL.md) + 1 for
  `0x80367D84` >= 2 and >= 4, held to 3..11; three thresholds per base level at main `0x80283E48`. Player ahead (or tied):
  the player's side 5 - gap/4 (not under 0), the CPU's base + (gap+2)/4 (to 11, but held at 10 while the gap is under the
  first threshold). CPU ahead: the CPU's base - gap/4 (not under the second threshold), the player's 5 + (gap+2)/4 (not
  over the third). An unnamed flag, `0x80283BF0`, halves the divisors. Then the repeat-play penalty (the player's play in
  a 5-deep history at `0x80364D48`: repeats/2 off the player, (repeats+1)/2 onto the CPU), the Smart CPU code (CPU 11),
  the player's power-ups. It also sets `0x80367DDC` (CPU ahead) and `0x80376A84` (a weak CPU), read by the catch code.
- **No humans** (`0x80324A58`, Autopilot and the attract demo): each side's level = its own team's drone_base, and
  straight out. No catch-up, no power-ups.

**The hook** (blitz2000.toml, `ovl_a_func_80324660` before `0x80324FB4`, the common exit every path reaches; engine32 and
team+ take it from there): while Autopilot plays and the human bits are 0, the two levels there are the teams' own;
`blitz_autopilot_skill` (autopilot.cpp) rewrites them:

- **Even:** both = (left + right + 1) / 2. Two strong teams still play a sharp game and two weak ones a sloppy one, but
  neither side has the edge; with equal skills it is the same as Teams'.
- **Even + Catch-Up:** the one-player arithmetic with the leader in the player's place, both centred on the even level
  E instead of the player's 5 and the CPU's skill: leader E - gap/4 (not under 0), trailer E + (gap+2)/4 (to 11, held at
  10 while the gap is under `0x80283E48`'s threshold for E, never under E). Tied: both E. No CPU Assistance on: no
  catch-up (as in a game of two humans). Example, E = 5: down 7 in Q1 (gap 7): trailer 7, leader 4; down 7 in Q4 (gap 17): trailer 9, leader 1.
- **Teams':** left alone.

Why a hook and not the game's own path with a faked human bit: faking the leader as human inside the function would
give the leader the player's flat 5 (not its team's skill), feed the leader's plays into the repeat-play history, add
the Difficulty option, and set the weak-CPU flag that hands a leading low-skill CPU level 0 and the "player" 10.
Rewriting the two levels after the function keeps the game's arithmetic and none of those side effects, and needs no
address that differs between the engines (it only reads the levels, the scores and the quarter).

`[autopilot] skill: left 7 right 7 (mode even; teams' 3 11; score 0-0, quarter 1, gap 0)` is logged whenever the levels
change (and at the first play of each game).

**The screens after a play** (phase 3 between quarters: the strategy tips page, halftime stats; after the final whistle:
final stats, phase 4, then the title): A on port 0 once a screen has been up 8 s, then every 3 s, until the game moves on.
At the title (phase 0) Autopilot lets go of the game.

**Back to Back's steps** (about every 2.5 s, port 0): at the title or an attract page, Start (only once the title has been
drawn: Start during the boot screens opens the Controller Pak menu); on the main menu, A (Arcade, where the cursor is
after an Arcade game; from a Season's main menu A goes into Season, and Back to Back then waits); in Arcade's menus (game
mode 0, phase 1): Left, then A (Play; Controller Select puts player 1 on the left team); at team select a random number of
Up or Down presses, then A, for the player's list and then Choose CPU Opponent's. The Controller Pak menu, if it ever
shows, gets B. Outside game mode 0 (phase 1) it presses nothing.

Learned on the way: the title, the attract loop **and the main menu** all have phase 0 (phase 1 starts at Arcade's
menu); Start on the main menu selects the item under the cursor; the game goes back to its title after the final stats
(phases 3, 4, 0), not to the main menu.

## Recording: tools/capture/autopilot.sh

    tools/capture/autopilot.sh [--games N] [--no-record] [--all] [NAME]

Opens New Blitz (your Modern build) on a copy of your data (`build/autopilot_data`; your settings, saves and records
aren't touched) in a 1920x1080 window on the main screen, turns on Back to Back and records at 60 fps with only the game's
sound (record.swift, as session.sh). After N games (default 1, about 15-20 minutes each) it waits for the title, quits
the game and cuts every touchdown, turnover and big gain into its own clip (cut.py; `--all` every play). Output:
`~/Movies/New Blitz Trailer/autopilot/<date time> NAME/`: session.mov, events.jsonl, clips/, app.log. `--no-record`: no
recording (a test, or an unattended run); its log goes to `build/autopilot_runs/`. Hands off: Start would ask to stop.
About 200 MB a minute of HEVC.

## What's been checked (Mac, 2026-11-27)

On 1.0.5 (main merged in), Modern, muted, virtual pads (screenshots in build/shots/live/):

- **The HUD mid-play**: the score bug, play-result banners, FIRST DOWN / TOUCHDOWN, the score panel all draw clean with
  the join bars gone (b_grid.png, b17_bug.png); the bars come back once the players take over (s_grid.png).
- **Game after game**: Back to Back from launch: game 1 (DET-GB) to the final whistle, halftime and final stats
  pressed through, the title, then game 2 (HOU-KC, snow) set up and kicked off by itself (h_half1.png, f_row.png).
  About 15 minutes a game.
- **Stop / take over**: Start on pad 2 opens "Stop Autopilot?" while the play goes on; Keep Watching (pad, or Tab +
  Return) carries on; Stop Autopilot → the next play select is player 1's, the join bars and Receiver Buttons are back
  (s_grid.png). `AUTOPILOT on` again mid-game takes over at the next play.
- **Records**: the Controller Pak file is byte-for-byte the same after two games; plays.log logs each game as usual;
  events.jsonl gets every play.
- **tools/capture/autopilot.sh --no-record --games 1**: one game, then the title, then it quits by itself (it waited
  for a log line the game never printed: fixed). The recorder, run by hand on the same window for 12 s: 60 fps HEVC +
  AAC, and cut.py cuts its clips. cut.py no longer calls every punt and kickoff return a TURNOVER.
- Not checked: a real controller, a recording with sound, Android. **On a laptop screen** (1512x982 points) the capture
  window (1920x1080 points) doesn't fit: the recording comes out 3840x1784, clipped top and bottom (common.sh's sizing,
  shared with session.sh): record on a big external display, or give the window 960x540 there.
