# The Roster Editor's AI prompts, and how they were tested

The words live in `src/game/custom_roster.h` (`ready`, `rules_text`, `photos_text`), and nowhere else: the editor's page, its notes at
`/ai` and the website's copies all come from there. `make roster-prompts PROMPT='season 1999 "Buffalo Bills"'` prints one as the app
copies it (`ROSTER_NAMES` is a file of team codes and names). After changing the words, try each prompt on an AI again and update the
website's copies.

## Tests, 2026-12-28

Each run was a new Claude Sonnet agent that saw only the prompt and could search the web. Numbers were then checked against StatsCrew's
roster for that year, except where noted.

| Run | Numbers right | Photo seen for the skin tone | What changed afterwards |
|---|---|---|---|
| All-time, all 32 teams, no web (first notes) | not checked in full | none | Shared numbers allowed; `keep`; use all six tones |
| All-time Titans | 15, by its own check; some chosen from memory | 11 of 15 | Point to each player's own page for numbers |
| 1985 Bears | 15 of 15 | none | Name sources that let an AI in (Pro Football Reference doesn't) |
| Super Bowl XXXIV | 30 of 30 | none | The kicker; numbers "that season"; ask for photos outright |
| All-time Raiders | 15, by its own check | 15 of 15 | Measured photo colors for the six tones |
| Dolphins at Jets, October 23, 2000 | 30 of 30 | 14 of 30 | For one game, who counts |
| 1999 Browns, through `/ai` | 15 of 15 | 9 of 15, 2 of them in helmets | Starts first, fame second; games started |
| 1985 Bears with pictures, as a zip | 15 of 15 | 14 of 15 in color | Color photos, face uncovered |

| Whole league, 2021, 32 teams with benches, as a file | 760 of 768 match; the rest are 3 shortened names and 5 players who left mid-season | all, as small pictures | About 20 tones were 3 or more steps off, most of them slipped a place in a list typed apart from the names: tone beside the photo, a last look over, what counts as a starter |
| The same again | 764 of 768; 1 and 3 of the same | all; most measured too | 4 tones that far from the measured color, no slips. Starters who don't fit go on the bench (it left Robert Woods out) |
| A third time, with new tone colors | 762 of 768; 2 and 4 of the same | all, by eye with a measured swatch beside each | Nothing. Same tone as the game's for 60% (30% and 32% before), within one step 91%; 87 of 92 "lighter" players right (0 and 2 before) |
| Step 1 of 4 (eight teams), 2021 | 192 of 192 numbers | 186 opened, 6 minutes | Six photos a team at the very most: within one step 93% |
| Step 1 again, with that limit | 192 of 192 numbers | 31 opened, 2.5 minutes | Nothing. Within one step 89%, same tone 61% |

**The second run's tones looked fine and weren't:** 79 of the 84 players it called "light" are "lighter" in the game. The request gave the
two nearly the same photo color, and the game draws "light" brown. The colors now come from 329 headshots of players the game already
shades (`skin_photo_colours`), and the request says how big that first step is.

The whole-league rows were checked against nflverse's 2021 rosters and StatsCrew, and the tones against `tools/skin_from_portrait.py`. An
AI that can run code and download files did them (8 to 11 minutes); one that only chats will lean on memory more. nflverse is a trap for
older seasons: before 1999 most numbers are 0, and before about 2016 many headshot links are the same blank silhouette. The request says so.

The wording after the last single-team row (color, face uncovered) and the last row's fixes haven't had runs of their own. The photo-sorting prompt (`photos_text`) hasn't
been tried on an AI yet.

**Skin tones are the weak part.** From memory, an AI gets some plainly wrong. That's why the prompt for one team or one game asks for a photo of every player,
gives the tones' colors as they look in photos, and has the AI list everyone it didn't see clearly. Don't trim those lines.

## The whole league: in batches or all at once

ChatGPT hit its chat length limit on the whole league in one answer (2026-12-28), and the chat that picked it up stopped too. Claude
Sonnet 5.6 finished the same request in one go. So the page asks: **In batches** (the default) has the AI give eight teams an answer and
wait for "next"; **All at once** is the old way, with a warning. Either way the league request limits photos to the players an AI can't
picture, six a team at most. "Don't download in bulk" was too vague: the AI opened 186.

Not tried yet: ChatGPT with the batches, and the all-at-once request in its newest wording.
