# The in-game recorder: Creator Mode (beta)

**Public in 1.0.8 as "Creator Mode (Beta)"** (team, 2026-11-29): the name players see in toasts ("Creator Mode: ..."),
Settings → Media (the CREATOR MODE (BETA) heading, the Clips row's text, which says it's been tested on Apple devices so
far), the "creator" hint (hints.cpp, the 8th play select: how to open it) and the iOS / Mac permission prompts. The Media
tab shows always where there's an encoder (`recorder::available()`: Apple, Android, Windows). **Windows is on** but has
never run on a real PC: the first clip or the first look at the Media tab (whichever comes first) gives a one-time note,
"not tested on Windows yet; tell us on Discord" (`recorder::windows_first_use()`, a marker file
`creator_mode_windows_note` in the app folder). Windows has no pill (the hold starts or stops a clip) and no mic or camera.
Log and internal names stay `[record]`, recorder.cpp, `BLITZ_RECORD_*`.

Clips for creators: the game's own frames, without the UI drawn over them, with the game's own sound, on the hardware
encoder. The one thing drawn in is On Air's score bug (1.1.6), if one's picked: on_air.cpp's `draw_clip` lays the style out
a second time for the clip's size and shape, one picture a group with its words in it (stb_truetype), and gives them to
`recompui::set_clip_pictures`; RT64's frame source calls that back (`blitz_rt64_record_over`, rt64 patch 0062,
RecompFrontend patch 0067) to draw them over the game's picture on every path. Not in clips of both screens (`layout` 1, 2). (Before 1.0.8 it was hidden: no Settings entry, no menu, nothing in the players' docs.) Branches `recorder` (the Mac) and `recorder-ios` (the mic, the camera, the iPhone's ways in).

Why not the system's screen recording: on an iPhone it captures the composited screen at full size and 120 Hz (RT64's
interpolated frames included), and made a 15 Pro stutter. This encodes only the game's real frames (30 a second; the
game swaps every 2 VIs), at a chosen size, without the touch controls, menus, toasts or the frame counter.

## Using it

| How | What |
| --- | --- |
| **hotkey + ✕ held 2 s**, any controller | iPhone and Android with a touch screen: the pill (below; stops and saves while recording); elsewhere the bar on, not recording, or off (below; controllers.cpp `recorder::hold`; 3 s until 1.1.8; the hotkey is R3 held, or L3 on a one-stick handheld). Select tapped with the hotkey is still a screenshot, now on its release. Once per hold. (Was L3 + R3 held 1 s until 2026-11-29: also the computer's Fullscreen Button, and the hotkey took the game's buttons meanwhile) |
| **☰ held 2 s**, the phone's touch controls | the same as hotkey + ✕ (touch_controls.cpp); letting go after it doesn't open Settings |
| Ctrl+Option+F12 (Mac) | toggle |
| live command `RECORD start [1280x720] [hevc] [mic] [cam\|pip] [preview]` | start (tools/live.sh's input file, `echo "RECORD start" >> <live dir>/input.txt`) |
| `RECORD stop`, `RECORD status`, `RECORD` | stop, say what it's doing, toggle |
| `RECORD pause`, `resume`, `mute`, `unmute`, `camoff`, `camon`, `discard`, `hold`, `settings`, `back` | the pill's controls (below: pause and resume, the bubble and the pill); `discard` is the trash (no question asked), `hold` the shortcut held |
| the pill (iPhone; Android without the mic and camera) | record, pause, stop, trash; mic and camera for the clip; Settings → Media |
| `BLITZ_RECORD=1` | start at launch |
| `BLITZ_RECORD_SIZE=WxH`, `BLITZ_RECORD_CODEC=hevc`, `BLITZ_RECORD_KBPS=N` | 1920x1080; HEVC 5 Mbit/s at 1080p by default on Apple (Settings → Media → Format), H.264 8 Mbit/s (was 16 until 2026-11-29: ~7 GB an hour; at 8 and 5 the game looks the same, SSIM 0.98 / 0.97 against the 16) |
| `BLITZ_RECORD_MIC=1` | the microphone on its own track (off by default) |
| `BLITZ_RECORD_MIC_VP=1` | Apple's voice processing on the mic (off: see the mic below) |
| `BLITZ_RECORD_CAMERA=clip` or `pip` | the camera: its own synced clip, or drawn into the game's clip (off by default) |
| `BLITZ_RECORD_PIP_SIZE=0.25`, `BLITZ_RECORD_PIP_CORNER=br` | PiP's height (of the clip's, 0.08-0.6) and corner (`tl` `tr` `bl` `br`) |
| `BLITZ_RECORD_CAMERA_PREVIEW=1` | a bubble on screen showing the camera, in PiP's corner and size (never in the clip) |
| `BLITZ_RECORD_PHOTOS=1` | iOS: each finished clip into Photos too (add-only access, asked once); on by default now, `=0` turns it off. Android: the same for the gallery |
| `BLITZ_RECORD_PATH=cpu` | force the CPU (readback) path, for testing it |
| `BLITZ_RECORD_CAMERA_TEST=1` | a made-up camera (a moving pattern, 1280x720 at 30): the camera's paths without a camera or its permission |

Every `BLITZ_RECORD_*` but `BLITZ_RECORD` itself can also be a line of `<recordings folder>/options.txt` (`NAME=value`,
`#` comments): a phone started from its home screen has no environment. The environment wins over the file. The
controller chord and ☰ start a clip with these options.

Files: `NewBlitz-YYYYMMDD-HHMMSS.mov` (and `...-cam.mov`, the camera's own) in
- **iOS**: `Documents/Recordings`, which Files shows as **On My iPhone → New Blitz → Recordings** (Info.plist's
  `UIFileSharingEnabled` and `LSSupportsOpeningDocumentsInPlace`), as does Finder's iPhone page under Files. The app
  folder itself (`Library/Application Support/Blitz2026Recompiled`) isn't visible to Files, so clips aren't put there.
  Written there as they're recorded: a clip cut off still plays to its last 2-second fragment. Documents is in the
  phone's iCloud backup (a minute of 1080p is ~110 MB).
- elsewhere: `<app folder>/recordings`.


| live command `RECORD start [1280x720] [hevc] [mic] [stacked\|side]` | start (tools/live.sh's input file, `echo "RECORD start" >> <live dir>/input.txt`; Android: `<app folder>/remote_input.txt` over adb) |
| `RECORD stop`, `RECORD status`, `RECORD` | stop, say what it's doing, toggle |
| `BLITZ_RECORD=1` | start at launch |
| Ctrl+Option+F12 (Mac) | toggle |
| `BLITZ_RECORD_SIZE=WxH`, `BLITZ_RECORD_CODEC=hevc`, `BLITZ_RECORD_KBPS=N`, `BLITZ_RECORD_MIC=1` | defaults for the above (size: see below; H.264, 8 Mbit/s at 1080p, mic off) |
| `BLITZ_RECORD_SCREENS=stacked` or `side` | BLITZ DS: both screens, not the game's picture alone (see Dual screens) |

| Ctrl+Option+F12 (Mac), Ctrl+Alt+F12 (Windows) | toggle |
| `BLITZ_RECORD_SIZE=WxH`, `BLITZ_RECORD_CODEC=hevc`, `BLITZ_RECORD_KBPS=N`, `BLITZ_RECORD_MIC=1` | defaults for the above (1920x1080, H.264, 8 Mbit/s at 1080p, mic off) |
| `BLITZ_RECORD_PATH=cpu` | force the CPU (readback) path, for testing it |
| `BLITZ_RECORD_GALLERY=1` (Android) | also copy each finished clip to the gallery, Movies/New Blitz (MediaStore; off by default) |

On Android the `BLITZ_*` lines go in `<app folder>/test_env.txt` (one a line, read at launch; delete it after).

Sizes when none is asked for: a Mac or iPhone 1920x1080. Android by memory (as ds_view.cpp's quality profile): from
5 GB 1920x1080, under 5 GB 1280x720, a potato (under 1.5 GB, or Potato Mode) 960x540. Both screens: 960x1440 stacked,
1920x720 side by side (640x960 and 1280x480 on a potato): two 4:3 halves.

Files: `<app folder>/recordings/NewBlitz-YYYYMMDD-HHMMSS.mov` (on iOS the app folder is the one the Files app shows;
on Android `.mp4`, in the app folder players reach through Add-Ons' Open Folder).

Files: `<app folder>/recordings/NewBlitz-YYYYMMDD-HHMMSS.mov` (`.mp4` on Windows; on iOS the app folder is the one the Files app shows).
**Picture** (Settings → Media, `BLITZ_RECORD_PICTURE=match|fill|fit|screen`): which shape the clip is and how the
game's picture goes into it. Decided when a clip starts and kept for the clip (switching Aspect Ratio mid-clip doesn't
reshape it).

| Picture | game widescreen (Screen Shape 16:9 or Full Screen) | game 4:3 (Screen Shape 4:3) |
|---|---|---|
| **Match the game** (the default) | 16:9 clip, filled (a wider phone's sides cut a little) | 4:3 clip (1440x1080 at 1080p, 960x720 at 720p, 720x540 on a potato), nothing cut |
| **Fill** | 16:9 clip, filled | 16:9 clip, filled: the top and bottom cut |
| **Fit** | 16:9 clip, whole (bars above and below a phone's wider picture) | 16:9 clip, whole: bars beside it |
| **Screen shape** | the window's shape at the Size's height (2340x1080 on an iPhone 15 Pro's 852x393 pt; even, at most 4096 wide), filled, nothing cut | the same size, the game fitted: bars beside it |

Match the game came from the team's phone (2026-11-29): Aspect Ratio Original with Fill (then the default) cut the top and
bottom off every clip. "Wide" is the game's picture at 1.55:1 or wider (halfway between 4:3 and 16:9), from
widescreen.cpp `game_picture_ratio`: 4:3 in Original, the window's shape (at least 4:3; BLITZ DS mode 3, the second
screen's) in Expand (Full Screen), 16:9 in Manual (Screen Shape 16:9: a 16:9 clip, filled exactly; checked on the Mac in
a 1560x720 window, 1920x1080 with nothing cut); the tall view isn't counted. So a Mac window near 4:3 in Expand records 4:3 too.
Round 4 (the team's Photos screenshot: a phone's ~2.17:1 picture fitted into 16:9 had bars top and bottom) brought Fill, Fit
and Screen shape. Both screens recorded (stacked, side by side) are always fitted.
In RT64: rt64 patch 0052 (`BlitzRecordSink::fill`, `VIRenderer::RenderParams::fill`: the fit's scale is the larger of
the two ratios instead of the smaller; the scissor already keeps the picture to the clip); the core picks the size
(`SDL_GetWindowSize`, the game's shape) and says which in the start line (`(picture: match the game, 4:3)`, `(picture:
match the game, wide)`, `(picture: fill)`, `(picture: the screen's shape, the 4:3 game fitted)`). The setting's id is
`clip_picture` (`picture` in 1.0.8 test builds saved Fill as an untouched default; the new id lets those installs start on
Match the game).

Checked on the Mac (2026-11-29, `tools/live.sh gfx ar=...`, HEVC, frames from each clip): a 1280x720 window in Original:
1440x1080, the whole 4:3 picture (score box and the four bars at the bottom in); the same window in Expand: 1920x1080,
filled; a ~4:3 window in either: 1440x1080; Screen shape in Original: 1920x1080 with bars beside the picture.

Toasts (notices.cpp's status, so also the phone controllers' page): `Recorder: Recording` (`, mic on`, `, camera on`),
`Recorder: Clip saved` or `Clip not saved`, `Recorder: No camera access`, `No camera`. Never in the clip (the UI isn't).

Log lines, all `[record]`:

    [record] thermal state: nominal
    [record] start: <file>, 1920x1080 at 30 fps, H.264 (AVFoundation on VideoToolbox), audio AAC 48000 Hz stereo, mic on, camera drawn in (PiP)
    [record] renderer Metal: GPU path (the encoder's own surfaces, no readback)
    [record] mic started: 48000 Hz 1 ch from the default input, to AAC 48000 Hz mono
    [record] camera started: FaceTime HD Camera, drawn into the clip
    [record] camera PiP: drawn in the bottom right corner, 25% of the height
    [record] 5.3 s: 153 frames (29.9/s), dropped 0 (renderer 0, encoder 0), audio dropped 0, queue 0, hook 0.02 ms/frame (max 0.11), audio drift -37 ms, resyncs 0, mic 49 buffers (dropped 0, drift +0 ms), camera 150 frames (152 drawn in, GPU 0.10 ms, present thread 0.030 ms a frame)
    [record] mic: 246 buffers written, 0 dropped, 0 re-placed
    [record] stop (RECORD stop): 22.6 s, 675 frames, 30.4 MB, <file>

Also: `[record] mic: asking the player for it` / `allowed` / `not allowed`, `mic: interrupted ... paused`, `mic back
after an interruption`, `audio route changed (reason N): in <port>, out <port>`, `mic re-placed: N ms behind`,
`camera clip: ...`, `camera: interrupted (reason N)`, `thermal state: SERIOUS` / `CRITICAL: ending the clip`.

`hook` is the present thread's own time for the recorder per frame (recording the extra draw, handing the frame over);
the GPU's share shows in `[fps]`'s hitches, if anywhere.

## The bar (a controller, without a touch screen: PS5, Mac, PC)

`src/main/recorder_bar.cpp` (the team's design, 2026-12-30). **Hotkey + ✕ held 2 s** turns Creator Mode on: the bar comes up with its
shortcuts for 5 s, then a grey dot and "Ready". Held again it's off, and a clip being recorded is saved. The bar's also up whenever a
clip is being recorded, however it was started. **R3 held** (about a quarter second), only while the bar's up, shows the shortcuts:

| With R3 held | What |
| --- | --- |
| D-pad up | Record, then Pause and Resume |
| D-pad down | Stop and Save |
| D-pad left | Throw Away; a second press within 3 s does it |
| D-pad right | Hide Timer or Show Timer (the red dot always stays; a pause always says so) |

**Hotkey + the right stick flicked** moves the bar between six spots: the corners, and the middle of the top and bottom. The spot is kept
(`<app folder>/recorder_bar.txt`; the top right at first). In the bottom right, messages come up above it (`recorder_bar_height`, toast.cpp).

The game gets no D-pad while R3 is held. With R3 as the hotkey (Settings → Controls → Hotkey) it's L3 here. Not under a menu or
Instant Replay. It's UI, so it's never in the clip. Phones keep their own pill.

## Record Reminder

Settings → Media → **Record Reminder** (`record_reminder`, off by default; the team, 2026-12-30), wherever Creator Mode is offered.
`src/main/record_reminder.cpp`. Record Every Game, which recorded without asking, was built first and never released.

- **Asks** as the matchup screen comes, with no clip being recorded: "Record this game?", the game held under it (settings_hold.cpp). The
  hook is house_rules.cpp's at the VS screen, so not the title's demo or the Play Editor.
- **Record** starts the clip there, the announcer's matchup included. **Not This Game** (or Back) leaves that game alone.
- **Stops** 12 s after the final whistle (the winner, then the final stats), 1 s after the game's left, or at a new game's start.
- **The player's in charge.** A clip stopped or thrown away by hand isn't started again that game.
- **The app in the background** ends the clip, as always. Back again, the rest of the game gets a clip of its own once it's unpaused.

## The Clips screen

`src/main/media.cpp` (the list, `Tile` in firstrun_screen.h) and `src/main/clip_info.cpp`. Each clip has notes beside it,
`<recordings>/.info/<clip>.txt` (its name, length, whether it's been downloaded) and `.jpg` (480 wide, the game's picture without the UI).
Pictures are taken now and then while recording and the one nearest the middle is kept. The name is the game's score when the clip ended
("DET 21, NYJ 14, Final", or "Q3"). A clip from before 1.1.8 has its date for a name and no picture. △ or the Delete key asks, then deletes.

## The software encoder (PS5; a Mac for testing)

`src/main/recorder_soft.cpp`: x264 and vo-aacenc (`tools/recorder_deps.sh` builds both; CMake option `BLITZ_SOFT_RECORDER`,
on for the PS5). The PS5's own hardware encoder isn't open to a homebrew title. Made so a clip is never lost:

- The .mp4 is written as it's recorded, a fragment every 2 seconds, by a thread of its own. A crash or a closed game costs at
  most the last 2 seconds or so; the file plays as it is. Each is synced too (for a power cut) while the drive keeps up: on a PS5
  downloading a game, one fsync took 6 s and the encoder, waiting for it, dropped thousands of frames. Up to 256 MB can wait.
- A stop turns it into a plain .mp4, then the file is opened again and checked before "Clip saved (24:10, 1.7 GB)" is said.
- A write that fails (a full drive) ends the clip there and says so; what's in it plays. Free space is also looked at before and every 5 seconds
  while recording, but not on a PS5: a title isn't allowed to ask (`_fstatfs`: not permitted).
- No picture in the first 4 seconds ends the clip and says so. A picture that stops later is told once and the clip goes on.

Settings → Media → Size: 1080p (the default), 720p, or 4K. `BLITZ_RECORD_THREADS` and `BLITZ_RECORD_PRESET` are environment only.
On a Mac: `make app-modern BLITZ_CONTENT=public SOFT_RECORDER=1`, then `BLITZ_RECORD_SOFT=1` (`=nopicture`: no frame ever comes, for
testing that check). `tests/recorder_soft_test.sh` checks the encoder alone: sync, a kill mid-clip, a full disk, 4K.

**Getting clips off a PS5:** Settings → Media → **Clips** shows a QR code and an address beside the list
(`src/main/clip_share.cpp`): a page with every clip and its picture, to download, watch or delete. A download that finishes marks the clip Sent. Only on the same network, and only with the code in the
address. It stays up 5 minutes after the last visitor. `BLITZ_CLIPS_WEB=1` shows it elsewhere; `CLIPS` and `CLIPS send` are the live
commands. `tests/clip_share_test.sh`.

## How it's put together

Three layers; only the last is per platform.

1. **Frame source, in RT64** (`lib/rt64/src/hle/rt64_blitz_record.cpp`, patch `platform/rt64-patches/0048-recorder-frame-source.patch`).
   The present thread's `buildPicture` (rt64_present_queue.cpp) calls `blitzRecordFrame` with the game's picture, after
   Instant Replay has had it and before the swap chain's framebuffer is bound, so nothing the UI draws (RecompFrontend's
   draw hook, the RmlUi overlay) is in it. Only the first pass of a present (no interpolated frames), and only a new game
   frame: the VI shows another framebuffer (the game swapped), or 250 ms of new work on the same one. The VI renderer
   draws it once more, with `RenderParams::fit` (the picture as the window shows it, fitted into the target), into:
   - **GPU path**: a surface the sink hands out (`acquire`): on Metal an `MTLTexture` over an IOSurface, wrapped once as
     Plume's `MetalTexture`. After the present's wait (`blitzRecordAfterWait`, beside `blitzReplayRead`) the sink gets it
     back (`surface_done`). No CPU copy.
   - **Encoder surface path** (Vulkan, Android; the default there): the sink hands over the encoder's input surface
     (`window`, an ANativeWindow), and RT64 makes a swap chain of its own on it (plume patch 0050: it lives apart from the
     app's window, and its acquire never waits, so an encoder that's behind loses a frame, not the game). The frame's
     drawn into a texture of ours (the surface's RGBA) in the present's command list; after the wait it's copied into a
     chain image by a small submit of its own (own command list and fence, nothing waited for) and presented to the
     encoder, which converts it on its hardware. `window_frame` gives the sink the frame's time just before, since the
     surface stamps buffers itself.
   - **CPU path** (any API; on Apple only if forced; Android with `BLITZ_RECORD_PATH=cpu`): a texture of RT64's own,
     copied to a readback buffer in the same command list; after the wait it's mapped and handed over (`cpu_frame`). The
     unmap passes an empty written range, so plume doesn't flush the CPU cache over a buffer nobody wrote (that flush was
     ~5 ms a 1080p frame on the Duo's non-coherent memory).
   The sink is a plain C struct (`BlitzRecordSink`, set with `blitz_rt64_record_set`), so RT64 knows nothing of encoders.
   It's called with RT64's lock held; once `blitz_rt64_record_set(nullptr)` returns, nothing more reaches the old one.
2. **Core** (`src/main/recorder.cpp`, platform-neutral): start/stop/state, file naming, the clock, A/V sync, the
   `[record]` log, the live command and env (`dev_input.cpp`), quit (`main.cpp`) and background (`savestate.cpp`
   `blitz_app_background`: the clip ends cleanly before the game holds). Every time is on `std::chrono::steady_clock`
   from the start:
   - video: the time the frame was presented, rounded to the VI (1/60 s), always after the frame before;
   - audio (`audio.cpp`): the game's buffers at full level (not the volume setting, not `BLITZ_MUTE`) resampled to 48 kHz
     on a stream of their own, placed by when the first will be heard (now plus what's queued for the device), then
     sample by sample. The `audio drift` in the log is where the track's got to against each buffer's hearing time (the
     device queue at the first buffer against its later depth; -13 to +12 ms on the Mac, sometimes -25 to -40 steady);
     its smoothed value (~0.5 s, `smoothed` in the stats line) decides: more than 100 ms behind or ahead, smoothed too (or
     a second or more behind at once), it's re-placed (a gap if behind, buffers left out if ahead); **off by more than
     30 ms, smoothed, for 2 s, it's re-anchored** once (silence pushed if behind, the next buffers' start trimmed if
     ahead; `[record] audio re-anchored: +N ms off for 2 s`). Why (the team's iPhone, round 3, mic + PiP): the mic's start
     switched the audio session to PlayAndRecord and stalled the device ~0.4 s; the queue grew unheard (the drift ran
     408 ms behind: re-placed), then drained (it ran ahead: 12 buffers left out, the stats line's `audio dropped`) and
     settled at +59 to +78 ms, inside the 100 ms slack, for the whole 31 s: a lip-sync error. Now a stall's swing isn't
     acted on until it holds, and a steady offset is put right. The stats line splits `audio dropped` into `encoder`
     (the writer wasn't ready) and `left out ahead`. `BLITZ_RECORD_TEST_DRIFT_MS=N` puts the hearing time N ms early from
     5 s into a clip (the test): on the Mac, 70 ms was re-anchored to +2-6 ms; a plain 30 s clip (no mic) sat at -22 to
     -32 ms (smoothed -25 to -27), not re-anchored, no re-places.
3. **Encoder backend** (`src/main/recorder_backend.h`): `open(Config)`, `acquire_surface`/`push_surface`/`release_surface`
   (GPU path), `push_video_cpu` (CPU path), `push_audio`, `stats`, `close(end)`. No platform types in it (surfaces are
   `void*`). `make_platform_backend()` picks one; null means "no encoder on this platform yet".
   - **Apple** (`src/main/recorder_apple.mm`, macOS and iOS, ARC): AVAssetWriter → QuickTime .mov, H.264 High or HEVC on
     VideoToolbox (hardware; the Mac asks for it explicitly), AAC 192 kbit/s. Frames are CVPixelBuffers from an
     IOSurface pool, each with its MTLTexture made once; appends go to one serial queue. A frame finding more than 6
     waiting, or the input not ready, is dropped and counted. The session starts at the first frame; sound before it is
     left out. On iOS the clip's finished inside a background task, begun by `will_close` on the thread that stops it
     (SDL's willResignActive, savestate.cpp `blitz_app_background`), not later on the finishing thread, so iOS can't
     suspend the app in between. A movie fragment every 2 s: a clip cut off (killed, crashed) still plays up to the
     last one. The mic and the camera are the backend's own (below); the core only passes `Config::mic`,
     `Config::camera` and reads `mic_running`/`camera_running` and `Stats`.

## The microphone (Apple)

`recorder_apple.mm` `MicTrack`. An `AVAudioEngine` input tap (the default input; on iOS the route's, a headset's if
one's on), converted (`AVAudioConverter`, the first channel) to 48 kHz mono float, written as a **second AAC track**
(96 kbit/s mono) in the same .mov. Each buffer is placed by its capture time (`AVAudioTime.hostTime`, mach time,
tied to the clip's steady_clock by one moment read on both), then sample by sample; more than 100 ms behind (a pause)
it's re-placed with a gap, more than 100 ms ahead it's left out (never back in time: the writer would fail). Its track
starts when the engine does (~0.15 s into a Mac clip).

**Mixed into the game's track** (2026-11-29): Photos and the apps clips get posted to play only a clip's first sound
track, so the voice is also added into the game's stereo track. The game's buffers wait on the writer queue until
the mic's samples reach the same moment (the game's are stamped when they'll be heard, ~100 ms ahead; the mic's when
captured, ~20 ms late), at most 400 ms, and not at all while the mic isn't running (permission pending, refused,
interrupted); the mic's last 2 s sit in a ring by their place on the clip's clock. The mic's own track stays in the
file with `marksOutputTrackAsEnabled = NO` (an editor can still take it; players that play every enabled track, as
QuickTime does, don't play the voice twice). `BLITZ_RECORD_MIC_TRACK=own`: the old way, its own track only, enabled.
Measured on the Mac (`say` through the speakers): the mic track and the mixed track correlate 0.97 at exactly the
mic track's later start (0.105 s), i.e. in place. The held audio isn't counted in the encoder's queue depth (it was
at first, and `busy()` dropped video frames).

- Permission: `NSMicrophoneUsageDescription` (both Info.plists); the Mac's hardened runtime also needs
  `com.apple.security.device.audio-input` (both entitlements plists). Asked the first time a clip has the mic on; the
  clip goes on meanwhile and the track starts once allowed. Refused: logged, the clip has no mic track.
- **iOS audio session**: while the mic runs, `PlayAndRecord` with `MixWithOthers | DefaultToSpeaker |
  AllowBluetoothHFP | AllowBluetoothA2DP`, mode Default; put back to what it was (SDL's `Playback` with
  `MixWithOthers | DuckOthers`) when the clip ends. With AirPods on, HFP makes their mic the input (the voice without
  the game's sound in it) but the game's sound in them is then call quality until the clip ends.
- Interruptions (a call, Siri, an alarm): logged, the mic pauses, the picture goes on; at the end it starts again (a
  gap in its track). A route or format change (`AVAudioEngineConfigurationChangeNotification`: headphones, Bluetooth)
  restarts it with the new input; media services reset rebuilds it.
- Voice processing (`BLITZ_RECORD_MIC_VP=1`, off by default): Apple's echo canceller only takes out what the same
  engine plays, and the game plays through SDL's own audio queue, so it wouldn't take the game's sound out of the mic;
  it would duck the game (set to the minimum on iOS 17+/macOS 14+) and adds gain control and noise suppression. For a
  voice without the game: a headset's mic.
- **Mic Cleanup** (Settings → Media, on by default, Apple; `BLITZ_RECORD_MIC_CLEANUP=0` off): our own processing on the
  mic's samples in `MicTrack::tap`, before they're mixed and written (`MicCleanup`): a high-pass at 80 Hz (rumble,
  handling, the desk), a soft downward expander (below -50 dBFS at 2:1, at most -18 dB; opening in 5 ms, closing over
  150 ms, so the ends of words aren't cut) and a gentle leveller (3:1 above -26 dBFS, 10 ms attack, 150 ms release,
  +6 dB after), the level measured each 1 ms block and the gain slid across it. Its cost is logged once, after 60
  buffers: `[record] mic cleanup: N us a buffer (50 ms of sound)`.
- **Echo warning**: when the mic starts (a clip's start, or turned on mid-clip) and the sound's going out of the
  device's own speaker (iOS: the route's only output is the built-in speaker; Mac: the default output is built in and
  its source the internal speakers, `ispk`, CoreAudio), a toast once a clip: `Recorder: use headphones or turn the
  sound down (echo)`. Not with headphones, AirPods, Bluetooth, AirPlay.
- **Mic modes** (iOS 15+, macOS 12+): `[record] mic mode: Standard | Voice Isolation | Wide Spectrum (preferred: N)`
  at each mic start. On the iPhone a long press on the pill's mic button opens the system's Mic Mode picker
  (`AVCaptureDevice showSystemUserInterface: MicrophoneModes`); the Microphone row says so. Apple applies these modes to
  voice-processed input, so with our default (`BLITZ_RECORD_MIC_VP` off) the picker may offer nothing or change
  nothing: the log line says what the system reports (not yet seen on a phone).

## The camera (Apple; a facecam)

`recorder_apple.mm` `CameraTrack`. An `AVCaptureSession` on the front camera (iOS; a Mac's default camera),
1280x720 (`AVCaptureSessionPreset1280x720`) at 30 where the camera can, BGRA frames. iOS keeps the picture upright for
either landscape turn (`AVCaptureDeviceRotationCoordinator`). Not mirrored (the picture as others see you).

- **Clip** (`BLITZ_RECORD_CAMERA=clip`, live `RECORD start cam`): the frames into `NewBlitz-<time>-cam.mov`, its own
  file, video only (the mic's in the game clip; one voice track is enough), H.264 5 Mbit/s or HEVC 3 Mbit/s at 720p.
  Each frame is placed by its capture time on the clip's clock, and the file's time 0 is the game clip's (its first
  frame): put both at 0 in an editor and they line up. Frames before the game's first are left out; the camera clip
  ends with the game clip's last moment.
- **PiP** (`BLITZ_RECORD_CAMERA=pip`, live `RECORD start pip`): the camera's latest frame drawn into each game frame,
  in a corner (`BLITZ_RECORD_PIP_CORNER`, bottom right by default), `BLITZ_RECORD_PIP_SIZE` of the clip's height (0.25),
  3% in from the edges, rounded with a thin light border. Our own Metal pass (`pip_shader`, a quad and a rounded-rect
  mask) on the renderer's device, into the encoder's own IOSurface texture once RT64's picture is in it (the CPU path
  too: its pool buffer is an IOSurface); the camera's frame as a texture through a `CVMetalTextureCache`, no copy.
  The command buffer's completion appends the frame; every frame goes that way once the camera's first has come, so
  none overtakes one still on the GPU. Its cost is in the stats line (`GPU x ms, present thread y ms a frame`).
- **Preview bubble** (`BLITZ_RECORD_CAMERA_PREVIEW=1`, live `preview`): the system's `AVCaptureVideoPreviewLayer` over
  the game's view. It's not drawn by RT64, so never in the clip (with PiP the clip has its own drawing of the camera).
  On the Mac a rounded view in PiP's corner and size, taking no touches. On an iPhone the bubble of "The bubble and the
  pill" below (dragged, pinched, remembered). It's turned as the camera's output is (`apply_rotation`, the clip's frames
  level for either landscape turn), at its first frame and each turn of the phone (`turn_preview`); on 2026-11-29 it was
  upside down on the team's iPhone, turned once by its own coordinator's `videoRotationAngleForHorizonLevelPreview`, made before
  the layer was in a window. The log line `camera preview: turned N degrees, as the clip's camera (the system's guess for
  the preview: M)` has both, for a device to say which was right.
- Permission: `NSCameraUsageDescription` (both Info.plists), and `com.apple.security.device.camera` on the Mac. Refused
  or no camera: logged, a toast (`Recorder: No camera access`), the clip goes on without it.
- iOS interruptions (another app takes the camera, the system under pressure from heat) are logged; frames stop
  until it's back (PiP keeps the last frame, the camera clip has a gap).

## Pause, resume, the mic and the camera live (every platform's core)

`blitz::recorder::pause()`, `resume()`, `paused()`, `set_mic_muted(bool)`, `set_camera_hidden(bool)`, `mic_muted()`,
`camera_hidden()`, `clip_has_mic()`, `clip_has_camera()`, `clip_has_preview()` (recorder.h; any thread). Live:
`RECORD pause`, `resume`, `mute`, `unmute`, `camoff`, `camon`, and `RECORD settings` / `back` (the pill's Settings trip).

- **While paused nothing is written**: the core refuses RT64's surfaces (`sink_acquire`), drops read-back frames and
  game audio (`audio_wanted` false), and any frame or buffer from inside the pause handed over after the resume. The
  Apple backend's own captures stop too (`WriterFlags::place`): mic buffers and camera-clip frames captured from the
  pause's start are left out.
- **On resume every clock goes on from where it paused**: the total paused time is taken out of every placement, so
  the file has no gap and no frozen stretch: the core's `video_pts` (`host_ns - start_ns - paused_total_ns`) and
  `audio_tap`'s hearing time; the mic's capture times (`MicTrack::tap`) and the camera clip's
  (`CameraTrack::frame_pixels`), each by `place()` (a capture from before a pause takes off only the pauses before it).
- **The cut is settled by the first frame after the resume** (`end_pause`): the last frame before the pause had part of
  its 2 VIs left, the first after came part of a frame in; together up to 4 VIs, a frame shown twice (the first Mac run
  measured one 67 ms step at every pause), and back from Settings the game draws nothing new for a moment (83-133 ms
  on the Mac). So the pause taken out is made that much longer (or up to 2 VIs shorter) and that frame lands exactly 2
  VIs after the last. The game's sound, and the backend's mic and camera, wait for that frame (at most 1 s, then the
  pause ends anyway and a later first frame keeps its own time) and then go on
  from the same moment: the first game buffer and the first mic buffer are each **re-placed once at their own time**
  (silence pushed up to it if the track is behind, its start trimmed if ahead: a few ms at the cut, where the picture
  jumps anyway), so every pause starts in sync as a new clip does, and drift can't build up pause after pause (it did,
  -21 to -85 ms and a re-place after two pauses, before this). The mixer's held game sound (`held_audio`, ~100 ms queued
  ahead before the pause) waits the pause out without its 400 ms limit, started again at the resume: the voice after
  the resume lands where the pause began, the same moment as that sound's.
- Android's encoder surface takes every frame drawn to it: frames from a pause are marked (`window_frame` with a
  negative time) and their encoded output left out, and the resume asks the encoder for a key frame (`request-sync`)
  so nothing after leans on a frame left out (untested on a device). Windows and Android's CPU path need nothing: the
  core just doesn't hand them frames.
- Log: `[record] paused (N.N s into the clip)`, `[record] resumed after N.N s (N.N s paused in all, taken out of every
  track; the first frame lined up +N.N ms on)`, `[record] audio after the pause: silence|trimmed N.N ms` (and `mic after
  the pause`); the 5-second stats line skips the pause and leaves it out of its rate; `RECORD status` says `paused`.
  Leaving the app while paused stops the clip as ever (`blitz_app_background`), finished cleanly.
- **Mic muted** (`WriterFlags::mic_muted`): the tap goes on and its buffers are placed as before, silenced, so the mic's
  track and the mix stay in step and unmuting is at once. **Camera off** (`camera_hidden`): PiP's pass still runs in
  order but draws nothing; the camera clip gets no frames (a gap in it); the capture keeps running (back on at once;
  the camera light stays on). Both reset at each start.
- **Turned on in a clip started without them** (round 4, Apple; `set_mic_muted(false)` / `set_camera_hidden(false)`,
  the pill's buttons, live `RECORD unmute` / `camon`): `Backend::add_mic` starts a mic from that moment (permission
  asked if need be), **mixed into the game's track only** (no own track: none can be added once writing's begun; the
  mixer's ring is set up on the writer's queue, `mixing` atomic); `add_camera` starts the camera **drawn into the
  picture** (PiP) from that moment, with the bubble if Camera Bubble is on. Own clip can't usefully start late (its file
  would be empty to that point), so a camera added mid-clip is always PiP.

## The bubble and the pill (iPhone)

`src/main/recorder_ui_ios.mm` (`recorder_ui.h`: `hold`, `clip_started`, `clip_ended`, `set_preview_layer`; called by
recorder.cpp's `hold` and recorder_apple.mm). UIKit over SDL's view, so never in the clip and always over the touch
controls (drawn in the game's Metal layer) and over Settings. The team's design, 2026-11-29 (second round).

- **The shortcut held opens the pill** (`recorder::hold`, from ☰ held 2 s and hotkey + ✕ held 2 s; live `RECORD
  hold`): on an iPhone the pill comes up, **not recording yet**; held again while it's up and not recording, it goes
  away; held while recording, the clip is **stopped and saved** and the pill goes (a quick way out). Without a touch
  screen (Mac, Windows, PS5, an Android TV) the hold starts or stops a clip as before. Android with a touch screen has
  the pill too (below, "The pill on Android").
- **The pill's buttons** (sized with the bubble since round 3, below):
  - before a clip: **● Record**; **Mic** and **Camera**, whether this clip uses them (set from Settings → Media's rows
    and `BLITZ_RECORD_*` each time the pill comes up or a clip ends, and again after Settings is closed; a tap changes
    them for the next clip only; Camera on with Settings' Camera Off means In the picture); the **gear** (Settings →
    Media, Back closes it); **✕** to put the pill away.
  - while recording: **⏸ Pause** / **▶ Resume** (just that, no Settings); **■ Stop** (saved; the pill stays, ready for
    another); **🗑 Trash**: asks "Throw this clip away?" (Throw Away / Keep), then `recorder::discard`: the clip's
    stopped, finished, and it and its `-cam.mov` deleted; toast `Recorder: clip thrown away`; nothing to Photos or the
    gallery (`Backend::discard`). **Mic** and **Camera** live (muted / off for the clip, as before; shown only if the
    clip has them; the bubble shows a placeholder with the camera off). The **gear**: the clip pauses and Settings opens
    on the Media tab (media.cpp `media_recorder_settings`, on the UI tick); the pill is then one **Back** button,
    which closes Settings and resumes. Leaving Settings any other way (its own close, B) counts as Back. If one of the
    recorder's rows (Microphone, Camera, Camera Bubble, Camera Corner, Size, Format) changed meanwhile, the toast says
    `Recorder: changes apply to the next clip`.
- **The camera before a clip** (team, round 3: "on before recording, so you can test"): with the pill up and its Camera
  on (whenever it's on, whatever Camera Bubble says: it's for framing yourself), the front camera starts and the bubble
  shows it at once, turned as the clip's camera will be (the capture's horizon angle, as the PiP; re-checked 4 times a
  second). Nothing from it is recorded. Permission is asked then if it hasn't been (refused: `Recorder: No camera
  access`, Camera turned off on the pill). Camera off on the pill, ✕ or the hold stop it (the camera light goes off).
  **● carries it on**: the running session, its device and its preview layer go to the clip (`recorder_ui::take_camera`;
  recorder_apple.mm `CameraTrack::adopt` adds its frame output to the running session: a reconfiguration, not a
  restart, and the bubble stays). With Camera Bubble off the bubble goes once the clip has the camera. Not taken
  within 3 s (the clip failed to start): stopped. After a clip, with the pill still up, it comes back once the clip's
  finished.
- **The bubble and the pill are one unit** (round 3; the team's screenshot of round 2: the pill three times the bubble's width,
  over its top edge, and no way to size it): the pill sits right under the bubble (right over it when there's no room
  below, or below would cover a touch control), as wide as it and centred, never over its picture. Its buttons are the
  bubble's width / 6.6 (6 buttons with their gaps and ends fill it exactly), 26-44 pt, icons scaled to match (46% of a
  button); the layout before a clip uses the same size. The bubble isn't made smaller than its buttons need at 26 pt
  (about 96 pt tall). A finger on the bubble or the pill drags the unit; a pinch on either sizes it (up to 45% of the
  screen's height). The pill alone (no bubble) is dragged and pinched the same way (buttons 26-44 pt).
- **Two remembered spots** (`NSUserDefaults` `BlitzRecorderUnitTouch` and `BlitzRecorderUnitController`): one while the
  player is on the touch controls (`touch_controls_touch_mode`: the setting on, and touched last or no controller;
  Settings and the menus being open don't change it), one with a controller in hand. Each keeps the unit's place and
  size, and the pill alone's place and button size; the pill switches as the mode does.
- **Default spot**: the bubble 0.483 of the height wide (190 x 107 pt on a 15 Pro: buttons 29 pt), its top 2% under the
  touch controls' top row (`touch_controls_right_band`), its right edge in by the safe area. With a controller, there. In
  touch mode, moved left 8 pt at a time (no further than the stick's side, 45% of the width) until neither the bubble nor
  its pill (under it, else over it) covers a button (`touch_controls_overlap`: the buttons of play counted whether up
  now or not, so it doesn't jump as they come and go; team select's and the save state row only while up). On a 15 Pro
  that's the unit at about x 459-649, y 62-207: there's no room for a 190-wide bubble in the right-hand band itself (it's
  105 pt tall, between the top row and TURBO). The pill alone (before a clip, no camera): at the right edge under the
  top row (it fits the band), moved left the same way if it ever covered a button.
- Touches on the bubble or the pill go nowhere else (the views swallow them, so the touch controls never see those
  fingers); everywhere else the overlay passes them through. It looks at the core 4 times a second, so live commands
  show on it too. `[record] on screen (touch controls | a controller): ... (its default spot | where it was left), the
  pill below it | above it | at its left | inside its bottom edge`, once a clip and at each change of mode.
- The Mac keeps its fixed bubble (no pill; `RECORD camoff` hides it).

## The pill on Android

The iPhone's pill without the mic, the camera and the bubble (Android's recorder has neither yet), 2026-11-29. Native
views over SDL's surface (platform/android/java/.../BlitzRecorderPill.java), so never in the clip; the core's side is
src/main/recorder_ui_android.cpp (`recorder_ui::hold`, `clip_started`, `clip_ended` → the activity's static
`recorderHold` / `recorderClip`; the pill's natives `nativeState`, `nativeAction`, `nativeOverlap`, `nativeBandTop`).

- **The hold** (☰ 2 s, hotkey + ✕ 2 s, live `RECORD hold`) as on the iPhone: the pill up, not recording; held
  again, put away; held while recording, stopped and saved (the pill goes). Without a touch screen
  (`FEATURE_TOUCHSCREEN` missing: an Android TV) `recorderHold` says no and the hold starts or stops a clip as before.
  `recorder_ui::hold()` returns that (iOS: always true).
- **Buttons**, 44 dp, drawn on a Canvas (no resources): before a clip **● Record** (Settings → Media's options; mic and
  camera always off), the **gear**, **✕**; while recording **⏸ / ▶**, **■ Stop** (saved; the pill stays), the **trash**
  (an AlertDialog "Throw this clip away?" Throw Away / Keep → `recorder::discard`: nothing to the gallery), the **gear**
  (paused, Settings → Media; the pill becomes **‹ Back**, which closes Settings and resumes; the "changes apply to the
  next clip" toast as on the iPhone). None of the views is focusable: a controller's D-pad stays the game's (the
  trash's dialog does take it, so it can be answered with a pad).
- **A clip started any other way** (live `RECORD start`, `BLITZ_RECORD=1`) brings the pill up (recorder_android.cpp's
  `open` calls `clip_started`); it goes when that clip ends, unless the player brought it up. The Java side posts every
  call from native code to the main thread, never runs it in place: the pill's ● reaches `clip_started` from inside
  `recorder::start`, under the recorder's lock, and the pill's refresh asks the core (which takes that lock).
- **Where**: on the game's own window (SDL's surface, where the touch controls are drawn), in fractions of it, so on a
  Surface Duo (spanned: the panel below the hinge), a BLITZ DS (DualStack's lower half, or the main display beside a
  Presentation) or the stacked test it's on the panel with the controls and never over the hinge; it moves with the
  surface's layout changes. Default: the right, under the touch controls' top row (`touch_controls_right_band`), moved
  left 8 dp at a time (to 45% of the width) until it covers none of their buttons (`touch_controls_overlap`, touch mode
  only). Dragged by a finger (starting on a button too, once past the touch slop: that button doesn't fire); the spot is
  kept per mode in SharedPreferences `BlitzRecorderPill` (`touch_*`, `controller_*`), as the iPhone's two spots. No pinch.
- Touches on the pill go no further (it eats them; the touch controls never see that finger); the rest of the screen is
  the game's. It asks the core 4 times a second. Log: `[record] the pill is up (not recording yet)`, `the pill's record`,
  `the pill closed` / `put away`, `on screen (touch controls | a controller): the pill at x,y wxh of the game's WxH px
  window at x,y (its default spot | where it was left), buttons 44 dp`.
- **Pause on the encoder surface** (checked in the emulator, 2026-11-29): the first frame after a resume is a key frame
  (the `request-sync` lands before that frame is presented: `set_paused(false)` runs from `end_pause`, which the core
  calls as the frame's handed over, just before RT64 presents it), the paused stretch is gone from the video and the
  audio alike (no gap over 0.12 s at the cut), and the clip decodes cleanly (`ffmpeg -f null`).
- Emulator checks (Blitz_API36, SwiftShader; the game's picture is wrong there but the overlay and the files aren't):
  hold → pill, ● → recording, ⏸ → ▶, ■ → an .mp4 (H.264 1920x1080 + AAC, durations sane, I-frame at the resume, the
  gallery copy), trash → Throw Away → the file deleted and nothing in the gallery, gear → Settings → Media with the clip
  paused → Back resumes with the toast, the hold while recording → saved and the pill gone, drag → the spot kept across
  ✕ and the next hold, live RECORD start / stop → the pill comes and goes. Not checked there: touch mode's spot and the
  overlap (the emulator's keyboard counts as a controller and its BLITZ DS stand-in is on, so `touch_controls_touch_mode`
  stays false), a real two-screen layout.

## On an iPhone

- Background: `blitz_app_background` stops the clip on willResignActive (also Control Center or the app switcher); the
  file is finished in background time asked for right then. A clip cut off anyway plays to its last fragment.
- Heat: the thermal state is logged at the start and at each change; `SERIOUS` is only logged, `CRITICAL` ends the
  clip (finished, so it plays) before the system slows everything down.
- Photos: on by default, through Settings → Media → Clips to Photos (`BLITZ_RECORD_PHOTOS=0` or `=1`, in the
  environment or options.txt, still wins). After a clip is finished, `PHPhotoLibrary` add-only access
  (`NSPhotoLibraryAddUsageDescription`, asked once), then the clip's added; the file stays in Recordings.
  The code is `ios_save_clip_to_photos` in src/main/media_ios.mm, shared with the clip list's Save to Photos.
- Settings → General → Fullscreen Button (L3 + R3 by default, hidden on a phone) no longer acts off a desktop: a phone
  is always full screen.

     left out. On iOS `close` runs inside a background task, so a clip ended by leaving the app is finished. A movie
     fragment every 2 s: a clip cut off (killed, crashed) still plays up to the last one.
   - **Android** (`src/main/recorder_android.cpp`): the NDK's AMediaCodec (the device's hardware H.264 or HEVC; High
     profile asked for, the encoder's own if refused; no B-frames) + an AAC LC encoder (192 kbit/s, the game's float
     audio as 16-bit) + AMediaMuxer → .mp4. Video by the encoder's input surface (`COLOR_FormatSurface`,
     `input_window`); each encoded frame's time is put back to the core's by the surface's stamp (the frame queued at or
     just before it; on the Duo the stamp is 16-100 us after the queue time). If the encoder gives no surface, or with
     `BLITZ_RECORD_PATH=cpu`: byte buffers, NV12 (or I420 if that's what it takes) converted from BGRA with NEON on the
     backend's own thread, from two frame slots the present thread copies into (no ring; a frame finding none free is
     dropped and counted). The audio track's format (AAC LC AudioSpecificConfig) is written out, so the muxer starts at
     the video's first output; audio coded before that waits for it. MediaMuxer writes the index at the end: a clip cut
     off by a crash or kill does NOT play (leaving the app ends it cleanly first, as quitting does).
     `BLITZ_RECORD_GALLERY=1`: BlitzActivity.addVideoToGallery copies a finished clip to Movies/New Blitz.

- **Windows** (`src/main/recorder_windows.cpp`, `.mp4`; **cross-compiled only, never run on Windows**): Media
  Foundation's Sink Writer (`MFCreateSinkWriterFromURL`, `MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS`, so the GPU's H.264
  encoder MFT when there is one and Microsoft's software encoder otherwise; the `[record] start` line says which).
  CPU path only (RT64's BGRA readback, D3D12 or Vulkan alike). `push_video_cpu` copies the frame into one of 6 queue
  slots (a 7th is dropped and counted) and returns; one worker thread converts BGRA to NV12 itself (BT.709, limited
  range, 2x2 chroma average, tagged BT.709 on both media types, so no colour converter is left to Media Foundation's
  guess) and converts the audio to 16-bit PCM (what the AAC MFT takes), then calls `WriteSample` in arrival order.
  Output H.264 High (or HEVC), `MF_MT_AVG_BITRATE` as on the Mac, peak-constrained VBR, a key frame every 2 s, no B
  frames; AAC LC 192 kbit/s. Time 0 is the first video frame (audio before it left out, the buffer straddling it
  trimmed); a forward jump in the audio (the core's re-place after a gap) is filled with silence, so the track is
  continuous. The core asks the backend for its file type (`Backend::extension()`).
  Differences from the Mac: no fragments (a killed process leaves an unplayable .mp4; `finish` on quit and Stop are
  fine), `end` isn't used (the last frame lasts 1/30 s), the microphone track isn't built, the file path goes through
  the system code page (`std::filesystem::path(std::string)`, as the rest of the app does; a user name outside it would
  need the core to hand over UTF-8). Link: mfplat, mfreadwrite, mfuuid, strmiids, ole32 (Windows only, CMakeLists.txt).
  Ctrl+Alt+F12 is in `capture.cpp` beside the Mac's. Test list: docs/HUMAN_TESTS.md "Recorder, Windows".

## Media tab (Settings → Media)

Since 1.0.8 the tab always shows where Creator Mode is offered (`recorder::available()`); on a platform without an
encoder only while the recordings folder holds a clip (`NewBlitz-*.mov` or `.mp4`, not the `-cam.mov` companions), and
then without the recording rows. It's looked at when Settings opens, when a clip
finishes (`blitz::media_changed()` from the recorder) and when one is deleted; the last delete hides it. Code:
src/main/media.cpp (tab visibility, the clip list), src/game/settings_tabs.cpp `create_media_tab` (the rows),
src/main/media_ios.mm (UIKit and Photos).

- **Clips** opens the list ("The Clips screen" above): newest first, in one scrolling list. D-pad and A, taps, clicks; Back, □ and B go back
  out. On a PS5 choosing a clip asks to delete it; elsewhere it opens the clip's page. A clip's page has **Play** (iOS: AVPlayerViewController over the game; Mac: `open`; Windows: ShellExecute; left
  out on Android, which has no way here to hand a file to a player), **Save to Photos** / **Save to Gallery** (iOS and
  Android), **Share** (iOS: the share sheet) and **Delete** (asks first; the `-cam.mov` goes too; refused while a clip is
  being recorded).
- **Clips to Photos** (Android: Gallery): on by default, iOS and Android only. Every finished clip goes to the camera
  roll by itself. The environment / options.txt names (`BLITZ_RECORD_PHOTOS`) win when set.
- The recorder's settings are rows here too, each the default for its `BLITZ_RECORD_*` name (which still wins), and each
  taking effect on the next clip: **Microphone** (Mac, iPhone; `MIC`), **Camera** Off / Own clip / In the picture,
  **Camera Bubble**, **Camera Corner** (Mac, iPhone; `CAMERA`, `CAMERA_PREVIEW`, `PIP_CORNER`), **Size** 720p / 1080p
  (1080p leaves the size to the platform's own default, 1920x1080 on a Mac; 720p is 1280x720; `SIZE`), **Picture**
  Match the game / Fill / Fit / Screen shape (`PICTURE`), **Format** H.264 / HEVC (`CODEC`) and **Mic Cleanup** (Mac, iPhone;
  `MIC_CLEANUP`). Rows for what the platform's encoder can't do are hidden there.

## Adding a backend

Write `recorder_<platform>.cpp` implementing `Backend`, return it from `make_platform_backend()` for that platform (and
drop the platform from recorder.cpp's `#if !defined(__APPLE__)` fallback), add it in CMakeLists.txt.

- **Windows**: Media Foundation's `IMFSinkWriter` (H.264 + AAC, .mp4), CPU path first; a GPU path could pass a D3D12
  texture shared to D3D11 for the MF hardware encoder.

- **Android**: MediaCodec (`video/avc`, surface input or `COLOR_FormatYUV420Flexible` buffers) + MediaMuxer (.mp4), AAC
  via a second MediaCodec. Start with the CPU path (RT64 on Vulkan hands BGRA, top row first; convert or let the codec
  take RGBA through a GL/EGL surface). A GPU path later could render into the codec's input `Surface` (an
  `AHardwareBuffer`-backed `VkImage`), as `acquire_surface` with api "Vulkan".
- **Windows**: built (below); a GPU path could pass a D3D12 texture shared to D3D11 for the MF hardware encoder.
- Keep presentation times as given (`MediaTime`: video in 1/60 s, audio in samples); the core owns sync.

## Dual screens

By default the game's picture is what's recorded, whichever window it's on: `buildPicture` runs once per present, on the
first window's pass or, picture-first (BLITZ DS Stylus, Surface Duo), on the second's, and the recorder draws the whole
picture (`part` off) even when the window shows only its share (the tall picture over both screens).

`BLITZ_RECORD_SCREENS=stacked` (or `RECORD start stacked`) records both screens, the upper's over the lower's; `side`
puts them side by side, the upper's on the left. It's the sink's `layout` (rt64 patch 0050); the core only asks for
another size. What's in each half, by `blitz_ds_mode`:

| Mode | Upper half | Lower half |
| --- | --- | --- |
| 2 Companion (play select, menus with the panel) | the second window as shown (drive panel, last-play clip, its buttons) | the game's picture, no UI |
| 3 picture on the second (Stylus; the Duo's menus) | the game's picture, no UI | the first window as shown (tiles, touch controls) |
| 1 the picture over both (live play) | stacked: the tall picture fills the clip; side: each screen's share in its half | |
| 0 one screen | the picture over the whole clip, letterboxed | |

The other window's half (`blitzRecordWindow`, called after that window's own pass and before its barrier to PRESENT)
is its swap chain image sampled into our texture, once per recorded frame, so it's one frame behind the picture. The
picture's half is cleared and drawn each frame; a mode change clears the whole. With `blitz_ds_second_on_top` off the
halves swap. On Metal the drawables can't be sampled (framebufferOnly): there the other window's half stays black.

## Measured (Mac, M3 Pro, Metal, 2026-11-28)

Live sessions (tools/live.sh, own data), the `[fps]` counter over ~2-minute stretches, recording vs not, in the same run:

| Stretch | Hitches (4+ VIs) | Recorder's present-thread time |
| --- | --- | --- |
| menus, A every 1.5 s, not recording (125 s) | 5 | |
| same, recording 1080p (120 s) | 4 | 0.03 ms/frame (max 0.29) |
| attract demo with play, recording 1080p (120 s) | 0 | 0.03-0.04 ms/frame |
| same, not recording (125 s) | 1 | |
| CPU path, 720p (40 s) | 0 | 0.15 ms/frame (readback + copy) |

No frames dropped, queue 0 throughout, 29.9-30.1 frames/s written. 1080p H.264 is ~15 Mbit/s (~110 MB a minute).
ffprobe: `h264 High 1920x1080, avg_frame_rate 30/1, aac LC 48000 Hz stereo`, durations of both tracks matching.
A clip cut off by a kill still plays to its last 2-second fragment.

### The mic and the camera (Mac, 2026-11-29)

- Mic, 1280x720, 25 s: ffprobe `h264 High 1280x720 24.83 s`, `aac LC 48000 Hz stereo 24.80 s` (the game),
  `aac LC 48000 Hz mono 24.64 s` (the mic, from 0.14 s); the mic track's mean -52.9 dB, peak -34.6 dB (a quiet room;
  silence would be -91). 246 buffers, 0 dropped, drift -12 to +0 ms.
- Camera, one run, attract demo, 1080p, `[fps]` over 80-85 s stretches. The Mac's own camera wasn't reachable (its
  permission prompt, for the shell's app, went unanswered: the clips recorded without it, as designed), so the camera
  was the made-up one (`BLITZ_RECORD_CAMERA_TEST=1`, 1280x720 at 30): the capture is the system's; what's measured is
  ours (PiP's pass, the camera clip's encoder).

| Stretch | Hitches | Worst gap | Present thread (`hook`) | Camera |
| --- | --- | --- | --- | --- |
| not recording (85 s) | 0 | 49 ms | | |
| recording, PiP (85 s) | 0 | 52 ms | 0.06-0.10 ms/frame | PiP GPU ~0.1 ms a frame, setup 0.04 ms; every frame from the camera's first drawn in |
| recording, camera clip (80 s) | 1 | 105 ms | 0.04 ms/frame | 2699 written, 0 dropped; the -cam.mov starts 0.012 s after the game clip's 0 |
| recording, no camera (85 s) | 0 | 42 ms | 0.03 ms/frame | |

  The first PiP frame once compiled the pass's shader on the present thread (a 170 ms stall, and the game's audio
  re-placed 151 ms behind); it's made on a queue of its own now (hook max 0.53 ms in a 30 s PiP check). A clip with
  PiP: the camera's frame bottom right (or as asked), rounded, a light border (build/shots/rec/pip.png in the
  worktree that measured it).

### Pause and resume (Mac, 2026-11-29)

Live `RECORD pause` / `resume` / `mute` / `camoff` / `settings` / `back`, 1280x720 HEVC, mic on, the made-up camera
(`BLITZ_RECORD_CAMERA_TEST=1`), attract demo; clips in build/rec_pill_test.

| Clip | Pauses | Frame steps (ffprobe) | Audio tracks | Drift (stats lines) |
| --- | --- | --- | --- | --- |
| first version (paused time taken out, nothing else) | 1 x 3 s | 535 x 33 ms, 1 x 67 ms at the cut | no holes | -31 then -46 ms |
| + first frame lined up only | 3 s, 2 s, 1 s | (not probed) | | -21, -85, re-placed 101 ms behind after the 2nd |
| final, PiP | 3 s, 2 s, 1 s | 684 x 33 ms, nothing else | no holes, 22.83 s each | -15, -4, -1, +3 ms; mic -1 to +10 |
| final, camera clip + bubble | 3 s, 2 s, 1 s | 690 x 33 ms | no holes, 23.03 s | -26, +1, -1, -7 ms; mic 0 to +6; the -cam.mov 23.02 s, a 2.0 s gap where the camera was off |
| final, two Settings trips (Back, then its own close) | 2.1 s, 3.0 s | 353 x 33, 2 x 17 (at 0.5 s, the start) | no holes | -6, -2 ms |

Each clip's length is the recorded time without the pauses (23.1 s recorded, 6.0 s paused: 23.03 s). The mic muted for
2 s reads -91 dB (silence) there, -38 to -56 dB around it; with the camera off PiP isn't in the frames, and is again after.
Before the first frame was waited for, a Settings trip left one frame held 83-133 ms (the game draws nothing new for a
moment after Settings closes); now the first frame is lined up even then (+66 ms, +28 ms).

## Measured (Surface Duo, Adreno 640, Vulkan, 2026-11-29)

Build from branch `recorder-android`, spanned DS-style, the attract loop (credits, features, demo play) unless said.
`hook` is the present thread's time for the recorder per frame.

| Run | `[fps]` | Hitches (4+ VIs) | hook |
| --- | --- | --- | --- |
| not recording, 110 s | 29.6-30.1 | 2 (one at startup) | |
| encoder surface, 1080p, 110 s (same run) | 29.9-30.1 | 0 | 2.2-3.7 ms (record 0.07, fence + acquire 0.2, submit 0.2, vkQueuePresent to the encoder 2.0-3.3) |
| CPU path, 1080p, first version (map 4 ms + memcpy 1.8 + unmap flush 4.7) | 21-25 | 1-14 per 5 s | ~10 ms |
| CPU path, 720p, same | 28.7-30 | 0-2 per 5 s | ~8.5 ms |
| CPU path, 1080p, without the flush (plume 0050) | 29.9-30.1 | 0-1 per 5 s | ~4.8 ms; encoder thread (NEON convert + queue) 2.5-3.5 ms |
| both screens stacked, 960x1440, encoder surface | 29.8-30.1 | 0-1 per 5 s | 3.3-4.3 ms |

No frames dropped anywhere. 1080p H.264 on the encoder surface is ~7 Mbit/s here (VBR, 16 Mbit/s asked; ~55 MB a
minute). ffprobe of a Duo clip: `h264 High 1920x1080, r_frame_rate 60/1, avg ~29.5, color smpte170m/tv; aac LC 48000 Hz
stereo 192 kbit/s`; frame gaps on the VI grid (2 VIs 75%, 1 or 3 VIs the rest, as the game swaps). Memory: the
encoder's surface took 11 images (its own minimum): 87 MB at 1080p, ~40 MB at 720p, ~23 MB at 960x540 (the log's
`encoder surface:` line says). A clip ended by going to the background (Home) is finished and plays. The gallery copy
works (tried, then deleted from the Duo).

## Measured (PS5, 2026-12-30, builds 1378 to 1383)

Played by Autopilot, driven from the Mac, with the console downloading a 209 GB game the whole time. The game drew at 4K and held 30 fps.

| | 1080p | 4K |
| --- | --- | --- |
| Encoder (4 / 8 threads) | 4.1 ms a frame | 15.5 ms a frame (worst 17) |
| On the renderer's thread | 0.6 ms | 2.2 ms (4.7 for the first 15 s) |
| Size | 72 MB a minute | 150 MB a minute (snow and fog) to 350 (before CRF 22) |

- **A whole game in 4K:** 14:39, 26,365 frames, 1 dropped (the first), sound and picture the same length, 2.2 GB.
- **Closed while recording, 4 GB in:** whole to its last 2-second part, and plays.
- **Three 50 MB copies onto the console during a 4K clip:** nothing dropped. Before the disk had its own thread, writes held up the
  encoder for up to 6 s and thousands of frames went.
- The clips page: 0.2 MB/s, as the console's file manager, because of that download (a ping took 0.3 s). Not measured without it.

## Not done yet

- **iOS on a device**: it builds (`make ios-modern`); not run yet (docs/HUMAN_TESTS.md has the steps): the GPU path,
  `[fps]` hitches with and without, the clips in Files, the chord and held ☰, the mic and its session, the camera
  (clip, PiP, preview), leaving the app mid-clip, a call or Siri mid-clip, heat.
- A game that shows nothing new (paused, a still menu) leaves a gap in the clip's frames: players hold the last frame.
  `r_frame_rate` reads 60 (the time base, a VI), `avg_frame_rate` 30.
- Other platforms build with the core and RT64's CPU path (Android checked: `make android-modern`), and say "no encoder
  on this platform yet" on RECORD; no mic or camera there.

- Photos: not wired (`PHPhotoLibrary` later, with its own permission).
- Windows and PS5 build with the core and RT64's CPU path, and say "no encoder on this platform yet" on RECORD.
- **Android on a potato** (RG DS, Mali): not run. The encoder surface's image count there, the encoder's speed at
  960x540, and whether `vkQueuePresent` to it costs more than the Duo's 2-3 ms are unknown. If the surface's memory is a
  problem, `BLITZ_RECORD_PATH=cpu` uses ~15 MB at 720p instead (but the CPU for the convert).
- Android clips cut off by a crash or kill don't play (MediaMuxer writes the index at the end; no fragments).
- Both screens on a Mac (two windows): the other window's half is black (Metal drawables can't be sampled).

- Photos: not wired (`PHPhotoLibrary` later, with its own permission).
- Other platforms (Android, Linux, PS5, PSP) build with the core and RT64's CPU path (Android checked:
  `make android-modern`), and say "no encoder on this platform yet" on RECORD.
- **Windows**: untested on a PC (see its backend entry and HUMAN_TESTS.md). Open: hardware vs software encoder on the
  machines that matter, whether the NV12 conversion's ~5-8 ms per 1080p frame on the worker thread matters on a weak
  CPU (a GPU conversion, or a D3D11 video processor, would remove it), fragmented MP4 (`MFTranscodeContainerType_FMPEG4`)
  for crash-safety.
- The quit path (`recorder::shutdown` from main.cpp) wasn't seen run on the Mac: tools/live.sh stops the app with a
  kill. The fragments cover a quit that doesn't finish it.
- The chord and ☰ weren't driven on the Mac (the virtual pads have no L3; the Mac has no touch controls).
- **60 fps clips** (the team asked 2026-11-29, parked): record RT64's interpolated pass too (rt64_present_queue.cpp's `recordPass = (i == 0)` → every pass), clip times on the 1-VI grid, ~1.5-2x the bitrate; default 60 when the refresh rate gives in-between frames, an option back to 30. Only when Refresh rate isn't Original.
