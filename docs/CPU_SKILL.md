# CPU skill: how hard the computer plays (2026-12-06)

Read from the recompiled code (build/engine32/RecompiledFuncs) and the ROM. "Inferred" marks what wasn't confirmed.

## What a team carries
Each team record has a hidden **drone_base** at +0x0C (3 easiest .. 11 hardest). The team-select bars (passing,
rushing, linemen, defense) only pick bar images; special teams (+0x08) is the only bar read in play. NFL Blitz 2000 has
no per-player ratings. New Blitz: the team store's `t.cpu` (team_store.h); NFL 2026 Live from the standings
(rosters_live.cpp `cpu_skill_live`, skill.json) or 1999's; league paks set `cpu_skill`.

## A game (Arcade, Tournament)
- Before each game 0x802F5360 copies each team's record, +0x0C included, to 0x802E9408 + 0x64 * side.
- Each play, the skill function (ovl_a 0x80324660) sets each side's level at 0x802EA548 [2]:
  - **One human** (0x80324A8C): CPU base = copy +0x0C + `{-3, 0, +3}[options & 3]` (the mode's own **Difficulty**
    option; func_8025A26C picks the options word: 0x802B87E0 Arcade, E2 Tournament, E4 Season; table 0x802AC270)
    + 1 for 0x80367D84 >= 2 and 1 more for >= 4 (inferred: the signed-in player's record), held to 3..11. Human side 5.
  - **Catch-up**: the gap grows by gap * min(quarter, 3) / 2. Player ahead: player 5 - gap/4 (not under 0), CPU
    base + (gap+2)/4 (to 11, held at 10 while the gap is under T1). CPU ahead: CPU max(base - gap/4, T2), player
    min(5 + (gap+2)/4, T3). 0x80283BF0 set: the divisors become /2. Then the repeat-play penalty, the Smart CPU code
    (CPU 11), power-ups, the human side capped at 10. A leading base-3 CPU sets the weak-CPU flag (CPU 0, player 10)
    when 0x80283BF0 is 0.
  - Thresholds at main 0x80283E48 (T1, T2, T3 by base level), read after the 3..11 clamp, so never out of range:
    3: 99,0,10 · 4: 99,1,10 · 5: 99,2,10 · 6: 99,4,9 · 7: 99,5,8 · 8: 14,6,7 · 9: 8,7,6 · 10: 6,8,5 · 11: 0,11,5
  - **Two humans** (0x80324960): both 5, catch-up between them; No CPU Assistance (0x80282EA8) keeps both at 5.
  - **No humans** (Autopilot): each side its raw +0x0C, no clamp.
- Team Select Bar's **Change Difficulty** (team_select_bar.cpp) writes the CPU side's copy +0x0C at kickoff (0x80302F40),
  so the Difficulty option, the clamp and the catch-up still apply on top.

## Season
- **The weekly skill table does nothing in play.** 0x802FBAAC fills 0x8033B988 each week (each team's +0x0C; from
  week 1, seeded from the season record, 4 random teams flipped to 13 - skill; from week 17, skill - 16 + week, to 11).
  Its only reader, the getter at ovl_b 0x802FBBD0, is never called (no jal, no pointer to it in the ROM).
  adv_season.cpp keeps the same shape for Advanced (playoffs +1..+4); same result.
- **The simulated games** (802FD094) use each team's raw +0x0C, the difference clamped to +-8. This is where a team's
  skill shows in a Season: who wins the games you don't play, so the standings.
- **Your own Season games**: game mode 2 halves the CPU side's copy at kickoff (ovl_a 0x802FF13C..0x802FF194):
  `(+0x0C + [0x80283BF4]) / 2`, and 0x80283BF4 is 0 and never written. So 3..11 become 1..5, then the one-human clamp
  makes them 3..5 on Normal, the same every week. The Season's Difficulty option adds or takes 3; catch-up applies
  (inferred: 0x80283BF0 is set during Season games, so it pushes about twice as hard, and no weak-CPU path).
  Inferred: Advanced Season runs as mode 2 too.
- **Live 2026 values (4..11) in a Season**: nothing goes out of range. Your games: 4,5 -> 3; 6,7 -> 3; 8,9 -> 4;
  10,11 -> 5 on Normal. The real change is in the simulated games and so the standings.
- **A Difficulty override in a Season** would run after the halving (0x80302ED4 is called at 0x802FF288, after
  0x802FF178) and replace it: Even against a 10 would be 10, not ~5. To match Season, write want / 2. Today
  tsbar_kickoff leaves mode 2 alone (team_select_bar.cpp ~260) and the bar hides Difficulty in Season.
