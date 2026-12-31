# Playing New Blitz

This guide is for people who have never set up an emulator, and for anyone who wants NFL Blitz 2000 running well on a Mac. It covers the first launch, controllers, the TV, and the settings worth knowing. Building the apps yourself is covered in the README.

## What you need

- **A Mac with Apple Silicon** (M1 or later).
- **The app:**
  - **Classic Blitz** is the original 2000 game.
  - **Modern Blitz** has 32 teams and current rosters, on the same USA cartridge as Classic (v1.1, or v1.0 updated to it): load the ROM once and both are there (the launcher switches between them).
  - **Modern Blitz for the Team Extension** is a separate build that plays the Team Extension version of the game, or a community update built on it (such as Resurrection's Gold or Silver Edition). When you load a community update (or switch with **Change ROM** on the launcher), it asks whose rosters to play: **Blitz 2026** puts this app's current rosters on its art and uniforms, **Its Own** keeps its teams. Settings → Season → Rosters changes it later.
- **Your own copy of the game, as a ROM file.** The app doesn't include the game. You make a ROM from your own cartridge with a cartridge reader, a small USB device that copies the cartridge to a file. The app needs the USA cartridge, v1.1 or v1.0, and checks the file is exactly one of those. A v1.0 dump is updated to v1.1 as it goes in (the two are the same game with the code moved; the app carries a small patch of v1.1's code for it, no assets), and the app says so. Your own file isn't changed.

## First launch

1. **Open the app.** macOS may say it "can't be opened" because it isn't from the App Store. Open **System Settings → Privacy & Security**, scroll down, and click **Open Anyway** next to the app's name. You only do this once.
2. **Load ROM.** Choose your ROM file: .z64, .v64 and .n64 all work, and so does a .zip holding one. The app checks it and keeps its own copy, so you can move or delete the original afterwards. If it isn't the right file, the app says what's wrong with it (for example, that it isn't the USA cartridge, or that the file is damaged). A file passed by another launcher (`--import-rom`) that isn't taken says why on screen too, and the ROM the app already had stays. On a PS5, scan the code on the TV with your phone and choose the ROM there: the phone sends it to the PS5 over your own network, and setup goes on. (Or put it in `/data/blitzrecomp` with a file manager.) On a phone, you can also put the ROM in the app's folder (the Files app or a file manager) and open the app.
3. **Blitz Builder** asks three things, once:
   - **Which Blitz?** **New Blitz** (today's 32 teams, rosters and uniforms) or **Original 1999** (NFL Blitz 2000 exactly as it shipped). Change it later in Settings → Season → Game.
   - **Set it up for you?** **Recommended** plays straight away; **Customize** opens Settings on the house rules (Receiver Buttons, the play clock, realism and the rest are all off until you turn them on).
   - **Where do you want to play?** (on a computer) **Here**, or **Somewhere else**: a **PS5** (etaHEN running; type its address), an **iPhone** (connected or paired with Xcode on this Mac) or an **Android** device (USB debugging on, adb), sent with your ROM and your Season and Rules settings; or **N64 or Emulator** for a ROM with your setup built in (Export ROM). Devices need an app built with the device kits (`make device-kits app-modern`). The iPhone app isn't among them unless the Mac app was built with `DEVICE_KITS_IOS=1` (it's signed for one developer's team): otherwise build and install it with your own Xcode, `make ios-modern` then `tools/ios/install.sh modern` (set `BLITZ_IOS_TEAM` to your team id), and Blitz Builder says so when you pick iPhone.
4. From then on the app starts straight into the game, on a computer, a phone and the PS5 alike. **Settings → General → Main Menu** goes back to the launcher, and on a computer **Settings → General → Blitz Builder** asks again, say to make a ROM for an N64 (holding Shift as it opens shows the launcher too).

**Hints.** The first time you reach each part of the game (the menus, team select, play select, offense, defense), a small TIP card shows what to press, in your own controller's buttons. Each shows once and never blocks a button. **Settings → General → Hints** turns them off; **Show Hints Again** brings them back.

Settings and Controller Pak saves are kept in your Library folder (`~/Library/Application Support/BlitzRecompiled`, or `Blitz2026Recompiled` for Modern Blitz). To keep everything next to the app instead, for example on a USB stick, put an empty file named `portable.txt` beside it.

## Controllers

- **PlayStation controllers (DualSense, DualShock 4)** work over USB or Bluetooth. The Switch Pro Controller works too. Xbox controllers go through the same controller support, but haven't been tested yet. To pair over Bluetooth, put the controller in pairing mode, then add it in **System Settings → Bluetooth**.
  - DualSense: hold Create and PS until the light bar flashes.
  - Xbox: hold the pair button on top.
  - Switch Pro: hold the sync button on top.
- **Each controller becomes the next free player (1-4).** The light bar shows which player you are: blue 1, red 2, green 3, yellow 4. **Settings → Players** shows who is who: **Identify** buzzes a controller, **Swap** trades two players' places, and **Make Player 1** swaps a controller into player 1, who drives the game's menus.
- **Player 1 can also use the keyboard:** W A S D to move, Space to pass, Shift to jump, Q for turbo, Return for Start.
- **In the game's own screens, each player sees their own controller's buttons:** PlayStation, Xbox or Switch. Any other controller, or an empty spot, shows PlayStation. The play-select help shows each player's column in their own buttons, and Controller Setup shows the controller you're setting up. Menu footers follow whoever pressed a button last.
- **The app's menus (launcher, settings, prompts) follow player 1's controller** (PlayStation or Xbox letters). **Settings → Controls → Button Icons** can pick one style for everyone instead: Each Player's (the default), PS, Xbox, Switch or N64 (the game's original icons). To set one controller on its own, **Settings → Players → Buttons** on that player: Auto, PlayStation, Xbox or Switch (for a pad that says it's a Switch controller but has PlayStation buttons).
- **In the app's menus:** ✕ selects and ○ goes back (□ works too), L1 / R1 change tabs, and Create (Xbox: View) opens or closes settings. On a keyboard: Enter, Backspace, Page Up / Page Down and Esc.
- **Nintendo controllers use the button positions, not the letters:** on a Switch Pro the bottom button (B) passes and the left one (Y) tackles, as on every other controller. To go by the letters instead, remap in Settings → Controls.

Default buttons: pass/change player = Cross (A), jump/tackle = Square (X), turbo = L2 or R2. Remap them in **Settings → Controls**.

## Playing with friends

For a party: **Settings → Graphics → TV Mode** (full screen with a widescreen picture), **Settings → Players** for phone controllers (everyone scans the QR code), and **Rules → Quick Setup → Party** (infinite and faster turbo, late hits, a big football, field goal odds).

### Tournaments

**Settings → Teams**, under **BRACKET**, sets up a bracket for 2 to 8 people:
1. Under **Player Names**, type the names separated by commas (up to 9 letters each), e.g. `SAM, ALEX, JO, PAT`. Teams are picked before each game, so these are the people.
2. Choose **Each Round** (one game, or best of 3) and **Matchups** (random, or as typed: 1 v 2, 3 v 4, ...).
3. Press **Create Tournament**.
4. Close Settings, open **Tournament** from the game's main menu, and choose **PLAY**. The bracket is already there, with no name entry.

Party tournaments play the shortest quarters. The bracket is saved after every game (`tournament.bin` in the app folder) and comes back after a restart. **Show Standings** shows each player's record and points, and the champion. A tied game is played again.

## Phones as controllers

No controller for everyone? **Settings → Players → Phone Controllers → Turn on**. Phones on the same Wi-Fi scan the QR code shown there (or open the address under it), turn sideways, and join as the next free player: stick on the left half, Pass, Jump and Turbo on the right, Start at the top. Up to four phones. macOS may ask once whether the app may accept incoming connections: allow it. Turn it off when you're done, since anyone on the network can join while it's on.

- **The buttons are labelled for what's on screen:** menus, play select, and offense or defense during a play.
- **The ··· menu** at the top has save, load and the save slot, Redo Play, and **Be player 1**.
- **A phone keeps its player** if it locks or loses Wi-Fi for a moment (up to 10 seconds), and the app's notes ("Slot 1: state saved") show on it too.
- An open page updates itself after the app is updated.

## On a TV

- **Connect** with an HDMI cable, or mirror to an Apple TV with AirPlay (Control Center → Screen Mirroring).
- **Settings → Graphics → TV Mode** switches to full screen with a widescreen picture in one go.
- **Settings → Graphics → Screen Shape** picks the picture's shape and changes it at once: **4:3 (Original)** as on the
  N64, **16:9** like a TV (a wider phone or window shows thin bars at the sides), or **Full Screen** (the field drawn as
  wide as the screen), or **Auto** (the default): 4:3 on a screen or window that is nearly 4:3, Full Screen on anything wider. On a computer Auto
  follows the window as you resize it, and a shape you picked yourself stays picked. Hold the hotkey (**Select**) and press **L2** (or **D-pad down**), or press **F10**, to step through them.
  **Widescreen HUD** (where the score sits in 16:9 or Full Screen) is hidden in 4:3, where it changes nothing.
- **Without TV Mode,** **L3 + R3** (both sticks pressed in) toggles full screen from the controller, and **F11** does it from the keyboard.
- **Pair everyone's controllers first,** then hand them out. Settings → Players shows who is who.

## Settings worth knowing

| Where | Setting | What it does |
|---|---|---|
| Rules | Skip Intro Screens | Gets you to Start in a few seconds |
| Rules | Skip Rumble Pak Screen | Goes straight from controller select to team select |
| Controls | Player 1 Rumble | Player 1's controller rumbles on hits (default on) |
| Saves | Resume Interrupted Games (Experimental) | Off by default. Quitting mid-game asks whether to save the game, and after a crash the app offers to recover it; the next game between the same teams picks up from there |
| Rules | Choose CPU Opponent | Lets you pick who you play against in a 1-player game (the opponent list is marked 3, the other team's first player) |
| Rules | Uniform Picker | On by default. At team select, △ (Y on Xbox; UNIFORM on a phone) cycles your team's uniform: Home, Away, or back to the game's choice; the player re-dresses and a toast says which. While choosing your CPU opponent it picks theirs. The other team adapts so the two don't clash. In Season and Playoffs, team select only picks your team for the season: the uniforms are picked on the pre-game screen before each game |
| Rules | Team Select Bar (Modern Blitz) | On by default. A bar along the bottom of team select shows what its buttons do, in your own buttons (remapped ones too): **△ Change Uniform** (with the Uniform Picker on; not when you pick your Season or Playoffs team, as each game's pre-game screen has the uniforms), **○ Random Team** (your list, or the CPU's while you choose your opponent, jumps to a random team as if you'd scrolled there; you still pick it, and up / down go on from there) and, in a 1-player game against the CPU (Arcade, Tournament), **R1 Change Difficulty**: a small panel with **Team's** (the CPU team's own skill, the game's way), **Even** (the CPU plays at your team's skill, a fair fight) or a level from **3** (easiest) to **11**. The game's catch-up still works on top, and the choice lasts for the games from that team select (the next one starts at Team's); the bar then reads DIFFICULTY: EVEN (or TEAM'S, or the level). Not in Season (its own weekly skills) or Original 1999. On a phone, **RANDOM** and **DIFFICULTY** buttons sit under UNIFORM. With a keyboard these are the arrow keys (the C buttons): ← uniform, → random, ↓ difficulty |
| Rules | Receiver Buttons | Off by default (Blitz Builder's Customize can turn it on). When your quarterback has the ball, a button icon floats over each receiver (left to right △, R1, ○; Y, RB, B on Xbox) and follows him on his route. Press one to throw to that receiver. Before the snap, hold L2 (Turbo) to see the icons. On a phone, small ← ↓ → buttons wrap around A while your quarterback has the ball, and the icons show the same arrows. ✕ still passes the usual way, and the right stick still works as the C buttons. The icons stay hidden on defense and when the CPU is at quarterback. Off puts the C buttons back as they were. On two screens, DS Screens' Stylus has them on for player 1 whatever this says |
| Rules | Pick Your Crew (Modern Blitz) | On by default. After team select, pick who plays for your team: a QB, RB, WR and a FLEX from the skill players left, then **Pick Line** (three linemen), **Pick Defense** (three linemen, four behind them) and **Pick CPU** (their team the same way); ○ goes back a page, **Go Play** starts. Looks only: names, numbers, bodies and shades, not ratings. Picks are remembered per team (and per league); **This Week's** puts a page back to the Lineups setting's players. With a league pak (CFP, Pac-12, CFL) the picks come from the pak's own players, its other lineup's as the bench where it has one (**Pak Lineup** puts a page back); a row with no one else says NO ONE ELSE IN THIS PAK. In Season and Playoffs it isn't after team select (that picks your team for the season) but on the pre-game screen before each game |
| Team select | Pro Bowl (Modern Blitz) | At team select press the game's **R** (R2 on most pads; the tip card draws yours): it picks the hovered team's stadium with the Pro Bowl star as your logo (the QB steps away, and the list shows your team code) and moves on. On Choose Opponent, R again makes the CPU a Pro Bowl crew. After team select: your **team code** (three letters, the scoreboard's; the first time, R asks for one on the keyboard; **Type One…** changes it), **uniforms** (2026, 1999 or Random: each player in his own team's, one crew in colour and the other in white), and your crew from every team's starter at each spot (Offense, Line, Defense; **Shuffle** deals a page again). The CPU's crew is dealt at random each game; **Pick CPU** changes it. In the game: a VS card, the stars at play select, codes on the scoreboard, quarter banners and line scores |
| Everywhere | On-screen keyboard | Any text box (Settings → Teams → Player Names, a Pro Bowl team code): press ✕ / A on it with a controller for a QWERTY keyboard (Shift, Space, Delete, Done; ○ cancels). A keyboard still types straight in |
| Rules | Quick Setup | Original, Party or Tournament codes in one pick, plus any shared rules files (see below) |
| Rules | The Blitz codes | Big Heads, Tiny Players, Infinite Turbo, weather, stadium: on for every game, no code entry needed |
| Rules | Home Field | The home team plays on its real stadium's grass or turf, and a roofed stadium gets no rain or snow (on in Modern) |
| Rules | Play Clock | Normal (9 seconds in the 1st quarter, 5 after), 15 s or 20 s every quarter, when the game's Play Timer is on |
| Rules | Realism | NFL-style rules, each defaulting to the original game: **First Down** 30 / 20 / 10 yards, **Kickoff Touchback** at the 20 / 25 / 35, **Two-Point Try** from the 10 / the 2 / the 3, **Extra Points Can Miss** (about 94% good), **Overtime** up to 3 / one, then a tie. Fixed when a game starts; Season always plays Blitz's own rules|
| Rules | League Rules (Realism) | On by default; shown while a league pak with its own rules is the League (CFL 2026: **CFL Rules**). The pak's rules become the Realism options' values: **Downs** 4 / 3 (on the last down you can punt or kick, and coming up short turns the ball over), **Single** Off / 2026 CFL / Classic CFL (1 point for a kick that ends in the other team's end zone, "SINGLE" on screen, then they start at their 40), plus First Down, Two-Point Try (from the 3) and Extra Points Can Miss; an interception downed in your own end zone comes out to the 25. Change any of them afterwards: your changes are kept for that league. Off: Blitz's rules and your own Realism; on again starts over from the pak's. NFL 2026 and Original 1999 always play your own Realism (4 downs, no single). In the app only: an exported cart plays your own Realism |
| Rules | Smart CPU Opponent | The game's own Smart CPU code, on for every 1-player game: the CPU plays at its top skill. Tougher, not smarter |
| Rules | Smarter Play Calling | Off by default. The CPU kicks the field goal at the end of a half (13 seconds or less, in range), doesn't try field goals over 55 yards, fakes far less, and goes for two only from the 4th quarter on |
| Season | Tiebreakers | The original rules, or the NFL's |
| Teams | League (Modern Blitz) | ◀ **NFL 2026** ▶, or any league pak you've added (the CFL's, **Blitz: Pac-12** ...): one row with arrows, however many there are. The arrows only look (dimmed, "Press × to choose"); **×**, Enter or a tap on the name chooses, and leaving with one not chosen asks (**Restart to Switch** / **Keep**). A league pak plays Arcade and Tournament (get CFL 2026 and Pac-12 2026 in Add-Ons); Season, Advanced and the Play Editor are the NFL's and greyed out on the main menu. A pak added in Add-Ons is listed at once, and New Blitz asks **Play it now?** (on the launcher or in Settings, never over a game). During a game, a chosen league asks to restart (**Restart Now** / **Later**) |
| Teams | Rosters (Modern Blitz, NFL 2026) | Auto, Blitz 2026, or the ROM's own. Hidden while League is a league pak |
| Teams | Lineups (Modern Blitz, NFL 2026) | **Current (Week N)** (default): the freshest lineup New Blitz has, injuries and all, labelled with its week; new lineups download when the app starts. In an Advanced season each week plays that NFL week's lineup. **All Starters (Healthy)**: every team at its best. **Custom**: the current lineup with the players you made in the Roster Editor in it (see "Custom Rosters" below). Takes effect from the next game. Hidden while League is a league pak |
| Teams | CPU Skill (Modern Blitz, NFL 2026) | How hard each NFL team plays when the computer has it, a hidden level from 3 (easiest) to 11 (hardest). **2026 (Live)** (default): from this season's standings (win rate and point margin; the best club 11, the worst 4), updated daily with the rosters; until something has downloaded, 1999's levels stay. **1999**: the levels the original game shipped with. Takes effect from the next team select. League paks keep their own levels, and Original 1999 always uses 1999's. Hidden while League is a league pak |
| Teams | Season Mode (Modern Blitz) | Standard or Advanced (all 32 teams, the real 2026 schedule and 7-team playoffs). Starting a new season asks **Standard or Advanced season?**, starting from this setting and saving the answer to it; the other one restarts the game into it |
| Teams | Roster Editor (Modern Blitz) | **Open** serves a page on this computer only and opens it in your browser. On a phone it copies the link and opens your browser two seconds later; tap the card to stay in the game and use the link on another device on your Wi-Fi. A console shows the address to open on another device. **Current** and **All Starters**: every team's slots, and anyone on its roster to put there. **Custom**: your own players (see "Custom Rosters" below). Nothing changes until **Lock In**, which saves and closes the editor; your players take the field from the next game, in every mode |
| Export | Kind of ROM | The launcher's Export ROM screen offers the same. **Lite: Arcade**: all 32 teams and every uniform, the game's own Season and Tournament, any N64 or emulator. **Lite: Season**: the 2026 season (8 divisions, 18 weeks) with each team's 2026 home and away, on any N64. **Full** (default): every uniform and the 2026 season, which needs an Expansion Pak on a real N64. **Custom**: changing any option below (32 Teams, 2026 Season, Every Uniform, the extras) makes it Custom. The Lites leave Choose CPU Opponent off. Classic has **Classic** and Custom. The file name says which kind it is |
| Export | League paks | With a league pak chosen (Settings → Teams → League), Export ROM makes a cartridge for that league, Arcade and Tournament only |
| Export | Rosters (Modern) | **Current**: this week's lineups. **2026 Season**: every team at full strength. **Custom**: this week's with your Roster Editor crews, and your custom players while Lineups is set to Custom (picking it on the Export screen opens the Roster Editor) |
| Export | Export ROM | Saves a cart-ready .z64 to Downloads (Android: Downloads → New Blitz, from Add-Ons → **N64 or Emulator**), a new file each time (the date and time in its name, so an emulator holding the last one open doesn't matter; an emulator keeps saves per file name, so a new export starts fresh saves), for a real N64 or a flash cart. It always carries your rosters (Roster Editor crews included), skin shades, art and the 2026 home and away uniforms. Optional, each from your current settings: **Uniform Picker** (Modern; C-left at team select steps through the team's sets), **Skip Rumble Pak Screen** (on by default), **Choose CPU Opponent** (in a 1-player game the other side's list opens for you once you've picked, under CHOOSE OPPONENT), **Play Clock**, **Blitz Codes**, **Home Field** and **Realism** (on a cart, Season too). When it's done it lists what went in |
| Export | No graphics (computers) | When a computer's graphics can't run New Blitz ("Unable to initialize Vulkan"), it offers **Make a ROM** instead: your ROM file if none is stored yet, then **Lite: Arcade**, **Lite: Season** or **Full**, saved to Downloads with your settings, no window. The same from a command line: `NewBlitz --export-rom arcade` (or `season`, `full`, `ask`), adding `--import-rom <file>` the first time |
| Export | Software graphics (Windows) | The same box on Windows also offers **Try Software Graphics**: the game is drawn by the computer's processor instead (slower: the original resolution, no anti-aliasing). It downloads a 21 MB file once into the app folder's `lavapipe` folder and starts again; later launches still try the graphics card first and use software graphics only when it fails |

The ↻ button at the top of Settings (Restart) starts the game over from its title screen, the way an N64's reset button
does, and takes up settings that say they wait for the next start (Game, League, Rosters, Season Mode, a new roster pak,
a restored Controller Pak). Changing Game, League, Rosters or Season Mode during a game asks to restart right away
(**Restart**, or **Cancel** to put it back); while anything still waits for a restart, the ↻ button shows a dot. On a phone it happens inside the app in a moment: no closing, no trip to the home screen. On a computer
New Blitz relaunches itself. A game you haven't saved is lost either way. On Android, after changing Potato Mode, Swap
Screens or the two-screen Potato settings, Restart starts the whole app again instead, as those are set when it opens.
**Settings → General → Main Menu** stops the game the same way and goes straight to the launcher, on a phone too (it no longer closes the app). The PS5 has no Restart yet: close
the game and open it again.

### Custom Rosters

Put your own players on any of the 32 NFL teams: friends, a classic team, a trade, all cats.

1. **Settings → Teams → Roster Editor → Open**. It opens on **Custom**.
2. Pick a team and a slot. Give the player a **name** (15 characters at most, 12 looks best; letters, spaces, periods,
   apostrophes and hyphens), a **number** (0 to 99), a **skin tone** and, if you like, a **picture**. **Or copy any NFL player**
   fills those in from another team. Slots you leave alone go on following the weekly lineup.
3. **Lock In.** Your players take the field from the next game, in Arcade, Tournament, Season and Pro Bowl.

Each team also has a bench: five on offense (a quarterback, a running back, two receivers, a lineman) and four on defense (a lineman,
a linebacker, two defensive backs). Open **Offensive Bench** or **Defensive Bench** on the team's page. They don't play by themselves;
**Pick Your Crew** offers them before a game. Once a team has a backup of yours at a position, this year's backups there are no
longer offered, and a team with 15 starters of yours offers only your players.

**Settings → Teams → Lineups** switches between Current, All Starters and Custom at any time. Your roster stays saved when you
switch away. Pick Your Crew remembers its picks for Custom apart from the others.

Pictures show in Pick Your Crew and on the Pro Bowl screen, not on the field. The announcer doesn't say custom names. Players have
no ratings in this game, so a custom player changes how a team looks, not how it plays. Custom Rosters aren't part of Cloud Sync:
use **Share Rosters** to move them to another device.

**Make a Whole Pack with AI**, above the teams, is the quickest way to a league of your own: all 32 teams, starters and benches, from
one season, from each team's whole history, or from an idea of yours. **Make This Team with AI** does one team, or both teams from
one game. Fill in the year, team or game, change the wording if you like, and press one of the two buttons:

- **Copy for a Chat** (ChatGPT, Claude, Gemini): paste it into the chat. When it's done, paste the whole answer back, or press **Open
  a File Instead** if it made a file. For a whole league, choose **In batches** (eight
  teams an answer: say "next" until you have all 32) or **All at once**. Some AIs manage a league in one go; others keep digging until the
  chat runs out, and then it's all gone. An AI that makes files puts every team so far in its newest one; otherwise paste the parts, together or one at
  a time. If the chat stops for good, use what you have, press **Copy a request for those teams**, and paste that into a new chat. The editor lists anything that's wrong, or every change, before you accept it. Turn on the chat's web search if it has a switch, and
  read what it says to double-check: AIs do get numbers wrong.
- **Copy for This Computer** (Claude Code, Codex): it reads the editor's notes at `http://127.0.0.1:8780/ai` and fills in the roster
  itself while you watch. Only you can Lock In.

**Skin tones matter.** Real players should look like themselves, and nobody should be misrepresented, their race and culture
included. The requests ask the AI to find a publicly available photo of each player, match the tone to it, and list the ones it
couldn't see. Look those up yourself and set them in the editor before you Lock In, or before you share the roster.

**Pictures** are left out unless you ask. Ask an AI on your computer and it finds publicly available photos and puts them in; a chat
that can make files gives you a zip, and one that can't gives you links. They're for your own copy of the game: a roster file you
share has its pictures inside, so take out any you shouldn't pass on.

**Many photos at once:** **Add Photos** takes a zip with a folder for each team, by its code, and a photo for each slot:

```
photos.zip
  BUF/QB.jpg
  BUF/WR1.jpg
  KC/K.png
  roster.json     (optional: the players themselves)
```

The window lists the team codes. JPEG and PNG always work; loose photos do too, named `BUF-QB.jpg`. Each is cropped to a head and
shoulders shape, keeping the top. You see every photo beside the player it goes on before you accept them. A photo for a slot you
haven't changed makes this week's player there your own, with that photo.

An AI can do the sorting, or the finding: **Add Photos** has a request to copy for that. A chat that makes files names your photos and
gives you the zip; an AI on your computer puts them in itself.

**Anything Else** takes a request of your own ("the dog kicks") and sends the players there now along with it.

**Share Rosters** saves your custom roster as one file with its pictures inside, and opens a friend's. The format is described in
[packs/README.md](../packs/README.md).

**Add-Ons.** Paks installed from Add-Ons (the 2026 Season, the league paks) update themselves when the app starts while **Settings → Teams → Keep Rosters and Uniforms Up to Date** is on (the default; on mobile data, big downloads wait for Wi-Fi). **Check**, top right, looks for new paks now ("Up to date." when there's nothing). Paks you added yourself with Add… are never replaced behind your back, and a pak you remove stays removed until you press **Get**. **Open Folder** works on phones: the Files app on an iPhone (On My iPhone → New Blitz), and on Android the Files app at New Blitz's folder (also listed in file pickers as "New Blitz"). The 2026 Season pak's NFL uniforms were redone in 1.0.6 (all 32 teams, 116 sets), and reach every version.

**Reset Data** clears New Blitz's folder, so the whole app starts again: a computer and an Android device restart it by
themselves; an iPhone or iPad closes and says so (open it again to begin the first run).

## Sharing your rules

Rules → **Save Setup to File** saves the current codes as a file in the app folder's `rules` folder and opens the folder. Rename the file (that becomes its name in Quick Setup) and send it to a friend; they drop it in their own `rules` folder (in Modern Blitz, launcher → Custom Content opens the app folder) and it appears in Quick Setup at the next start.

## Screenshots and clips

- **F12** (or a controller's capture button: Xbox Share, Switch Capture, the DualSense mic button) saves a screenshot of the game's own picture (no menus or messages over it).
- **Shift+F12** starts recording a clip, and pressing it again stops it.

Both go to **Pictures → New Blitz**. The first time, macOS asks to allow screen recording for the app.

On a controller the **hotkey + ×** (Select held, then ×) does the same. On an iPhone or iPad screenshots land in Photos and in Files (New Blitz → Screenshots); on Android in **Pictures →
New Blitz**, where the gallery finds them (on two screens, just the game's); on a PS5 in the data folder's Screenshots. Saved replays go with them on Android. Settings → Media counts them and opens their folder. A tap of **Select** opens the menu (it opens as you let go, and only if nothing else was pressed meanwhile), and so does **Select + Start**, a DualSense's touchpad press, and a press of the
device's own **Back** (an RG DS's side button, or the back gesture). Holding Back quits: after 2 seconds a note says to hold 3
more, and at 5 the app closes, without asking to save. On GammaOS, though, the system takes a long Back itself: about half a
second in, it closes the app and goes back to its menu, before the app hears of it.

## Save states (experimental)

- **F5** (or on a controller, hold the hotkey, **Select**, and press **R1**) saves the game exactly as it is, mid-play included (only a press made after the hotkey is down counts, so holding turbo and then pressing it does nothing; the same on an RG DS, whose L1/R1 are shoulder keys). **F7** (or **hotkey + L1**) loads it back, in this session or after quitting and reopening the app. A small note at the bottom right of the screen says "Slot 1: state saved" or "Slot 1: state loaded" and fades after a moment.
- **Quitting during a game** (Cmd+Q, the window's close button or Settings → Quit) asks once, **Quit Blitz?**, so a window closed by accident doesn't end a game. **Quit** saves the game as it is and closes the app (**Keep Playing** goes back to it). The next time the app opens, a note at the bottom right (at the top on a phone) says **Pick up your last game?** with the score: press **△** (Y on Xbox, X on Switch; the button the note shows), or click or tap the note, and you're straight back in. Leave it and it goes after about 12 seconds, or as soon as you press **□** or **Start** or pick something in the menus. It's offered once, on the first start after quitting: a game you don't pick up then isn't offered again (the file stays in `savestates` as `quit.declined.state`). This saved game is separate from the three slots and is used up when you resume it. If the game can't be saved at that moment, the app says so and offers **Quit Anyway** (the game is lost) or **Keep Playing**.
- **The hotkey's other buttons:** **□ / ○** (or **D-pad left / right**) pick the slot, **△** (or **D-pad up**) is Redo Play,
  **×** taps a screenshot (hold it 2 s for Creator Mode), **L2** (or **D-pad down**, or **F10**) steps the Screen Shape (Auto, 4:3, 16:9, Full Screen), and on
  two screens **R2** steps their modes (anywhere else a note says it's for two screens). While it's held the game gets none of these.
- **On a PS5 the touchpad is Select:** press it in and hold it for the hotkey, tap it for Settings. (The PS5 keeps the Create button for itself.)
- **Creator Mode with a controller** (PS5, Mac, Windows): hold the **hotkey + ×** for 2 seconds to turn it on. A bar shows the controls for a
  few seconds, then only "Ready". Hold **R3** to see them again and use them: **D-pad up** records, then pauses and resumes; **down** stops and
  saves; **left**, pressed twice, throws the clip away; **right** hides the timer. **Hotkey + a flick of the right stick** moves the bar to a
  corner, or the middle of the top or bottom. Hold the hotkey + × again to turn it off, which saves a clip that's still being recorded. The bar and menus are never in the clip.
- **Record Reminder** (Settings → Media, off by default): with no clip being recorded, the game waits before the matchup screen and asks
  **Record this game?** Say yes and the clip runs from there to the final stats, then saves by itself. Stop it or throw it away yourself and
  the rest of that game isn't recorded. Leave the app on a phone and the clip is saved; when you come back and unpause, the rest of the
  game is a second clip. A game is about half a GB at 1080p (HEVC).
- **Your clips** are in **Settings → Media → Clips**, each with a picture, the score, the date, its length and its size. **△** (Delete on a
  keyboard) deletes the one you're on, after asking. On a PS5 the same screen shows a QR code: scan it with a phone on the same network, or
  type the address into a computer's browser, to download them. A downloaded clip is marked **Sent**, and **Delete Sent Clips** clears those off the console.
- **Changing the hotkey:** Settings → Controls → **Hotkey** is **Select** (the default; **Touchpad** on a PS5), **R3** or **L3** (press that stick in). With R3 or L3 the same
  combos apply, a tap of the stick opens nothing, and **Select** alone is still the menu button.
- **L1 is a second turbo** (the game's turbo, Z, is on the left trigger): either one works. With the hotkey held, L1 means Load and the game sees no turbo.
- There are three slots, and a fourth, **Auto**, which the app fills itself when it goes to the background in the middle of a
  game (a clamshell closed, another app opened on a phone). **F6** (**Shift+F6** goes back, or **hotkey + ○ / □**) picks one, and the note shows whether it's empty or when it was saved. Saving replaces what's in the current slot. Settings → Saves → Save State Buttons turns the controller buttons off.
- A state only loads in the same version of the app that saved it. After an update, save a new one.
- Loading puts everything the game keeps in memory back as it was, including its copy of your records and season. If the game saves to the Controller Pak after you load an old state, it saves that older copy. A 2026 Season you saved stays on the pak whatever the game writes, unless you save over that slot yourself, and Controller Pak Backups (below) has the pak from before any write.
- At a few moments a state can't be taken, for example while the game is talking to the Controller Pak. The app waits up to ten seconds, then says so in a note.

## Redo Play (experimental)

Botched a kickoff, or want a do-over at a party? Hold the hotkey (**Select**) and press **△** or **D-pad up** (or **F8**) to run the last play again.

- During a play, or while its result is on screen, it goes back to that play's play select.
- At play select it goes back one play more, and each press goes back another, up to 8 plays. Potato Mode keeps the last play only, and the menus have no step-back there: their snapshots are too much for a 1 GB handheld.
- Everything rewinds with it: score, clock, down and the stats.
- Each new game starts fresh. Settings → Rules → Redo Play turns it off.
- **In the menus before a game** it goes back a step instead: picked the wrong team, or Arcade when you meant Season?
  Each press undoes one confirm (✕), back to the main menu if need be, with the cursor where it was. On a phone it's
  the UNDO button at the top right. The game's own □ BACK still works where it did, and at team select (where the game took □ as a pick) □ goes back a step too.

## Controller Pak backups

New Blitz keeps a dated copy of your Controller Pak (your seasons and records) each time it changes, and each time the
app opens: the last 20 changes, plus one a day for the last two weeks. They're in `pak_history`, next to the pak in
`saves`.

To put one back: Settings → Saves → **Backups**. Each copy shows when it was made and what it holds,
for example **Nov 26, 1:53 PM · LAR, week 6** for a 2026 Season, newest first (**Older** pages back). Pick one, then
**Restore**. The pak you have now is kept as a copy first, so you can go back to it the same way. From the main menu
it's done at once; during a game New Blitz restarts to do it (in place on a phone; a PS5 closes: open it again).

## Your saves on every device

**Settings → Saves → Cloud Sync:** turn it on, then on your other device choose **Join** and type the 6-digit number the first one shows (it works once, for 2 minutes). Your Controller Pak and season saves go up after each save and come down when New Blitz starts; save states don't sync. They're encrypted before they leave the device, and there's no account. If a save doesn't carry on from yours, New Blitz shows both and asks, and whatever is replaced goes to **Backups** first. **Cloud Save Slots** keep three separate sets under one code. **Sync Now** does it at once.

Without the cloud: **Sync over Wi-Fi** sends your saves to another device on the same network, and **Export / Import Save File** (Settings → Saves) makes a file you move yourself. On a PS5, Cloud Sync is the way.

## If something goes wrong

- **A season or your records are gone from Load:** Settings → Saves → **Backups** (above) has the pak as
  it was before.
- **The app closed by itself:** Settings → General → **Save Logs** zips `blitz.log` (what happened), the run before's, any crash reports and your settings into one file: in Downloads on a computer, in the app's folder on a phone (the Files app), in `/data/blitzrecomp` on the PS5. Please send it along with what you were doing.
- **Something looks wrong on screen (flicker, garbage, a frozen picture):** press **Ctrl+Shift+F12** while it's happening. It saves three frames and a memory snapshot in the app folder's `dumps` folder; send them with `blitz.log`.
- **No sound:** check Settings → Sound. The app also picks up a new output device (for example headphones) by itself.
- **A controller doesn't respond:** check Settings → Players. If it shows there but nothing happens, press Identify to find which player it is.
