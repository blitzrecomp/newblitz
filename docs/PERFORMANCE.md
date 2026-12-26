# Performance

How the game's cost is measured, what was changed for 1.1.6 and why, the switches to turn each change off, and what's left to try.

## How to measure

Judge by **instructions, cycles, energy and graphics time on the same play**. Milliseconds of processor time per second say little on
a Mac or a phone: when the load drops, the chip lowers its clock and the same work takes longer.

| Tool | What it does |
|---|---|
| `tools/perf/bench.sh <label> [mark] [seconds] [ENV=…]` | One measured stretch, set up like an iPhone 15 Pro (2556x1180, 2x MSAA). `KEEP=1` leaves the game running for the others |
| `tools/perf/ab.sh "<cmd A>" "<cmd B>" [seconds] [pairs]` | One live switch, on and off in turn (A B B A …), in the running bench game. Start each with `MARK load <mark>` for the same play |
| `tools/perf/builds.sh <mark> <seconds> <build>…` | Several builds over the same play |
| `tools/perf/same.sh <dir> <mark> <frames> "name=cmd"…` | One held frame drawn with each switch, and how much the pictures differ |
| `tools/perf/meter.c`, `prof.py` | The counters (macOS), and a Time Profiler export sorted by function |

Run one measurement at a time, with nothing compiling. The held frame in `same.sh` can slip by one when the Mac is busy: compare a
setting with itself too (`"a=…" "b=…" "a2=…"`) before believing a difference.

**The handhelds' renderer on a Mac.** The Mac build contains the Vulkan renderer. `BLITZ_GRAPHICS_API=Vulkan` uses it, through a Vulkan
driver for Apple's chip, which is tile-based like a phone's:

    PF=_vk KEEP=1 tools/perf/bench.sh vk pf3 10 BLITZ_GRAPHICS_API=Vulkan \
      VK_ICD_FILENAMES=/opt/homebrew/etc/vulkan/icd.d/MoltenVK_icd.json VK_DRIVER_FILES=/opt/homebrew/etc/vulkan/icd.d/MoltenVK_icd.json \
      DYLD_FALLBACK_LIBRARY_PATH=/opt/homebrew/lib:/usr/lib

(`PF=_vk` uses `build/perf_data_vk`, a copy of `build/perf_data`.) MoltenVK gives steady graphics times; its processor numbers are its
own. The Android emulator's `lib64/vulkan/libkosmickrisp_icd.json` works too and held frames exactly, but its times are noisy.

## What changed for 1.1.6

Each has a switch, read at launch (`BLITZ_…`) and most also live from the input file (`RT64 …`).

| Change | Switch (the old way) | On for | Effect on the field, measured alone |
|---|---|---|---|
| No busywork to keep the graphics chip's clock up | `BLITZ_IDLE_WORK=1`, `RT64 idle 1` | Apple, Android, PS5. Windows and Linux keep it | instructions -26%, cycles -36%, energy -52%, graphics time -48%, context switches -45% |
| The second drawing of each frame, into the N64's memory, only when the game reads it | `BLITZ_RAM_MODE=1`, `RT64 ram 1` | all | instructions -17%, cycles -13%, energy -16%, graphics time -21% to -27% |
| Fitted width | `BLITZ_FIT_WIDTH=0`, `RT64 fit 0` | all | graphics time -15%, render targets about 390 to 220 MB at an iPhone's size |
| Lean render passes | `BLITZ_LEAN_PASSES=0`, `RT64 passes 0` | Apple and Android; `=1` elsewhere | Metal: graphics time -7%, energy -12%. Vulkan (MoltenVK): graphics time -10% |
| Short spins before a thread sleeps (200, from 10000) | `BLITZ_SEMA_SPINS=10000`, `SPINS 10000` | Apple | instructions -17%, cycles -8%, energy -11% |
| The app's own loop every 4 ms, from 1 | `LOOP 1` | all | cycles -8%, energy -6%, wakeups -24%, system calls -31% |
| The graphics thread looks whether to quit every 20 ms, from 1 | `GFXWAIT 1` | all | wakeups -33%, context switches -9% |
| Vertices written in place | none | all | instructions -6% |
| `-O3` and thin LTO | `cmake -DBLITZ_OPTIMIZE=OFF` | Apple | instructions -6%, the program 28.7 to 24.7 MB |
| `/Ob2`: inline what's worth it | none | Windows | not measured |

They overlap, so they don't add up.

**Idle work.** RT64 sends the graphics chip work of no use, up to a thousand times a second, so that a desktop driver doesn't lower its
clock between frames. A phone pays for that in battery and heat.

**Fitted width.** RT64 draws a picture at the same whole multiple across and down. The game's field is 512 wide and 240 tall and is shown
squeezed, so at an iPhone's height it was drawn 4198 across for a screen 2556 wide. Now the width has its own multiple, the smallest
that covers the screen (`pixelScaleX` everywhere `resolutionScale` was assumed square, the shader's texture detail included).

**Lean render passes.** A phone's chip draws in tiles: a pass reads the old picture into tile memory first and writes it out at the end,
unless told not to. The field's frame had five passes, all reading and writing everything, about 230 MB of traffic a frame. Now a
clear is how the pass begins (nothing read), the game's separate depth clear becomes the start of the field's own pass, depth nobody
reads again isn't written, and the replay's and the clips' pictures don't read the one they replace.
Metal decides about depth when the pass ends; Vulkan has to say so when it begins, so there it's only done when nothing can split the
pass (no decals, no vertex test: `recordFramebuffer`). Depth is only dropped after eight frames in a row that cleared it first.

## All of it together

1.1.5's build against this one, the same kickoff return, 30 fps with no hitches on both (Mac, M3 Pro, 2026-12-24, before the last row above):

| | 1.1.5 | Now | |
|---|---|---|---|
| Instructions | 1156 M/s | 599 M/s | -48% |
| Cycles | 929 M/s | 471 M/s | -49% |
| Energy | 162 mW | 69 mW | -57% |
| Graphics time | 190 ms/s | 117 ms/s | -38%, though this build drew four times the pixels (1.1.5 has no `BLITZ_RETINA`) |
| Context switches | 12370/s | 6370/s | -49% |
| Wakeups | 2930/s | 1850/s | -37% |

## Checked, and not

- **Pictures, old way against new:** field play, team select, controller select, halftime statistics, strategy tips and the halftime doors;
  the field also at 4:3, 16:9 and full width, with no, 2x and 4x MSAA; two screens and Instant Replay by eye. The drawing for the N64's
  memory and the lean passes change nothing. Fitted width moves single pixels along edges (0.2-0.5% of the picture).
- **Vulkan's lean passes:** the held field frame is the same on Mesa's driver for Apple's chip.
- **Not on any device yet.** No iPhone, Android handheld, PC or PS5 has run this. No Vulkan validation layer was at hand.

## Not tried yet, best guess first

1. **Resolve inside the field's pass** (Metal's store-and-resolve, Vulkan's resolve attachment): MSAA's samples wouldn't be written out and
   read back. The largest traffic left at 2x MSAA.
2. **Thin LTO and `-O3` for Android and Linux** (`BLITZ_OPTIMIZE=ON`), then profile-guided optimization. Phones with small processors gain most.
3. **A smaller Instant Replay ring.** 593 MB on a computer, 230 MB on a phone with 5 GB or more. Stored as 4:2:0 it'd be 2.7 times smaller.
4. **The N64's threads as fibers.** Each handoff is a real thread switch now, most of the 5850 a second. The biggest change here, and risky:
   save states, the watchdog and crash reports all know about the threads.
5. **Texture memory hashed less often.** RT64 hashes it again on every load.
