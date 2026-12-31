# Changelog

## 1.1.8

The PS5 release: put your ROM on with your phone, record whole games, and take the clips with you. New Blitz runs on a jailbroken PS5.

**On a PS5**

- **Add your ROM from your phone.** Scan the QR code on the TV and pick the file. Setup goes on by itself: no FTP and no USB stick.
  Your phone and the PS5 have to be on the same network.
- **Creator Mode (beta).** Record a clip or a whole game at 1080p or 4K. It's written to the drive as you play, so if the game
  closes you keep everything but the last couple of seconds.
- **Get your clips off the PS5.** Open **Settings → Media → Clips** and scan the QR code with your phone. Clips you've downloaded are
  marked Sent, and one button clears them off the console.
- **The touchpad is Select.** Tap it for Settings, hold it for the shortcuts.

**Everywhere**

- **Record Reminder.** Turn it on in **Settings → Media** and New Blitz asks before each game if you want to record it. Say yes and the
  clip runs from the matchup screen to the final stats, then saves by itself. Off until you turn it on.
- **Record with a controller** on a PS5, Mac or Windows. Hold **Select + ×** for 2 seconds (the touchpad + × on a PS5) to turn Creator
  Mode on, and again to turn it off. While it's on, hold **R3**: D-pad up records and pauses, down saves, left throws the clip away,
  right hides the timer. **Select + a flick of the right stick** moves the bar.
- **On a phone, hold ☰ for 2 seconds** for Creator Mode. It was 3.
- **A new Clips screen.** Each clip has a picture, the score, the date, its length and its size, and you can delete it right there.
- **Creator Mode tells you when something's wrong.** Out of space, or no picture coming in: it says so right away, not after the game.
- **First downs say how far.** With On Air on, the card reads "14 YARD FIRST DOWN".

## 1.1.7

Custom Rosters, made in the Roster Editor (the Roster Room until now).

- **Custom Rosters.** Put your own players on any of the 32 NFL teams: a name, number, skin tone and picture for any of a team's
  15 starters. Open **Settings → Teams → Roster Editor**, and press **Lock In** when you're done. They play in
  Arcade, Tournament, Season and Pro Bowl, they're in Pick Your Crew, and they can go into an exported ROM.
- **Flip it on and off.** **Settings → Teams → Lineups** has a third choice, **Custom**, beside Current and All Starters. Your
  roster stays saved when you switch away, and slots you didn't touch keep following the weekly lineup.
- **Fill the bench too.** Nine backups for each team, offered in Pick Your Crew. A 1994 team with a bench of its own doesn't have
  this year's backups on it.
- **Make a whole pack with AI.** All 32 teams at once, starters and benches: any season, every team's all-time best, or an idea of
  your own. Copy the request into ChatGPT, Claude or any other chat, then paste the answer back or open the file it made. The editor
  checks it and shows every change before anything is saved. One team, or both teams from one game, work the same way.
  For the whole league, choose **In batches** (eight teams an answer, so a chat that dies keeps what it gave you) or **All at once**
  (quicker when it works, but some AIs run out of time). An AI that runs on your computer, such as Claude Code or Codex, can fill it in for you.
- **Add photos in one go.** Zip them up with a folder for each team and a photo named for each slot (`BUF/QB.jpg`), and the editor
  puts each on the right player.
- **Share them.** Save your custom roster as one file, pictures included, and open a friend's.
- **On a phone, the Roster Editor opens in your browser.** **Open** copies the link and goes there two seconds later. Tap the card to
  stay in the game instead, and open the link on any device on your Wi-Fi.
- **Clicking a card on a Mac with a Retina screen works**, such as "Pick up your last game?".
- **The Roster Editor only answers its own page** and programs on your device. Other web sites can't reach it.
- **Settings → Export → Rosters does what it says.** Every exported ROM had the app's own lineup and crews, whatever you chose
  there. Now Current is this week's lineups, 2026 Season is every team at full strength, and Custom has your crews and your
  custom players.
- **A new Lineups choice shows at the next team select,** without playing a game first.
- **Leave a game and it's there when you come back.** On a phone or handheld, switching to another app has long paused your game and
  saved it to the Auto slot. Now, if your phone closes New Blitz while you're away, the next start goes straight back to that
  game. The save has a place of its own, so nothing you do in the four slots touches it. A game you quit stays quit.
- **On a phone, TURBO is above PASS,** within a thumb's reach and off the receivers' routes. The network's logo sits just under the
  small buttons at the top right.

- **Long field goals miss like field goals.** From 58 yards and out, a miss could fly off sideways, sometimes clear out of the
  stadium. It was in the original game. A bad one still misses badly, by up to about 12 yards. Original 1999 plays as it shipped.
- **Smaller downloads with only our own art in them.** The Windows, Linux, Android and iPhone packages had been carrying season
  pictures that belong to the season download.

## 1.1.6

A fix release after the holidays: Instant Replay on Android, a lighter game everywhere, and score bugs in Creator Mode clips.

- **Creator Mode clips have the score bug in them.** With one picked in Settings → Graphics → On Air, a clip has the
  whole of it: the score, the results that come up over it, the turbo meters and, with Network Logos on, the network's
  mark in the corner. It's laid out for the clip's own shape, at full size, without making room for touch buttons. With
  On Air off, and in clips of both screens, it's the game's own score as before.
- **Much lighter to run.** On a Mac, the same play takes about half the processor work and less than half the energy it did, with less
  graphics work too. Phones and handhelds should run cooler and longer on a charge. How it was measured, and what each change
  does, is in docs/PERFORMANCE.md.
- **Android: the picture finds its own best again.** On a device that couldn't keep up, the game made the picture simpler and
  left it that way for good. After this update it measures again, and once a session has run smoothly the next one tries a
  step sharper. If that's too slow it goes back and leaves it. It never gets sharper in the middle of a game.
- **Android: Instant Replay no longer freezes the game.** Pressing a button while a replay was up could lock New Blitz for good
  ("New Blitz isn't responding").
- **Android: steadier motion.** The game now keeps to the phone's or tablet's fast processor cores. On a budget tablet, uneven
  frames during plays went from about 1 in 7 to about 1 in 45.
- **Android: smoother starts.** Graphics the game has prepared once are kept for the next launch, and new textures hold up the
  picture less.
- **Less graphics memory on wide screens:** the field is no longer drawn far wider than the screen can show.
- **Onside Assist no longer listens for × and □ together.** It was too easy to press by accident and get an onside kick
  you didn't want. **Up and all three buttons** still calls one any time between your score and the kickoff, and phones
  keep the **ONSIDE** button (tap again to cancel).
- **A touchback shows once with a score bug on,** on the bug's card. The game's own box came up as well.
- **The dark line along the bottom of the picture is gone,** on every screen and in clips. It was the last row of the
  game's own picture, which it never draws.

## 1.1.5

The Christmas Eve update: TV-style score bugs, and five companion screens for two-screen handhelds. It was put together
quickly for the holiday, so expect a few rough edges (the ones we know are below), and please tell us what you find.

### On Air: TV-style score bugs

- **Nineteen score bugs in place of the game's own score**, with the teams' logos and colours, the clock and the
  down. The turbo meters move to the top corners. Pick one in **Settings → Graphics → On Air**; it's Off until you do.
  **Christmas Classic** has trees, presents and lights.
- **Arcade** sits at the top left, where the game's own score is, with its turbo meters at the bottom.
- **Network Logos** (off by default): each score bug takes the name and logo of the broadcast it's modeled on. Just for
  fun: New Blitz has no connection to any network.
- **See it before you pick it:** a strip of field slides up under the setting with the real score bug on it, and changes
  as you step through the styles. Off shows the game's own.
- **Change it any time**, even in the middle of a play.
- **Results show on the bug:** 12 YARD PASS, INCOMPLETE, FIRST DOWN, INTERCEPTION and the rest come up on a card above
  it, in place of the game's own pop-ups. TOUCHDOWN! still gets its big moment.
- All but Arcade sit at the bottom middle, as on TV, on every device. With a phone's touch buttons up they fit between the stick and
  JUMP, and the small ▶ moves up beside ☰. They keep one size all game, kicks included: the kick meter goes above.
  **On Air Camera** (on by default; it only shows while a score bug is at the bottom) looks down a little further, so the play
  stands above it.
- **By touch or mouse** the preview has big arrows, and each tap sets that score bug at once. League's "Press × to choose"
  reads "Tap to choose" there.
- Creator Mode clips keep the game's own score. Original 1999 is untouched.

### Two screens: five companion screens

- **Scoreboard, Broadcast, Chains, All 14 and Game Flow** replace the earlier companion screen: the next down in big
  type, team stats, the chains, all fourteen players and the whole last play drawn out, or the chance to win through the
  game.
- **R2 at play select** steps through the five. **Select + R2** steps through the three screen modes (Both Screens,
  Companion, Stylus) at any time.
- **One scoreboard across the top of all five,** with both logos, and the same four buttons along the bottom: REPLAY,
  SETTINGS, SCREENS and STYLE.
- Each game's plays are kept with your save states, so the companion screen is right after you load one.

### Fixes

- **The VS screen names the stadium and field you'll play on.** With a Stadium or Field picked in Settings → Rules (or Home
  Field on), it could name another one, such as DAY STADIUM before a night game.

### Known rough edges

- The flames on a turbo meter don't show while a score bug is on.
- Players at the very bottom of the screen can pass behind a score bug, and on kicks the numbered arrows there can be
  partly hidden.
- Neither score shows for a moment at the start of a game while the score bug loads.
- On the companion screen, NEXT SNAP: KICKOFF stays up while the kick is in the air, All 14 shows only where a kickoff
  ended, and the screen is black during Instant Replay.
- Chains stands in for All 14 in the Both Screens and Stylus modes, and on handhelds that use the low-power two-screen
  profile (those keep the earlier companion screen, Classic, as a sixth choice).
- **Linux with an AMD graphics card (Steam Deck included):** the game can still stop with a "device lost" graphics
  error. We haven't found the cause yet; if it happens to you, please send us a log.

## 1.1.1

A fix release: a start-up crash with Cloud Sync, and game controllers on iPad.

- **New Blitz no longer crashes at start when Cloud Sync has a question for you.** When this device's saves and the
  cloud's had both changed, the "which saves do you want?" screen could open before the app's menus had finished
  loading, and on a fast PC the app closed at every start. Cloud Sync's screens now wait for the menus.
- **Game controllers on iPad:** the D-pad, stick and buttons no longer also act as arrow keys (iPadOS 26 sent each
  press twice, so the D-pad opened the Difficulty menu and other C-button screens).
- **The button that closes Settings no longer also presses in the game behind it.** A button still held as Settings
  closes is kept from the game until it's let go (□ to close Settings could pick a team at team select).

## 1.1.0

Playoffs: a league pak can bring a bracket, and New Blitz plays it as a season. First up, the CFP 2026 Challenge, with
college overtime. And Co-op Season: a friend joins your team for the whole season.

### New since the 1.1.0 beta

- **Co-op Season:** a friend can join your team in Season, as in Arcade, two players at most (the CPU's side stays
  closed). Turn on **Settings → Season → Co-op Season** (off by default). With a second controller connected, the
  game's own Controller Select comes up before each Season game: push your controller to the left, and player 2
  pushes theirs to the left too, or leaves it in the middle to watch. During a game, player 2 can also press START to
  join in, like Arcade, and if player 2's controller is turned off or disconnects, they drop out at the next whistle and
  the CPU takes their man back (START joins them again). Carts get the same from **Settings → Export → Co-op Season**
  (off by default). Thanks to velvetkayak4821 for finding the game's season co-op switch and proving it on a real N64.
- **Joining mid-game says when you're in:** "Player 2 is in: you'll get your player from the next play" (your man
  arrives when the next play lines up), in Co-op Season and Arcade.
- **If player 1's controller disconnects during a game, the game stops** with a notice until it's reconnected, or until
  you pick another player 1 in **Settings → Players** (Make Player 1).
- **The PS, Xbox and Home buttons no longer open Settings** (holding PS to turn a DualSense off opened it). Settings
  opens from Create / Select (a tap), Select + Start, or the DualSense touchpad.
- **College overtime.** Settings → Rules → Realism → Overtime has a third choice, **College** (today's NCAA rules): no
  clock and no kickoff; each team gets one possession from the other's 25, the order flips each period, and the second
  team knows what it needs. From the second overtime a touchdown must go for two; from the third, each overtime is one
  two-point play each from the 3. A toast says who has the ball and what they need. In this app only (an exported cart
  plays Blitz's overtime).
- **The CFP 2026 Challenge plays college overtime** (its pak's new rule, `"overtime": "college"`; pak 2026.12.11.1).
  In Playoffs the league's overtime applies (League Rules on); the rest of your Realism stays as shipped there.
- **Playoff games never end tied.** Whatever the overtime setting, a Playoffs game keeps playing overtimes until someone
  wins. Simulated bracket games that end level play overtime too, instead of the home side getting the extra point.
- **CPU-vs-CPU games kick the extra point.** A playoff game you Watch went for two after every touchdown; now the CPU
  kicks or goes for two by the same rules as against a human.
- **The playoff champion screen shows for every finished final**, not only the first one in a run.
- **"NFL Blitz 2000" in the game's own words now reads "New Blitz 2027"** (the season-end cards, the rating screens and
  the exported playoff cart's words), in every League; Original 1999 keeps the cartridge's text.
- **The attract demo skips the PLAYERS INC / nflplayers.com screen when a league pak is the League.**
- **"No 2026 Season for now: this build has no New Blitz server" can't happen in a downloaded build any more.** The
  season server's address was only in a small file beside the app; a copy without it couldn't reach the server. The
  address is now built into the app too.
- **RecompLauncher's setup step:** the launcher can hand New Blitz your cartridge when it installs the game.
- League paks: `"rules": {"overtime": "college" | "blitz" | "one"}`; a pak using it needs 1.1.0 or later.

### Playoffs (from the beta)

- **Playoffs mode for league paks.** With a pak that has a bracket (the CFP 2026 Challenge's 12 teams), Season on the
  main menu reads **PLAYOFFS**: pick your team and play through the bracket round by round, with the game's own Season
  screens (schedule, results, seeds where the standings were, the round's name on the VS screen). The other games of
  each round are simulated; the top seeds' byes, elimination (the rest of the bracket is played out at once) and the
  final are all there. **PLAY GAME** plays your next game; **LOAD PLAYOFF** and **SAVE PLAYOFF** keep several
  playoffs at once, and Save Sync and Cloud Sync carry them as "Playoffs (CFP 2026)". The NFL (no pak) keeps its
  Season as before.
- **View Bracket:** the whole bracket on one screen, phone to TV, no scrolling: every round side by side with seeds,
  names, scores and the byes, your team highlighted. Open it from **View Bracket** on the playoffs menu.
- **A champion screen** when the bracket is decided, whoever wins it: the champion's colours and logo, the final score,
  the road to the title round by round, and how far your team got. **Share** sends a picture of it through the phone's
  share sheet; on a computer, **Save Image** puts it in the Screenshots folder. **View Bracket** from there too.
- **Before each playoff game, a pre-game screen** as in Season: both teams with their seeds and the round, a uniform
  for each team (home, away or one of the pak's alternates), and **Pick Your Crew**.
- **Picking your Season or Playoffs team is just that:** no uniform picker and no Pick Your Crew at that team select
  (you play as that team all season). Both are on the pre-game screen before each game, as before. Random Team stays.
- **Pick Your Crew with league paks:** the CFP 2026 Challenge, Pac-12 and CFL paks pick from their own players,
  including a pak's bench (the CFP pak has one: the players behind each team's starters). Each league keeps its own
  picks.
- **Pick Your Crew shows real player photos with the league paks too.** The CFP 2026 Challenge and the Pac-12 cards show
  each player's headshot (loaded from ESPN as with the NFL, kept on the device, a few players without one keep their
  Blitz portraits), and the CFL keeps Blitz portraits. They come with the paks' next versions and follow the same
  server switch as the NFL's photos.
- **VS helmets follow the uniform worn:** with a league pak's alternates, the VS screen shows the helmet of the set each
  team wears.
- **Playoffs on carts:** a Lite: Season or Full ROM made from a pak with a bracket plays it (2 to 32 seeds, byes for
  the top seeds, re-seeded brackets too). Lite: Arcade carts play Arcade as before.
- **A league pak's note shows once:** the "this pak plays ..." note on the main menu now shows on the first launch
  with a pak, not every time.
- **A league pak can carry a bracket and a bench** (pack.json's `"playoff"` and teams' `"bench"`): such a pak needs
  this version or later. A bracket this version can't play still leaves the pak's other modes.

## 1.0.12 (unreleased)

A fix release: Macs on macOS 26 start again, smoother players at high frame rates, Full ROMs play the 2026 season, and
Make a ROM can make a league's cart.

- **Mac: New Blitz opens again on macOS 26.** 1.0.11 closed as soon as it opened on macOS 26: its graphics shaders had
  been built for a newer macOS than the one it was running on. They're built for macOS 13 and later again. (Thanks for
  the debug log.)
- **Smoother players at high frame rates.** With Settings -> Graphics -> Framerate above the original 30 (Display or
  Manual), the players could look jittery: in many frames their limbs weren't given in-between positions, so they
  stepped at 30 fps while the camera and field moved smoothly, and in pileups a limb could be blended with a lookalike
  one. Each player's limbs are now paired with the same limbs in the last frame (the same replayed play: 99% of limbs smooth,
  up from 92%, and no frame with most of them stepping, from 16 in 12 seconds). A player who's put somewhere else (a new formation) is shown
  there at once instead of sliding. Original is unchanged.

- **Windows: Try Software Graphics.** A PC whose graphics can't run New Blitz ("Unable to initialize Vulkan") can now
  play anyway: the "can't start" box offers **Try Software Graphics**, which downloads a 21 MB driver once and draws the
  game on the processor (slower, at the original resolution). The graphics card is still tried first at every launch.
- **A pak you put into the paks folder yourself is left alone.** Add-Ons' Check and the automatic updates replaced it
  with the server's version of the same pak; now only paks New Blitz installed itself are kept up to date (a pak added
  with Add... already was). To switch such a pak to the server's, remove it and Get it.
- **PSP:** the Classic and Modern builds link again after the 1.0.4-1.0.5 additions (no change to what they do).
- **A graphics driver that gives up no longer leaves a frozen game.** When the driver loses the graphics device
  (VK_ERROR_DEVICE_LOST: two players' reports, an RX 9070 XT on Windows and a Mali handheld on Android), New Blitz now says
  so and closes, with what to try (a driver update, a lower Resolution, or Potato Mode on Android), instead of a frozen
  picture and then a crash in the driver. With Send Crash Reports on, the next start sends what led up to it.
- **Android: no crash when the screen's surface can't be taken.** If Android refused New Blitz its window for a moment
  (seen on a Surface Duo), the game crashed; now it waits a frame and tries again.
- **Full ROMs play the 2026 season.** A Full export now plays the 2026 season (8 divisions, 18 weeks) on a real N64 with an
  Expansion Pak and in emulators; it had been starting the 1999 season. Lite: Season was fine. (Thanks for the report
  and the diagnosis.)
- **Make a ROM: pick whose.** When New Blitz can't start its graphics, "Make a ROM" now asks whether to make the NFL 2026
  cart or one of your installed league paks (Pac-12, CFL ...). From a command line, `--export-rom arcade --league pac12`
  (or `nfl`) does it without asking. The Export ROM screen (Android's Add-Ons, N64 or Emulator included) has a League
  row for the same choice.
- **League ROMs: the demo no longer plays a team against itself.** The title-screen demo on a league cart picks two
  different teams.

## 1.0.11 (2026-12-06)

Change the difficulty at team select, the CPU plays like this season's NFL teams, Receiver Buttons in the recommended
setup, and an N64 ROM from any computer or an Android phone.

### Team select

- **A button bar along the bottom of team select:** **Change Uniform** (△), **Random Team** (○: your list jumps to a
  random team, and you still pick it) and, in a 1-player game against the CPU, **Change Difficulty** (R1): **Team's** (the
  CPU team's own skill, as before), **Even** (the CPU plays at your team's skill) or a level from 3 to 11, for the games
  from that team select; the bar then says which. Your own buttons are drawn if you remapped them; on a phone, RANDOM and
  DIFFICULTY buttons join UNIFORM. Arcade and Tournament (Season keeps its own skills). Settings -> Rules -> **Team Select
  Bar** turns it off.

### Export ROM

- **A computer whose graphics can't run New Blitz can still make an N64 ROM.** When the graphics fail at startup
  ("Unable to initialize Vulkan" on an older PC), New Blitz offers **Make a ROM**: it asks for your ROM if it has
  none yet, then which kind (Lite: Arcade, Lite: Season or Full), and saves the cart to Downloads, all without a window.
  From a command line too: `--export-rom arcade|season|full|ask` (with `--import-rom <file>` the first time).
- **Export ROM on Android:** Add-Ons -> **N64 or Emulator** makes the cart on the phone and saves it in Downloads -> New
  Blitz, for a flash cart's SD card or an emulator app.

### Teams

- **The NFL's CPU skill follows the real standings.** Settings -> Teams -> **CPU Skill**: **2026 (Live)** (the default)
  sets how hard each NFL team plays when the computer has it (3 to 11) from this season's results, updated daily with the
  rosters: the best club plays at 11, the worst at 4. **1999** keeps the levels the original game shipped with. Original
  1999 and the league paks keep their own.

### Setup

- **Recommended now turns on Receiver Buttons**, with Play Art at **First Break** (each receiver's route to its first
  cut while you hold Turbo before the snap). Chosen in first-time setup or Blitz Builder's "Set it up for you?" step; the
  settings themselves stay as they were for everyone else (Settings -> Rules).

### Fixes

- **Steam Deck / Linux:** when the display went away (switching modes), New Blitz could crash on its way out instead of
  just closing (a crash report on 2026-12-05).
- **Windows: unplugging and replugging a controller** (a PS5 pad) could crash New Blitz. Windows now ships SDL 2.32.10,
  which handles controllers coming and going.
- **A PC with no Vulkan driver at all** no longer closes without a word: it shows the graphics error, with the offer to
  make a ROM.
- **Pick Your Crew and other menus:** a crash when a button under your finger or mouse was replaced (a tapped crew card
  rebuilt) is fixed (crash reports from Android 1.0.9).

## 1.0.10 (2026-12-04)

A Cheerleaders switch for playing with the family, and two small fixes.

### Settings

- **Cheerleaders: On / Off** (Settings -> Rules -> Game Flow; on by default). Off takes the cheerleader pictures out of
  the Strategy Tips screen between quarters (the tips show on a plain stage curtain), out of the pictures for winning
  it all in Arcade, Season or a Tournament (the statue and trophy instead), and out of the versus screen's code icons
  (a football where the cheerleader was). Takes effect at the next of those screens, no restart.

### Fixes

- Settings -> DS with Screens: One no longer shows an empty CAMERA heading.

## 1.0.9 (2026-12-03)

New Blitz goes two-screen: built for the Retroid Pocket Duo and other dual-screen handhelds, with Select as the
hotkey, real screenshots on every device, a direct Android download and a fix for saving on Windows.

### Controls

- **Select is the hotkey now** (Settings -> Controls -> Hotkey: Select, R3 or L3). Hold it and press R1 to save, L1 to
  load, □ / ○ for the slot, △ for Redo, R2 to step the two-screen modes, L2 for Screen Shape, × for a screenshot
  (hold × 3 s for Creator Mode; it was Select held 3 s).
- **A tap of Select opens Settings** (as you let go, if nothing else was pressed), and so does Select + Start or the
  Home / PS button.
- **L1 is a second turbo**, next to the left trigger.

### Screenshots

- **Real screenshots on every device.** Hotkey + × (or F12, or a controller's Share / Capture button) saves the game's
  own picture as a PNG, at the size it's on screen, without menus, messages or touch controls over it, and works
  while Creator Mode records. iPhone and iPad: into Photos and Files (New Blitz, Screenshots); Android: the Gallery
  (Pictures/New Blitz; on two screens, just the game's); Mac, Windows and Linux: Pictures/New Blitz; PS5: the data
  folder's Screenshots. Settings -> Media counts them and opens their folder.

### Two screens

- **Built for the Retroid Pocket Duo and other strong two-screen handhelds.** The game stays on the top screen and the
  touch parts on the bottom, like a DS: play select, the drive board and Stylus's throwing wheel come to the bottom
  screen, and cycling the modes (Hotkey + R2) no longer moves the game between screens.
- **Stylus's wheel is always on the bottom screen**, where it was drawn on the top one on a Duo, and its flame fan
  behind the receiver buttons is drawn now (only the buttons showed).
- **Stylus has a pause button**: tap the ▶ at the top left of the wheel's screen for the game's pause, as Start does.
- **Companion records the last play again**: its clip was always empty on a Duo, and now also shows beside the drive at
  play select.
- **Settings -> DS starts with Layout**: Screens (Both / One), Mode, Game Screen (Top / Bottom), Game Shape, Swap
  Screens, Reset Screens and **Save & Restart**, which saves your game, restarts New Blitz and puts you straight back
  where you were. The camera dials and Custom Layout follow.
- **One screen means one screen**: with Screens: One the second screen isn't opened at all, so it costs nothing.
- **"Use both screens?"** is asked once on a device with two screens.
- **Screen Shape: Auto (match this screen)** is the new default: 4:3 on a 4:3 screen, and filling anything wider (16:9,
  a 16:10 Mac, a 20:9 phone); on a computer it follows the window as you resize it, and on two screens the screen the
  game's on. A shape you picked before stays picked.
- **Recommended settings on a first install** of a strong two-screen device (a Retroid Pocket Duo, or a Snapdragon
  with 6 GB or more): both screens sharper, with antialiasing, stepping down by itself if play can't keep up.

### Android

- **Download the app straight to the device**: the release now has `NewBlitz-Android.apk`, the same name every time,
  so newblitz.com's Android button and Obtainium always get the newest. With no ROM yet, the app leads with **Pick a
  File**; Blitz Builder over USB is still there.

### Fixes

- **Windows: saving no longer freezes the game.** A save wrote about a thousand small blocks to the Controller Pak file,
  opening and closing it each time (up to ~10 s on a PC); now the file stays open while the game writes and is put on
  the disk a second later.
- **Crash reports** say which version crashed, the graphics card and driver, and keep the lines before a lost GPU.
- **Settings' right panel follows the controller**: moving with the d-pad or stick shows the description of the
  setting you're on (it stayed on "Move to a setting" on some Android handhelds).
- **Two screens: the drive board's tip goes away** once it has faded, instead of staying (a team select tip at play select).

## 1.0.8 (2026-11-29)

Creator Mode arrives in beta, onside kicks get easier, play starts are smoother on iPhone, and a batch of fixes for
quitting, widescreen messages and Mali-powered Android phones.

### Creator Mode (beta)

- **Record your games, built in.** Hold the menu button ☰ for 3 seconds (touch), or the hotkey (R3) + Select for 3
  seconds (controller), to bring up Creator Mode's controls: record, pause and resume, stop, or throw a take away
  (it asks first). On a computer, Ctrl+Option+F12 (Mac) or Ctrl+Alt+F12 (Windows) starts and stops a clip.
- **Just the game.** Clips are the game's own picture and sound at 30 fps, without the touch controls, menus or
  messages, on the device's own video encoder. A pause leaves no gap or freeze in the clip.
- **Your voice and your face (iPhone, iPad, Mac).** Turn the microphone on and your voice is mixed into the clip,
  with light cleanup (rumble cut, quieter between words, an even level); a long press on the mic button picks iOS's
  Voice Isolation. Add your camera drawn into the picture or as its own clip, with a preview bubble you can drag and
  pinch. Both can be switched on or off mid-clip. Headphones keep the game's sound out of the mic, and Creator Mode
  says so if you're on the speaker.
- **Settings → Media**: your clips (play, save to Photos or the Gallery, share, delete), Clips to Photos / Gallery
  (on), and the recording options: Picture (Match the Game, the default: a 4:3 clip of a 4:3 game, 16:9 of a
  widescreen one; or Fill / Fit / Screen Shape), Size (720p / 1080p), Format
  (HEVC is the default on Apple, about 2.3 GB an hour at 1080p; H.264 plays everywhere).
- **Beta:** tested on iPhone and Mac so far; it runs on Android too, except in Potato Mode (Creator Mode and the
  Media tab are off there: it's for stronger devices). On Windows it's untested: it tells you so the
  first time, and we'd love to hear how it goes on Discord.

### Gameplay

- **Onside Assist** (Settings → Rules, on). The game's onside kick (Up and all three buttons as the kickoff begins)
  only works in a narrow moment. Now you can call it any time between a score and that kickoff: press **× and □
  together** (A and B) on a controller, or tap the **ONSIDE** button on a phone (it shows after the score, again after
  the extra point or two-point try, and on GET READY FOR KICKOFF; lit while it's called). Again to cancel. It's never
  taken during a live play, works in Arcade and Season, and the game's own rules about which kickoffs can be onside
  still apply.

### Screen Shape

- **4:3, 16:9 or Full Screen, plainly named.** Settings → Graphics → **Screen Shape** replaces Aspect Ratio's Original /
  Expand: **4:3 (Original)** as on the N64, **16:9** (new: standard widescreen, with thin bars on wider phones), or
  **Full Screen** (fills the display, as Expand did; still the default). Two-screen devices offer 4:3 and Full Screen. It takes effect as soon as you pick it, no
  Apply. Your current choice carries over.
- **Switch on the fly:** hold the hotkey (R3) and press D-pad down, or press **F10** on a keyboard, to step through
  4:3 → 16:9 → Full Screen.
- HUD Placement is now **Widescreen HUD**, shown only when the picture is widescreen, and the unapplied-changes prompt's
  title fits its box again.

### Fixes

- **Smoother play starts on iPhone.** A short pause the game took while setting up every play (about a tenth of a
  second, felt as a hitch) is gone.
- **Jerseys after coming back to the app (iPhone).** Every texture is sent to the GPU again on return, fixing the rare
  player whose jersey showed static.
- **Recording the screen on iPhone** (Control Center's screen recording or mirroring): the game drops anti-aliasing
  and draws at 30 fps while it's being recorded, so the recording stays smooth, and puts your settings back after.
- **Widescreen messages:** TOUCHDOWN!, TURNOVER!, FIRST DOWN and the other big messages show whole across a wide
  screen instead of being cut at the old 4:3 edges, and FUMBLE's word sits back inside its box.
- **Quitting:** no more crash when quitting on iPhone, and Android phones no longer crash when New Blitz is opened
  again after quitting.
- **No false "stopped responding" message** after New Blitz was in the background for a while.
- **Android phones with a Mali-G57 (and other GPUs without dual-source blending):** the game was drawn in white and
  black; it now looks right. On a fresh install, Mali phones start with Framerate set to Original, which runs them
  smoothly.
- **Messages** with a short title stay on one line instead of running into the line below.
- League paks' skin shades now come from each player's official headshot (the Pac-12 and CFL paks, and the weekly
  rosters, were refreshed on 2026-11-29 for every version).

## 1.0.7 (2026-11-28)

The CFL plays CFL football (3 downs, the single), and the league paks get today's lineups. The Pac-12 and CFL paks
themselves were refreshed the same day for every version: 2026 team strength from this season's results and updated
team ratings.

### League lineups

- **Current lineups for league paks.** A league pak can carry a second roster per team, the latest lineup (every starter
  in, injuries ignored), next to its opening-day one. Settings → Teams → **Lineups** appears when the chosen league has
  one: **All Starters (Healthy)** (the default; its date is in the description) or **2026 (Opening Day)**, from the next
  team select or game, no restart; an exported league cart wears the choice. The lineup lives in its own file inside the
  pak (`lineups/current.json`), so a pak that has it still loads on 1.0.6 and plays its opening roster there.
  `tools/league_roster.py --current` builds it.

### CFL Rules

- **The CFL plays CFL football.** With the CFL 2026 pak as the League, Settings → Rules → Realism has a new **League
  Rules** switch (on): 3 downs to make 20 yards, punts and field goals offered on 3rd down (the CPU punts and kicks
  there too; a 3rd down that comes up short turns the ball over), the **single**: 1 point when a kick ends with the
  returner tackled or staying in his own end zone ("SINGLE / 1 POINT. BALL ON THE 40", and a toast), with the CFL's
  2026 rule (a kick through or out of the end zone untouched, or a missed field goal wide of the posts, scores nothing
  and the ball comes out to the 40), the two-point try from the 3, extra points that can miss, and an interception
  downed in your own end zone comes out to the 25.
- **The pak sets them, you can change them.** The rules start as the Realism options' values (new: **Downs** 4 / 3,
  **Single** Off / 2026 CFL / Classic CFL, Two-Point Try from the 3); change any of them and your changes are kept for
  that league. NFL 2026 and Original 1999 keep your own Realism, and turning League Rules off plays Blitz's rules.
  Arcade and Tournament, in the app only: an exported cart plays your own Realism.
- **Fixed:** with Kickoff Touchback at the 25 or the 35, the touchback box still said "BALL GOES TO THE 20 YARD LINE".
- For pak makers: a league's pack.json may carry `"rules"` (docs/design/SEASON_PAK.md). Builds before this one refuse a
  league with them, so the catalog can now hold a pak's version for newer builds (`"newer"`) beside the one older builds
  keep.

## 1.0.6 (2026-11-28)

### New paks: two leagues and new NFL uniforms

- **CFL 2026** and **Pac-12 2026**, two league paks: the nine CFL clubs and the eight schools of the 2026 Pac-12, with
  their real 2026 rosters (healthy starters), logos, helmets, end zones and every home, away and alternate uniform.
  They play Arcade and Tournament. Get them in Settings → Add-Ons (they also arrive by themselves with updates on),
  then choose one under Settings → Teams → **League**.
- **The 2026 Season's NFL uniforms, redone.** All 32 teams' home, away and alternate sets (116 choices) were redrawn
  and checked on the field, with new matchup-screen helmets (Pittsburgh's Steelmark on its own side, Carolina,
  Washington) and corrected end zones (Arizona, Indianapolis, the Giants, the Jets, Tennessee). It's a 2026 Season pak
  update, so it reaches every version of New Blitz, 1.0.0 on.
- **Shoulders the old model couldn't paint.** A pak can now give a uniform its own shoulder mapping and a different
  right sleeve, so Colorado State's and Utah State's shoulder stripes run unbroken and the CFL's two-sided sleeves show
  as drawn.

### Your cartridge

- **The v1.0 cartridge works.** NFL Blitz 2000 (USA) came out twice, v1.0 and v1.1. New Blitz plays v1.1, and until now
  a v1.0 dump was turned away. The two are the same game with its code moved around, so New Blitz now updates a v1.0
  dump to v1.1 as it goes in, checks the result is exactly v1.1, and tells you it did ("That's the v1.0 cartridge: New
  Blitz updated it to v1.1"). Your own file isn't changed. It works wherever a ROM comes in: Load ROM, Blitz Builder,
  Change ROM, a phone or handheld's file picker or app folder, the PS5's folder, and other launchers. The update is a
  38 KB patch of v1.1's code that ships with the app; it holds no game art or sound.
- **Another launcher's ROM that doesn't work says so on screen.** When a launcher starts New Blitz with a file
  (`--import-rom`) that isn't the game, or is a damaged dump, New Blitz now stays on its own launcher and tells you why,
  instead of quietly playing the ROM it had before.

### When the game stops

- **The freeze rescue covers the breaks between quarters.** If the game stopped responding at the end of a quarter or
  at half time (seen in Original 1999), nothing happened: no message and nothing to pick up. Now New Blitz keeps the
  last play there too, as it does mid-play, and offers to pick up from it next time. When there's truly nothing to
  keep (Redo Play off), it still tells you the game stopped and to open New Blitz again, and Quit no longer waits on the
  stuck game.

### Add-Ons

- **Paks load by themselves.** Every add-on pak New Blitz posts (the 2026 Season now, the league paks as they come)
  installs and updates itself when the app starts, under Settings → Teams → **Keep Rosters and Uniforms Up to Date**,
  which is on by default. Turn it off and nothing downloads by itself. What arrives during a game goes in the next time
  New Blitz starts. On mobile data, big downloads wait for Wi-Fi. If you had it off, New Blitz asks you once after
  updating: "Keep rosters, uniforms and new paks up to date?"
- **Check**, at the top right of Add-Ons, looks for new paks right now and downloads them with a progress bar. When
  there's nothing new it says "Up to date."
- Paks you added yourself (Add…) are never replaced or updated behind your back, and a pak you remove stays removed
  until you press **Get** on its row.
- **Open Folder works on phones.** On an iPhone it opens New Blitz's folder in the Files app (On My iPhone → New
  Blitz). On Android it opens the Files app at New Blitz's folder, which now also appears in the Files app's menu and
  in file pickers as "New Blitz". If no app can open it, Add-Ons says where it is.
- **Android: leaving the file picker.** Back or Cancel in the system file picker (Add…, Load ROM, Change ROM, Import
  Saves) now returns you to the screen you were on, and the game keeps running behind the picker.

### Leagues

- **Settings → Teams → League** picks whose league you play: **NFL 2026** or any league pak you've added, like the
  CFL's. It's one row with ◀ ▶ arrows, so every pak fits, whatever the screen (before, the fifth one was cut off).
  A league pak plays Arcade and Tournament; Season, Advanced and the Play Editor are the NFL's, and the main menu greys
  them out. **Rosters** and **Lineups** are the NFL's, so they hide while a league pak is chosen.
- **A pak you add shows up straight away.** Add-Ons (Add…, Check, or the automatic downloads) puts it in the League list
  without relaunching the app, and asks **"Play CFL 2026 now?"** (Yes / Not Now), on the launcher or in Settings, never
  over a game. A pak removed while it's your league puts League back to NFL 2026 and says so.
- **Look, then choose.** ◀ ▶ only look through the leagues (the name dims, with "Press × to choose"); **×** (or Enter,
  or a tap on the name) chooses. Leaving with a league looked at but not chosen asks **"CFL 2026 isn't chosen yet."**
  with **Restart to Switch** or **Keep NFL 2026**.
- **Changing a league no longer does nothing until a restart.** During a game, choosing a league asks **"Switch to CFL
  2026? New Blitz restarts to load its teams."** with **Restart Now** or **Later** (it waits for the next start). Game,
  Rosters and Season Mode, also read as the game starts, ask the same with **Restart** and **Cancel** (Cancel puts it
  back). Lineups needs no restart: every game reads it.
  While a change waits for a restart, the ↻ Restart button at the top of Settings shows a dot, and its prompt says what
  waits.
- **League messages are New Blitz's own.** "CFL 2026 plays Arcade and Tournament. To play a Season, switch League to NFL
  2026 in Settings → Teams" is an in-game box now (with a **Switch to NFL 2026** button), not a system dialog, and the
  same goes for a content pack or pak that didn't load.
- Your settings carry over: Rosters set to a pak becomes League = that pak with Rosters on Auto, including settings
  that come in through Cloud Sync.
- **Switching leagues with Restart starts clean.** After a restart from one league to another (the CFL to the Pac-12),
  the Uniform Picker no longer offers the last league's uniforms to the new league's teams.
- **A league pak that can't load adds nothing.** Before, a rejected pak's images could still go into the game (the
  NFL team select showed another league's logo). Now it contributes nothing, you get a message ("CFL 2026 couldn't be
  loaded: ... Playing NFL 2026."), and the NFL plays as usual. Lineups' "Current (Week 12)" also fills in once a lineup
  or the 2026 Season pak arrives while the app is running.

### Lineups, simpler

- **Lineups** is **Current (Week 12)** or **All Starters (Healthy)**. Current is the freshest lineup New Blitz has,
  labelled with its week; All Starters is the old Full Strength. Built-In and the pinned **Week N** are gone, and a
  saved Built-In or Week N becomes Current. An Advanced season still plays each week with that week's lineup.

### Seasons

- **"Standard or Advanced season?"** When you start a new season, New Blitz asks which one: **Standard** is the classic
  Blitz season; **Advanced** is the real 2026 schedule in today's eight divisions, with weekly lineups that follow the
  real season, NFL tiebreakers and 7-team playoffs. It starts from your Season Mode setting and saves your answer
  there. Picking the other one restarts the game into it (each keeps its own saves), and that next new season isn't
  asked again. Never asked in the middle of a season.

### On the field

- **Play Art looks like Blitz now.** The routes are drawn the way the playbook's own play cards draw them: fat lines
  with a shaded edge, a black drop shadow and broad barbed arrowheads, still in your Receiver Buttons' colours (made
  as bold as the cards' red). They stand out on snow and at night, where the old see-through ribbons faded.

### Menus

- **Back at Controller Select no longer locks the confirm button.** After leaving a game, pressing Back there could
  leave the confirm button doing nothing until another button was pressed (a controller reporting a button still held).
  Confirm now always goes through. Back steps through the menus one screen at a time, and the menu history it keeps
  takes an eighth of the memory it did.
- **START is in one place on every controller.** The touch controls, two screens' Controller mode and the phone
  controller page all put START, a small ▶, at the bottom centre (Controller mode had it at the top, the phone page in
  its top bar). Controller mode's PASS, JUMP and TURBO no longer look cut off at the top and bottom: their shine and
  lip follow the button's edge instead of running straight across it.
- **The Uniform Picker no longer repeats a uniform.** At team select a side starts on Auto, which says which set the game
  will use ("home uniform · Auto"). Pressing the uniform button steps through home, away and the team's alternates, each
  once, starting after Auto's set; "game default" is no longer a stop. □ takes a side with a pick back to Auto (a second □
  goes back a screen as before). The game's jersey-clash swap still applies to Auto.

### Restart on every device

- **Restart is back on phones**, at the top of Settings and in Add-Ons, and it no longer closes the app: the game
  starts over inside New Blitz in a moment, like pressing an N64's reset button, with your settings read again. Handy
  after changing Game, Season Mode or a roster pak, which wait for the next start.
- **Main Menu** on a phone now goes straight to the launcher instead of closing the app, and a restored Controller
  Pak or an imported save goes in without reopening New Blitz.
- **Reset Data** on Android starts the app again by itself. An iPhone can't reopen an app, so it still closes and
  tells you to open it again.
- On Android, Restart after changing Potato Mode, Swap Screens or the two-screen Potato settings starts the whole app
  again, since those are set as it opens.

## 1.0.5 (2026-11-27)

### Your saves on every device

- **Cloud Sync.** Play a season on your phone and pick it up on your handheld or computer. Settings → **Saves** →
  Cloud Sync: turn it on, then on your other device choose **Join** and type the **6-digit number** the first one
  shows (it works once, for 2 minutes). From then on your saves go up after each save the game makes and come down
  when New Blitz starts. It syncs your Controller Pak and season saves, not save states (those only load in the build
  and device that made them).
- **Your saves are locked before they leave the device.** They're encrypted with a key made from your sync code, so
  our server can't read them. No account, no name, no email. Copies are deleted after 90 days unused, or when you turn
  Cloud Sync off and delete. The privacy page has the details.
- **Nothing is replaced behind your back.** A save that doesn't carry on from yours is never taken or sent silently:
  New Blitz shows both (team, week, when, which device) and asks. Whatever is replaced goes to Backups first.
- **Cloud Save Slots.** Three slots under one code (Slot 1-3), for separate seasons or a spare.
- **Sync over Wi-Fi** sends your saves straight to another device on the same network, and **Export / Import Save
  File** makes a file you can move yourself (Drive, AirDrop, a USB stick). On a PS5, Cloud Sync is the way.
- New Blitz asks once when you set it up, and after a few updates, whether you play on more than one device. **No**
  and **Don't Ask Again** are always there.

### Two screens

- **Surface Duo.** Spanned, the game is a two-screen DS: the field across both, play select and your thumbs below.
  It opens spanned by itself, and turns into the DS hold when it's held like a book. On one panel it's landscape,
  leaving the other panel for another app (held upright, it reminds you to turn it).
- **Wide upper screens** (Retroid Pocket Duo, AYN Thor): the top screen fills with field instead of black bars, and
  the 4:3 lower screen shows the same view at the same scale. Tested on a Mac at their sizes; tell us how it plays on
  the real thing.
- **Settings → DS**, a tab of its own on two-screen devices: the modes (Both, Companion, Stylus, Controller), the
  camera, and a **Custom Layout** with a slider for every piece (the score panel, the big messages, the tip cards, the
  camera's tilt and zoom...). The drive board's new **Screens** button steps through the modes by touch.
- **Controller mode** turns the lower screen into a touch controller in the phone controller's style.
- **The upper screen's pieces sit where they belong:** 1ST AND 30 inside its plate at the bottom; TOUCHDOWN! and the
  score panel clear of each other and of the hinge, with no jump; FUMBLE in its box; play results whole; the punt and
  kick meters back; the pause menu centred; tips dismissed by a touch on either screen.
- **The drive board:** square team logos, end zones in team colours, and how each drive ended (TD, FG, PUNT, INT,
  FUMBLE, DOWNS, SAFETY, END HALF). The receiver icons show over the game in every mode, never over the board.

### On the field

- **Play Art.** Hold Turbo at the line to see your receivers' routes painted on the turf, Madden style, in their
  Receiver Buttons' colours. Settings → Rules → Play Art (Off, First Break, Full).
- **Jersey numbers read the right way.** Players farther from the camera wore their numbers backwards (the original
  game's own slip); fixed in every mode.
- **Both stadium end boards read the right way** in the Day, Night and Snow stadiums.
- **Players stay drawn to the edges of a widescreen picture**, shadows and all.

### Controllers and menus

- **Settings, tidied.** General keeps the app-wide things; graphics settings moved to Graphics, the controller's to the
  top of Controls, game options to Rules, the bracket to Teams, and a new **Saves** tab has save states, Sync Now,
  Backups and Reset Data. Nothing you set was reset. Opening Settings in a game holds it still underneath.
- **A controller's buttons, your way.** Settings → Players → **Buttons** on each player: Auto, PlayStation, Xbox or
  Switch. A PlayStation-style pad that says it's a Switch controller (some do, on Android) can be told: the bottom
  button then hikes and OKs, in the game and the menus. Button Icons set to PlayStation does it for any such pad.
- **START is a ▶** on the touch and phone controllers.
- **Instant Replay's buttons fit** on phones and handhelds.

### Fixes

- **Loading a save state from before your last season save asks first** (Load It or Cancel), instead of saying so
  afterwards with only OK.
- **Android: no "isn't responding" box after loading a save state.**
- **The on-screen keyboard** no longer opens twice or hides behind the screen that asked for it.

## 1.0.4 (2026-11-26)

- **Phones: no more pink screens after the app switcher.** Coming back to New Blitz could leave the game, and then
  every menu, bright pink. The app now stops all drawing while it's in the background and reloads the menus' pictures
  when it's back.
- **No false "The game stopped responding".** Time spent in the app switcher or on the Home Screen counted as a frozen
  game. It no longer does; a game that's really stuck is still rescued.
- **Instant Replay shows the play you just ran.** Opened at the line before the snap, it showed the next play's
  line-up instead. The last play now stays until the ball is snapped, and a quarter break no longer loses it.
- **Long messages fit their box.** A four-line message ran out of the bottom of its card.
- **Your Controller Pak can be put back.** New Blitz now keeps a dated copy of your pak each time it changes (the last
  20 changes, and one a day for two weeks). Settings → General → **Controller Pak Backups** lists them with what each
  holds, for example "LAR, week 6", and puts the one you pick back. The pak you had is kept as a copy too.
- **A 2026 Season can't drop off the pak.** On an iPhone a season disappeared from Load after a session of save
  states; its files were fine, but the pak no longer pointed at them. Now only your own Save to that slot can change a
  saved season on the pak, and the season files any copy points at are kept.
- **Loading a save state no longer rolls back your Controller Pak.** A state remembers the pak as it was when you
  saved it. Loading an old one could make the game think its note was damaged, delete it and offer to create an empty
  one ("BLITZ NOTE NOT FOUND!"). That is how the season above was lost. Now the game reads the pak as it is when you
  load a state, so seasons, records and settings saved since then stay.
- **Handhelds: no crash on a key press at the launcher.** A menu that lost track of where it was closed the app on an
  RG DS. It now stays where it is.
- **PS5: a copy installed without a ROM says how to add one.** Instead of an empty launcher, a screen says to send it
  from Blitz Builder on your computer, or to copy your ROM to `/data/blitzrecomp`; a ROM copied there is found within
  a few seconds. Each release now raises the PS5 app's version, so the console sees updates (untested on a PS5).
- **PS5: Blitz Builder now sends 1.0.4.** It sent 1.0.2, the last build we ran on a PS5, so PS5 players missed every
  fix since. We don't have a jailbroken PS5 to test on right now, so this build hasn't run on one: if you play on a
  PS5, tell us how it goes on Discord. We're looking for PS5 testers.

## 1.0.3 (2026-11-24)

- **Quitting no longer crashes.** On Windows most quits mid-game ended in a crash, and a Mac or Linux quit could too:
  the app let go of the game's memory while part of the game was still running. 13 crash reports from players pointed
  at it; thank you for sending them.
- **Phones and handhelds: the menus keep their size.** Coming back to New Blitz from the app switcher (or the
  screenshot sheet) could leave every menu squeezed into the top-left corner, with taps missing it. Seen on iPhone;
  the fix is in every version, so no phone or handheld should see it.
- **Quitting saves your game.** Quitting during a game (Cmd+Q, the window's close button, Settings → Quit) asks one
  thing, **Quit Blitz?**, so a window closed by accident doesn't end a game; **Quit** saves the game and closes. No
  more "Save this game?" and "Quit without saving?". If the game can't be saved at that moment, it says so and offers
  **Quit Anyway** or **Keep Playing**.
- **Picking it up is one button.** The next start no longer stops on "Pick up your game?": a note with the score
  (bottom right, or the top of a phone's screen) says **Pick up your last game?** for about 12 seconds. **△** (the
  button it shows), a click or a tap loads it. **□** or **Start** (or a pick in the menus) puts it away. It's offered
  once, on the first start after quitting: leave it and that game isn't offered again. A game kept by the freeze
  rescue is offered the same way.

## 1.0.2 (2026-11-17)

- **A frozen game can be picked up again.** If the game stops responding mid-game, New Blitz keeps the start of the
  play it stopped on and says so ("Close New Blitz and open it again to pick up from ..."); the next start offers it
  through "Pick up your game?". Before, a freeze lost the game: save states and the background Auto slot waited on
  the stuck game. A stall that passes changes nothing, and a newer Save & Quit save is kept over it.
- **Season: a pre-game screen.** PLAY WEEK → PLAY now opens a screen with both teams already set: pick each team's
  uniform from the sets the 2026 Season has for it, or Pick Your Crew, then Play (or Start). □ goes back to PLAY WEEK.
  A week without a game for you (a bye, out of the playoffs) plays as before.
- **PS5: tested on a PS5.** Blitz Builder sends 1.0.2's PS5 build (build 805), which was played on a PS5 before
  release, and says so. Later versions keep sending it as the tested build, with their own as **Send Beta (untested)**.
- **PS5:** Instant Replay records at 640x360 and 25 fps (was 320x180 at 15 fps, the small handhelds' size): the
  console reported only part of its memory.
- **Phone controllers:** a second, third or fourth phone can join while one is playing, and a phone that drops can
  come straight back. Before, every other phone waited at "connecting" until the first one left.
- **Pick Your Crew:** any player's Start moves on, a phone controller's too. Before, only player 1's did, so a phone
  that joined after a gamepad (as player 2) pressed START for nothing.
- **Pick Your Crew** shows the lineup the game will play. With the Advanced season switched on it showed the latest
  week's lineup while the game played another (full strength), so a row you left alone wasn't who took the field:
  the Rams' two tight ends on the panel, Puka Nacua in the game.

## 1.0.1 (2026-11-15)

- **On-screen keyboard:** Up and Down from the bottom row (Shift, Space, Delete, Done) go to the key straight above
  or below, not one further along.
- **Settings → General** no longer crawls on slower devices (the RG DS ran it at 5-9 fps): its description panel was
  rebuilding itself every frame while the pointer rested on it.
- **PS5:** after a phone controller left, the DualSense could drop and reconnect every 100 ms until restart (a phone's
  pad had been given the DualSense's id). Fixed; controllers that come and go no longer fill the log.
- **PS5:** if a start ever hangs, the log now says what the app was doing.

## 1.0.0 (2026-11-15)

The first public release. The 0.9.x builds are its test builds.

- **New Blitz 2027:** NFL Blitz 2000 (USA v1.1), recompiled to run natively. One app per computer (Mac, Windows,
  Linux) that is also the **Builder**: it checks your ROM, sets the game up and sends it to a PS5 or an Android device
  (dual-screen handhelds in beta), saves the iPhone app (.ipa) for you to install with your own Apple ID (Sideloadly
  is the one we recommend; AltStore and SideStore work too), or exports a `.z64` for an N64 or an emulator.
- **Set up once, on your computer:** the first run asks where you want to play (this computer, a phone or handheld,
  a PS5, or an N64/emulator), takes your ROM, offers the 2026 Season, then sends everything the device needs, ROM
  included, so phones and consoles start ready to play. Download it as one file: `Setup.exe` (Windows), a `.dmg`
  (Mac) or an AppImage (Linux, untested).
- **Two ways to play:** **Original 1999**, the cartridge as it was, and **New Blitz**, with the 2026 Season pak: 32
  teams, 2026 rosters and schedule, current uniforms and team art, Standard and Advanced seasons, Pick Your Crew and
  Pro Bowl. The pak is a one-click, optional download. Keeping rosters and uniforms up to date is on by default and
  can be turned off; crash reports are off unless you turn them on (Settings → General shows what one contains).
- **Around the game:** hi-res, widescreen and 60 fps or more; controller remapping; couch play for up to 4 players;
  phones as controllers; save states, Redo Play and Save & Quit; tournaments for 2 to 8 players; the Blitz codes as
  house rules, Play Clock, Realism rules and a smarter CPU (Settings → Rules); Settings → General → Save Logs for
  bug reports.
- **Paks:** Add-Ons installs season, uniform, art, announcer and rules paks.
